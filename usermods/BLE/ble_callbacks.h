#pragma once
#ifndef BLE_CALLBACKS_H
#define BLE_CALLBACKS_H

#include <NimBLEDevice.h>

// AI: below section - Security callbacks for BLE bonding and encryption (Task 3)

class BLEUsermodSecurityCallbacks : public NimBLESecurityCallbacks {
  public:
    // Required pure virtual: Return passkey for display during pairing
    uint32_t onPassKeyRequest() override {
      DEBUG_PRINTLN(F("BLE: Passkey request"));
      return 0;  // Just-works pairing
    }

    // Required pure virtual: Notify of passkey for numeric comparison
    void onPassKeyNotify(uint32_t pass_key) override {
      DEBUG_PRINT(F("BLE: Passkey: "));
      DEBUG_PRINTLN(pass_key);
    }

    // Required pure virtual: Check if security is required
    bool onSecurityRequest() override {
      DEBUG_PRINTLN(F("BLE: Security request"));
      return true;
    }

    // Required pure virtual: Confirm PIN during pairing
    bool onConfirmPIN(uint32_t pin) override {
      DEBUG_PRINT(F("BLE: Confirm PIN: "));
      DEBUG_PRINTLN(pin);
      return true;  // Auto-confirm
    }

    // Required pure virtual: Called when authentication is complete
    void onAuthenticationComplete(ble_gap_conn_desc* desc) override {
      DEBUG_PRINTLN(F("BLE: Authentication complete"));
      if (desc != nullptr) {
        DEBUG_PRINT(F("  Address: "));
        DEBUG_PRINTLN(BLEAddress(desc->peer_id_addr).toString().c_str());
        DEBUG_PRINT(F("  Encrypted: "));
        DEBUG_PRINTLN(desc->sec_state.encrypted);
        DEBUG_PRINT(F("  Bonded: "));
        DEBUG_PRINTLN(desc->sec_state.bonded);
      }
    }
};

// AI: end

#endif // BLE_CALLBACKS_H
