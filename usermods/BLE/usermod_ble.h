#pragma once
#ifndef USERMOD_BLE_H
#define USERMOD_BLE_H

#include "wled.h"

/*
 * BLE Usermod - Secure Bluetooth Low Energy control with NimBLE
 * Features:
 *  - Encrypted bonded/paired devices only
 *  - Pairing mode enabled via button0 double-click (30 sec timeout)
 *  - BLE characteristics mirror HTTP endpoints
 *  - Real-time LED state synchronization
 *
 * Service UUID (128-bit):
 *   47c08578-33a2-490b-b15c-2917f9874268
 *
 * Characteristics use 16-bit UUIDs expanded to 128-bit:
 *   Pattern: 47c08578-33a2-490b-b15c-2917f987XXXX
 */

// ============================================================================
// UUID Definitions
// ============================================================================

// Service UUID (128-bit)
#define BLE_SERVICE_UUID_STR "47c08578-33a2-490b-b15c-2917f9874268"

// Characteristic UUIDs (128-bit format with 16-bit code in last 4 digits)
// State/Control Characteristics (0xA0XX)
#define BLE_CHAR_POWER_UUID_STR      "47c08578-33a2-490b-b15c-2917f9874A01"
#define BLE_CHAR_BRIGHTNESS_UUID_STR "47c08578-33a2-490b-b15c-2917f9874A02"
#define BLE_CHAR_COLOR_UUID_STR      "47c08578-33a2-490b-b15c-2917f9874A03"
#define BLE_CHAR_EFFECT_UUID_STR     "47c08578-33a2-490b-b15c-2917f9874A04"
#define BLE_CHAR_SPEED_UUID_STR      "47c08578-33a2-490b-b15c-2917f9874A05"
#define BLE_CHAR_INTENSITY_UUID_STR  "47c08578-33a2-490b-b15c-2917f9874A06"
#define BLE_CHAR_PALETTE_UUID_STR    "47c08578-33a2-490b-b15c-2917f9874A07"

// Config/Data Characteristics (0xB0XX)
#define BLE_CHAR_SEGMENTS_UUID_STR   "47c08578-33a2-490b-b15c-2917f9874B01"
#define BLE_CHAR_PRESETS_UUID_STR    "47c08578-33a2-490b-b15c-2917f9874B02"
#define BLE_CHAR_CONFIG_UUID_STR     "47c08578-33a2-490b-b15c-2917f9874B03"

// Info Characteristics (0xC0XX, Read-Only)
#define BLE_CHAR_VERSION_UUID_STR    "47c08578-33a2-490b-b15c-2917f9874C01"
#define BLE_CHAR_UPTIME_UUID_STR     "47c08578-33a2-490b-b15c-2917f9874C02"
#define BLE_CHAR_FREEHEAP_UUID_STR   "47c08578-33a2-490b-b15c-2917f9874C03"
#define BLE_CHAR_LEDCOUNT_UUID_STR   "47c08578-33a2-490b-b15c-2917f9874C04"
#define BLE_CHAR_MAXSEG_UUID_STR     "47c08578-33a2-490b-b15c-2917f9874C05"
#define BLE_CHAR_SEGCOUNT_UUID_STR   "47c08578-33a2-490b-b15c-2917f9874C06"
#define BLE_CHAR_EFFECTLIST_UUID_STR "47c08578-33a2-490b-b15c-2917f9874C07"

// Control Characteristics (0xD0XX, Write-Only / Trigger)
#define BLE_CHAR_PRESETSAVE_UUID_STR   "47c08578-33a2-490b-b15c-2917f9874D01"
#define BLE_CHAR_PRESETLOAD_UUID_STR   "47c08578-33a2-490b-b15c-2917f9874D02"
#define BLE_CHAR_REBOOT_UUID_STR       "47c08578-33a2-490b-b15c-2917f9874D03"
#define BLE_CHAR_RESETCONFIG_UUID_STR  "47c08578-33a2-490b-b15c-2917f9874D04"

// ============================================================================
// Usermod Class
// ============================================================================

class BLEUsermod : public Usermod {

  private:
    bool enabled = false;
    bool initDone = false;

    // Pairing mode state
    bool pairingMode = false;
    uint32_t pairingModeStartTime = 0;
    static const uint32_t PAIRING_TIMEOUT_SEC = 30;  // Auto-disable pairing after 30 seconds

    // NimBLE server and service pointers (will be initialized in setup())
    // Declared as void* to avoid exposing NimBLE headers at compile time
    void* pServer = nullptr;
    void* pService = nullptr;

    // Characteristic pointers for state notifications
    void* pCharPower = nullptr;
    void* pCharBrightness = nullptr;
    void* pCharColor = nullptr;

    // Last notified state (to avoid redundant notifications)
    bool lastPower = false;
    uint8_t lastBrightness = 0;
    uint32_t lastColor = 0;

    // String constants for config
    static const char _name[];
    static const char _enabled[];

    // Private methods
    void initBLE();
    void deinitBLE();
    void updateCharacteristics();
    void setPairingMode(bool enable);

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

    // Called by button handler when button0 is double-clicked
    void onButton0DoubleClick();
};

#endif // USERMOD_BLE_H
