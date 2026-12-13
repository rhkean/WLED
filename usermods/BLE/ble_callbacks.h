#pragma once
#ifndef BLE_CALLBACKS_H
#define BLE_CALLBACKS_H

#include <NimBLEDevice.h>
#include "usermod_ble.h"

// AI: below section - Server/security callbacks for BLE bonding and encryption (Task 3, ported to NimBLE-Arduino 2.x)

// AI: below section - refuse re-pairing of a bonded phone outside the pairing window (security #3)
// NimBLEServer answers BLE_GAP_EVENT_REPEAT_PAIRING by deleting the old bond and re-pairing
// (NimBLEServer.cpp, "sacrifices security for convenience"), and its handler is private.
// The usermod installs its own per-connection GAP handler that answers that one event and
// forwards every other event to NimBLE's handler, so the library itself stays unmodified.
namespace ble_usermod_detail {
  // Standard C++ way to take the address of a private static member: explicit template
  // instantiation ignores access checks, and the friend function hands the pointer out.
  using GapHandler = int (*)(ble_gap_event*, void*);
  struct ServerGapHandlerTag {};
  GapHandler serverGapHandler(ServerGapHandlerTag);
  template <GapHandler Fn> struct GrabServerGapHandler {
    friend GapHandler serverGapHandler(ServerGapHandlerTag) { return Fn; }
  };
  template struct GrabServerGapHandler<&NimBLEServer::handleGapEvent>;

  inline const volatile bool* pairingModeFlag = nullptr;  // BLEUsermod::pairingMode, set in initBLE()

  inline int gapHandler(ble_gap_event* event, void* arg) {
    // Why pairing/encryption failed (NimBLE ble_hs.h): 0 = OK; 0x4xx = the board rejected it, 0x5xx = the phone did
    // (xx = SMP reason: 03 auth requirements, 05 pairing not supported, 08 unspecified, 09 repeated attempts);
    // 0x206 = key missing (the phone has an old bond the board doesn't); 13 = timeout
    if (event->type == BLE_GAP_EVENT_ENC_CHANGE) {
      DEBUG_PRINTF_P(PSTR("BLE: encryption change, status 0x%03X\n"), event->enc_change.status);
    }
    if (event->type == BLE_GAP_EVENT_REPEAT_PAIRING && !(pairingModeFlag && *pairingModeFlag)) {
      DEBUG_PRINTLN(F("BLE: Bonded phone tried to re-pair outside pairing mode - refused, bond kept"));
      return BLE_GAP_REPEAT_PAIRING_IGNORE;  // pairing fails; the existing bond is untouched
    }
    return serverGapHandler(ServerGapHandlerTag{})(event, arg);
  }
}
// AI: end

// NimBLE 2.x moved the security callbacks into NimBLEServerCallbacks and passes NimBLEConnInfo
class BLEUsermodServerCallbacks : public NimBLEServerCallbacks {
  public:
    void onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo) override {
      DEBUG_PRINT(F("BLE: Client connected: "));
      DEBUG_PRINTLN(connInfo.getAddress().toString().c_str());
      // One phone at a time. Advertising already stops on connect; this catches anything that slips through.
      if (pServer->getConnectedCount() > 1) {
        DEBUG_PRINTLN(F("BLE: Already connected to a phone - dropping second connection"));
        pServer->disconnect(connInfo);
        return;
      }
      // Route this connection's GAP events through the usermod handler (repeat-pairing policy)
      ble_gap_set_event_cb(connInfo.getConnHandle(), ble_usermod_detail::gapHandler, pServer);
      // No security request here: the phone starts pairing/encryption itself when it writes or subscribes,
      // because both need an encrypted link. ChromeOS refused pairing started by the board with
      // "Repeated Attempts" (status 0x509, 2026-12-05). A bonded phone encrypts with its stored keys;
      // a new pairing only produces a bond while pairing mode is on. Links that never encrypt are
      // dropped by BLEUsermod::enforceBondedOnly() after AUTH_TIMEOUT_MS (paused in pairing mode).
    }

    void onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) override {
      DEBUG_PRINT(F("BLE: Client disconnected, reason: "));
      DEBUG_PRINTLN(reason);
      // Advertising restarts automatically: initBLE() enables NimBLEServer::advertiseOnDisconnect (off by default in 2.x)
    }

    uint32_t onPassKeyDisplay() override {
      DEBUG_PRINTLN(F("BLE: Passkey display request"));
      return 0;  // Just-works pairing
    }

    void onConfirmPassKey(NimBLEConnInfo& connInfo, uint32_t pin) override {
      DEBUG_PRINT(F("BLE: Confirm PIN: "));
      DEBUG_PRINTLN(pin);
      NimBLEDevice::injectConfirmPasskey(connInfo, true);  // Auto-confirm
    }

    void onAuthenticationComplete(NimBLEConnInfo& connInfo) override {
      DEBUG_PRINTLN(F("BLE: Authentication complete"));
      DEBUG_PRINT(F("  Address: "));
      DEBUG_PRINTLN(connInfo.getIdAddress().toString().c_str());
      DEBUG_PRINT(F("  Encrypted: "));
      DEBUG_PRINTLN(connInfo.isEncrypted());
      DEBUG_PRINT(F("  Bonded: "));
      DEBUG_PRINTLN(connInfo.isBonded());

      // Bonded-only: outside pairing mode bonding is switched off (BLEUsermod::setPairingMode),
      // so a new pairing then completes unbonded and is rejected here.
      if (!connInfo.isEncrypted() || !connInfo.isBonded()) {
        DEBUG_PRINTLN(F("BLE: Not encrypted with a bond - disconnecting"));
        NimBLEDevice::getServer()->disconnect(connInfo);
      }
    }
};

// AI: end

// AI: below section - SI + Request characteristic callbacks (Task 15)
// They run in the NimBLE host task, so they only hand the data to the usermod; loop() does the work.
class BLEUsermodCharCallbacks : public NimBLECharacteristicCallbacks {
    BLEUsermod* um;
    BLEUsermod::Channel ch;
  public:
    BLEUsermodCharCallbacks(BLEUsermod* usermod, BLEUsermod::Channel channel) : um(usermod), ch(channel) {}

    void onWrite(NimBLECharacteristic* pChr, NimBLEConnInfo& connInfo) override {
      NimBLEAttValue value = pChr->getValue();
      um->onBleWrite(value.data(), value.size(), connInfo.getConnHandle());  // only Request is writable
    }

    // Also called when a bonded phone reconnects and NimBLE restores its subscriptions (no state push either way)
    void onSubscribe(NimBLECharacteristic* pChr, NimBLEConnInfo& connInfo, uint16_t subValue) override {
      um->onBleSubscribe(ch, subValue & 1, connInfo.getConnHandle());  // bit 0 = notifications
    }
};
// AI: end

#endif // BLE_CALLBACKS_H
