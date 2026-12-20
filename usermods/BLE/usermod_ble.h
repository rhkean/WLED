#pragma once
#ifndef USERMOD_BLE_H
#define USERMOD_BLE_H

#include "wled.h"
#include "ota_update.h"  // wled.h leaves it out with WLED_DISABLE_OTA
#include "ble_characteristics.h"
#include <mutex>
#include <string>
#include <vector>

/*
 * BLE Usermod - Secure Bluetooth Low Energy control with NimBLE
 * Features:
 *  - Encrypted bonded/paired devices only
 *  - Pairing mode enabled via a double-click on the pairing button (usermod setting, 30 sec timeout)
 *  - Two characteristics carry the same JSON as the HTTP API:
 *      SI      (…4B04): notifies state + info on every change, like /ws
 *      Request (…4B05): write "GET <path>" or "POST <path>" + body; the answer comes back as notifications
 *  - Answers longer than one notification are split into chunks (ble_characteristics.h)
 *
 * Service UUID (128-bit):
 *   47c08578-33a2-490b-b15c-2917f9874268
 *
 * Characteristic UUIDs replace the last 4 hex digits of the service UUID:
 *   Pattern: 47c08578-33a2-490b-b15c-2917f987XXXX (SI = 4B04, Request = 4B05)
 *
 * Security (always on): a phone must pair, during the 30 s window opened by double-clicking the pairing button,
 * before it can write or subscribe. Every link is encrypted; unbonded links are dropped.
 * There is no open-access build: in BLE, pairing and encryption are the same mechanism.
 */

// ============================================================================
// Security - pairing type
// ============================================================================

// Default: LE Secure Connections only. setup_ble.py (this usermod's library.json extraScript) applies
// MYNEWT_VAL_BLE_SM_LEGACY=0 to the NimBLE library's build; a define here can't reach NimBLE's own
// sources (tested 2026-12-05: the ble_sm_lgcy code stayed in the firmware).
// To also accept older (legacy) pairing, add -D BLE_ALLOW_LEGACY_PAIRING to the env's build_flags.
// Secure Connections is still used whenever the phone supports it.

// ============================================================================
// UUID Definitions
// ============================================================================

// Service UUID (128-bit)
#define BLE_SERVICE_UUID_STR "47c08578-33a2-490b-b15c-2917f9874268"

// Characteristic UUIDs: the service UUID with the last 4 hex digits replaced
#define BLE_CHAR_SI_UUID_STR      "47c08578-33a2-490b-b15c-2917f9874B04"  // write + notify
#define BLE_CHAR_REQUEST_UUID_STR    "47c08578-33a2-490b-b15c-2917f9874B05"  // write + notify

// ============================================================================
// Usermod Class
// ============================================================================

class BLEUsermod : public Usermod {

  private:
    bool enabled = true;   // on by default: custom_usermods already decides whether BLE is built in
    bool initDone = false;

    // Pairing mode state
    volatile bool pairingMode = false;  // also read from the NimBLE host task (ble_callbacks.h)
    uint32_t pairingModeStartTime = 0;
    static const uint32_t PAIRING_TIMEOUT_SEC = 30;  // Auto-disable pairing after 30 seconds

    // AI: below section - bonded-only enforcement (security #3/#4)
    // A connection must be encrypted with a bond within this time, or it is dropped.
    // The clock is paused while pairing mode is on, so a pairing dialog on the phone can wait for the user.
    static const uint32_t AUTH_TIMEOUT_MS = 10000;
    static const uint32_t AUTH_CHECK_INTERVAL_MS = 1000;
    static const uint8_t MAX_TRACKED_CONNS = 1;  // one phone at a time (onConnect drops a second connection)
    struct PendingConn { uint16_t handle; uint32_t since; bool used; };
    PendingConn pendingConns[MAX_TRACKED_CONNS] = {};
    uint32_t lastAuthCheck = 0;
    // AI: end

    // NimBLE server and service pointers (will be initialized in setup())
    // Declared as void* to avoid exposing NimBLE headers at compile time
    void* pServer = nullptr;
    void* pService = nullptr;

  public:
    enum Channel : uint8_t { CH_SI = 0, CH_REQUEST = 1, CH_COUNT = 2 };

  private:
    // AI: below section - SI + Request characteristics (Task 15)
    void* pChar[CH_COUNT] = {};  // NimBLECharacteristic*

    // Filled from the NimBLE host task (onBleWrite/onBleSubscribe), emptied by loop()
    std::mutex inboxMutex;
    std::string requestInbox;               // newest request not yet handled
    bool requestWaiting = false;
    std::string requestPartial;             // request arriving in several writes
    size_t requestPartialLen = 0;           // its full length; 0 = none arriving
    uint16_t requestErrorStatus = 0;        // refused before it was complete (0 = none)
    static const size_t MAX_REQUEST_LEN = 16384;  // as over HTTP (AsyncCallbackJsonWebHandler); uploads: free memory

    // Firmware update: written to flash by loop() as it arrives, see ble_characteristics.h
    static const size_t UPDATE_WINDOW = 16384;         // the phone may send this much more than what is written
    static const size_t UPDATE_STEP = 4096;            // tell the phone after writing this much
    static const uint32_t UPDATE_TIMEOUT_MS = 10000;   // drop the update if nothing arrives for this long
    UpdateContext* update = nullptr;
    size_t firmwareLen = 0;                 // 0 = none arriving; its data goes through requestPartial (inboxMutex)
    size_t firmwareWritten = 0;
    size_t firmwareConfirmed = 0;           // firmwareWritten when the phone was last told
    uint32_t lastFirmwareWrite = 0;

    volatile bool subscribed[CH_COUNT] = {};
    volatile uint16_t peerHandle = 0;
    volatile bool linkActive = false;       // something to clean up when the phone disconnects

    // Outgoing message per characteristic, sent in chunks from loop()
    struct TxMessage {
      std::vector<uint8_t> body;
      const uint8_t* ext = nullptr;  // sent after body, read straight from flash (compiled-in page), not copied
      size_t extLen = 0;
      File file;                     // or sent after body from the board's storage, read while sending
      size_t fileLen = 0;
      bool meta = false;             // body starts with header lines (FLAG_META)
      uint16_t status = 0;
      size_t sent = 0;            // body bytes already sent
      bool headerSent = false;
      bool active = false;
      uint32_t lastProgress = 0;  // millis() of the last chunk sent
    };
    TxMessage tx[CH_COUNT];
    static const uint8_t CHUNKS_PER_LOOP = 4;          // NimBLE refuses more when its buffers are full; retried next loop
    // Optional pause between chunks (ms); 0 = no pause, up to CHUNKS_PER_LOOP chunks per loop.
    // Not needed with a Chromebook once chunks were capped at BLE_MAX_CHUNK_LEN (tested 2026-12-05);
    // kept as a build option in case a phone loses chunks sent back-to-back.
    #ifndef BLE_CHUNK_INTERVAL_MS
      #define BLE_CHUNK_INTERVAL_MS 0
    #endif
    uint32_t lastChunkAt = 0;
    uint8_t nextChannel = 0;  // round-robin between SI and Request
    // Largest notification sent, whatever MTU is negotiated. A Chromebook (MTU 517) lost 485- and 514-byte
    // notifications but received 29-byte ones (2026-12-05). 244 = one radio packet with data length extension.
    #ifndef BLE_MAX_CHUNK_LEN
      #define BLE_MAX_CHUNK_LEN 244
    #endif
    static const uint32_t TX_STALL_TIMEOUT_MS = 5000;  // drop a message that can't be sent for this long

    // Connection intervals, in units of 1.25 ms
    static const uint16_t FASTEST_INTERVAL = 6;      // 7.5 ms, the shortest Bluetooth allows
    static const uint16_t PHONE_FAST_INTERVAL = 12;  // 15 ms: the phone has switched to its fast connection
    static const uint32_t FASTEST_RETRY_MS = 500;
    uint32_t lastFastestAsk = 0;

    // State in the advertisement (see ble_characteristics.h), checked this often
    static const uint32_t BROADCAST_INTERVAL_MS = 250;
    uint8_t broadcast[ble_proto::BROADCAST_LEN] = {};  // what is being sent
    uint32_t lastBroadcastCheck = 0;
    uint64_t macAddress = 0;                           // escapedMac as a number

    // WiFi is switched off while BLE is on, see updateWifi()
    bool noWifi = false;
    uint8_t pairButton = 0;                            // WLED button (LED settings) that opens the pairing window
    static const uint32_t WIFI_CHECK_INTERVAL_MS = 1000;
    static const uint8_t WIFI_OFF_DELAY = 3;           // in checks: the answer to the saved settings is sent first
    uint32_t lastWifiCheck = 0;
    uint8_t wifiOffChecks = 0;

    // SI pushes: whenever WLED pushes to /ws (it updates lastInterfaceUpdate, at most once a second)
    unsigned long seenInterfaceUpdate = 0;
    bool siDirty = false;              // changed since the last push
    // AI: end

    // String constants for config
    static const char _name[];
    static const char _enabled[];
    static const char _noWifi[];
    static const char _pairButton[];

    // Private methods
    void initBLE();
    void deinitBLE();
    // AI: below section - SI + Request characteristics (Task 15)
    void updateBroadcast(bool isBusy);
    bool wantsWifiOff();
    void updateWifi();
    void processInbox();
    void receiveRequest(const uint8_t* data, size_t len);
    void handleRequest(std::string& request);
    void queueSiPush();
    uint16_t buildJson(JsonTarget target, const RequestData& req, std::vector<uint8_t>& out);
    static void serializeModeData(JsonArray arr);
    void startMessage(Channel ch, uint16_t status, std::vector<uint8_t>&& body, bool meta = false, const uint8_t* ext = nullptr, size_t extLen = 0);
    class BleRequestData;
    void sendStaticPage(const StaticPage& page, const std::string& knownEtag);  // Task 16
    // Request handlers, see the table in handleRequest()
    void receiveSettings(BleRequestData& req);
    void receiveState(BleRequestData& req);
    void receiveUpload(BleRequestData& req);
    void receiveUpdate(BleRequestData& req);
    void sendJson(BleRequestData& req);
    void sendPresets(BleRequestData& req);
    void sendSkin(BleRequestData& req);
    void sendLiveLeds(BleRequestData& req);
    void sendChunks();
    bool sendNextChunk(Channel ch, uint16_t handle, size_t maxChunk);
    void answerText(uint16_t status, const String& text);
    void writeFirmware();
    void confirmFirmware();
    void dropUpdate();
    void askForFastest();
    void resetLink();
    // AI: end
    void setPairingMode(bool enable);
    void enforceBondedOnly();

  public:
    // Constructor
    BLEUsermod() = default;

    // WLED Usermod Interface
    void setup() override;
    void loop() override;
    void connected() override;

    void addToConfig(JsonObject& root) override;
    bool readFromConfig(JsonObject& root) override;

    void addToJsonInfo(JsonObject& root) override;
    void appendConfigData() override;

    uint16_t getId() override { return USERMOD_ID_BLE; }

    // Public methods for external control
    inline void enable(bool enable) { enabled = enable; }
    inline bool isEnabled() { return enabled; }
    inline bool isPairingMode() { return pairingMode; }

    // Watches the pairing button for a double-click (enables pairing mode); never consumes the button
    bool handleButton(uint8_t b) override;

    // Called when the pairing button is double-clicked
    void onPairButtonDoubleClick();

    // A push (normal or inverted) or touch button with a pin: the types the pairing button may have
    static bool isPairable(int b);

    // Called from the NimBLE host task (ble_callbacks.h); they only queue work for loop()
    void onBleWrite(const uint8_t* data, size_t len, uint16_t connHandle);
    void onBleSubscribe(Channel ch, bool notify, uint16_t connHandle);

  private:
    // AI: below section - pairing button double-click detection, timing mirrors wled00/button.cpp
    static const uint16_t BTN_DEBOUNCE_MS = 50;      // WLED_DEBOUNCE_THRESHOLD
    static const uint16_t BTN_LONG_PRESS_MS = 600;   // WLED_LONG_PRESS
    static const uint16_t BTN_DOUBLE_PRESS_MS = 350; // WLED_DOUBLE_PRESS
    bool btnWasPressed = false;
    uint32_t btnEdgeTime = 0;        // last accepted press/release edge (debounce)
    uint32_t btnPressTime = 0;       // when the current press started
    uint32_t btnFirstReleaseTime = 0; // release time of a pending first short press (0 = none)
    // AI: end
};

#endif // USERMOD_BLE_H
