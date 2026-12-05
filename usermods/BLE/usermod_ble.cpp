#include "wled.h"
#include "usermod_ble.h"
#include "ble_callbacks.h"
#include "ble_characteristics.h"
#include <NimBLEDevice.h>
#include <NimBLEServer.h>
#include <NimBLEService.h>
#include <NimBLECharacteristic.h>

// String constants (saved in PROGMEM to reduce RAM usage)
const char BLEUsermod::_name[] PROGMEM = "BLE";
const char BLEUsermod::_enabled[] PROGMEM = "enabled";

// ============================================================================
// WLED Usermod Interface Implementation
// ============================================================================

/*
 * setup() - Called once at boot
 * Initialize BLE server, service, and characteristics
 */
void BLEUsermod::setup() {
  if (!enabled) {
    DEBUG_PRINTLN(F("BLE Usermod: disabled in config, skipping initialization"));
    return;
  }

  DEBUG_PRINTLN(F("BLE Usermod: initializing NimBLE server"));
  initBLE();
  initDone = true;
  DEBUG_PRINTLN(F("BLE Usermod: initialization complete"));
}

/*
 * loop() - Called continuously
 * Monitor pairing mode timeout, update characteristics, process BLE events
 */
void BLEUsermod::loop() {
  // If disabled or initialization failed, exit early
  if (!enabled || !initDone) return;

  // Don't block the main loop - keep this quick
  if (strip.isUpdating()) return;

  // Check pairing mode timeout
  if (pairingMode && (millis() - pairingModeStartTime) > (PAIRING_TIMEOUT_SEC * 1000)) {
    DEBUG_PRINTLN(F("BLE Usermod: pairing mode timeout, re-locking"));
    setPairingMode(false);
  }

  // Update characteristics if LED state changed (Task 4)
  updateCharacteristics();
}

/*
 * connected() - Called when WiFi connects
 * Can be used for any WiFi-dependent initialization
 */
void BLEUsermod::connected() {
  // NimBLE doesn't require WiFi, but you can add WiFi-dependent logic here if needed
}

// ============================================================================
// Configuration Interface
// ============================================================================

/*
 * addToConfig() - Save usermod settings to JSON
 */
void BLEUsermod::addToConfig(JsonObject& root) {
  JsonObject top = root.createNestedObject(FPSTR(_name));
  top[FPSTR(_enabled)] = enabled;

  // Add more config options as needed (e.g., BLE name, TX power, etc.)
  // top["bleName"] = "WLED-BLE";
  // top["txPower"] = 7;
}

/*
 * readFromConfig() - Load usermod settings from JSON
 */
bool BLEUsermod::readFromConfig(JsonObject& root) {
  JsonObject top = root[FPSTR(_name)];

  if (top.isNull()) {
    DEBUG_PRINTLN(F("BLE Usermod: no config found, using defaults"));
    return false;
  }

  enabled = top[FPSTR(_enabled)] | enabled;

  // Load additional config options if present
  // String bleName = top["bleName"] | "WLED-BLE";
  // uint8_t txPower = top["txPower"] | 7;

  DEBUG_PRINT(F("BLE Usermod: loaded config, enabled="));
  DEBUG_PRINTLN(enabled);

  return true;
}

// ============================================================================
// JSON Info & Settings UI
// ============================================================================

/*
 * addToJsonInfo() - Add usermod info to /json/info endpoint
 */
void BLEUsermod::addToJsonInfo(JsonObject& root) {
  JsonObject user = root["u"];
  if (user.isNull()) user = root.createNestedObject("u");

  JsonArray infoArr = user.createNestedArray(FPSTR(_name));

  if (!enabled) {
    infoArr.add(F("disabled"));
    return;
  }

  infoArr.add(F("enabled"));

  if (pairingMode) {
    infoArr.add(F("pairing mode active"));
  } else {
    infoArr.add(F("paired devices only"));
  }

  // TODO: Add more info (connected clients, etc.)
}

/*
 * appendConfigData() - Add usermod settings UI to web interface
 * Buffer size is limited, so keep it concise
 */
void BLEUsermod::appendConfigData() {
  // This generates HTML for the settings page
  // Kept minimal since buffer size is limited
  oappend(SET_F("DD(\"BLE\",\"enabled\","));
  oappend(enabled ? "1" : "0");
  oappend(SET_F(");"));
}

// ============================================================================
// BLE-Specific Methods
// ============================================================================

// AI: below section - NimBLE server initialization (Task 3)
void BLEUsermod::initBLE() {
  if (pServer != nullptr) {
    DEBUG_PRINTLN(F("BLE Usermod: initBLE() already initialized, skipping"));
    return;
  }

  // Initialize NimBLE device
  DEBUG_PRINTLN(F("BLE Usermod: NimBLEDevice::init()"));
  NimBLEDevice::init(WLED_PRODUCT_NAME);

  // Set security callbacks for bonding/pairing
  DEBUG_PRINTLN(F("BLE Usermod: Setting security callbacks"));
  BLEUsermodSecurityCallbacks* securityCallbacks = new BLEUsermodSecurityCallbacks();
  NimBLEDevice::setSecurityCallbacks(securityCallbacks);

  // Set security requirements: Require bonding and encryption
  DEBUG_PRINTLN(F("BLE Usermod: Setting security (bonding, MITM)"));
  NimBLEDevice::setSecurityAuth(true, true, false);  // bonding=true, MITM=true, SC=false

  // Create the BLE server
  DEBUG_PRINTLN(F("BLE Usermod: Creating BLE server"));
  pServer = NimBLEDevice::createServer();
  NimBLEServer* pSrv = static_cast<NimBLEServer*>(pServer);

  // Create the service with 128-bit UUID
  DEBUG_PRINTLN(F("BLE Usermod: Creating BLE service"));
  NimBLEUUID serviceUUID(BLE_SERVICE_UUID_STR);
  pService = pSrv->createService(serviceUUID);
  NimBLEService* pSvc = static_cast<NimBLEService*>(pService);

  DEBUG_PRINTLN(F("BLE Usermod: Service created"));
  DEBUG_PRINT(F("  UUID: "));
  DEBUG_PRINTLN(BLE_SERVICE_UUID_STR);

  // AI: below section - Create read-only state characteristics (Task 4)

  // Power characteristic (0xA001) - read-only, 1 byte
  NimBLEUUID powerUUID(BLE_CHAR_POWER_UUID_STR);
  pCharPower = pSvc->createCharacteristic(powerUUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  NimBLECharacteristic* pPower = static_cast<NimBLECharacteristic*>(pCharPower);
  pPower->setValue((uint8_t)0);  // Initialize to off
  DEBUG_PRINTLN(F("BLE: Power characteristic created"));

  // Brightness characteristic (0xA002) - read-only, 1 byte
  NimBLEUUID brightnessUUID(BLE_CHAR_BRIGHTNESS_UUID_STR);
  pCharBrightness = pSvc->createCharacteristic(brightnessUUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  NimBLECharacteristic* pBrightness = static_cast<NimBLECharacteristic*>(pCharBrightness);
  pBrightness->setValue((uint8_t)255);  // Initialize to max
  DEBUG_PRINTLN(F("BLE: Brightness characteristic created"));

  // Color characteristic (0xA003) - read-only, 3 bytes (RGB)
  NimBLEUUID colorUUID(BLE_CHAR_COLOR_UUID_STR);
  pCharColor = pSvc->createCharacteristic(colorUUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  NimBLECharacteristic* pColor = static_cast<NimBLECharacteristic*>(pCharColor);
  uint8_t colorInit[3] = {255, 255, 255};  // Initialize to white
  pColor->setValue(colorInit, 3);
  DEBUG_PRINTLN(F("BLE: Color characteristic created"));

  // AI: end

  // Start the service
  pSvc->start();
  DEBUG_PRINTLN(F("BLE Usermod: Service started"));

  // Setup advertising with the service UUID
  DEBUG_PRINTLN(F("BLE Usermod: Starting advertising"));
  NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
  pAdv->addServiceUUID(serviceUUID);
  pAdv->setMinInterval(0x20);  // 20ms
  pAdv->setMaxInterval(0x40);  // 40ms
  pAdv->start();

  DEBUG_PRINTLN(F("BLE Usermod: NimBLE initialization complete"));
}
// AI: end

// AI: below section - NimBLE cleanup (Task 3)
void BLEUsermod::deinitBLE() {
  if (pServer == nullptr) {
    return;
  }

  DEBUG_PRINTLN(F("BLE Usermod: deinitBLE() - stopping BLE"));

  NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
  if (pAdv != nullptr) {
    pAdv->stop();
  }

  NimBLEServer* pSrv = static_cast<NimBLEServer*>(pServer);
  if (pSrv != nullptr) {
    pSrv->removeService(static_cast<NimBLEService*>(pService), true);
  }

  NimBLEDevice::deinit(false);

  pServer = nullptr;
  pService = nullptr;

  DEBUG_PRINTLN(F("BLE Usermod: BLE cleanup complete"));
}
// AI: end

// AI: below section - Notify BLE clients of state changes (Task 4)
void BLEUsermod::updateCharacteristics() {
  if (!enabled || !initDone || pServer == nullptr) return;

  // Check power state
  bool currentPower = (bri > 0);
  if (currentPower != lastPower) {
    lastPower = currentPower;
    if (pCharPower != nullptr) {
      NimBLECharacteristic* pChar = static_cast<NimBLECharacteristic*>(pCharPower);
      uint8_t val = currentPower ? 0x01 : 0x00;
      pChar->setValue(&val, 1);
      pChar->notify();
      DEBUG_PRINT(F("BLE: Notified Power: "));
      DEBUG_PRINTLN(currentPower);
    }
  }

  // Check brightness
  uint8_t currentBrightness = strip.getBrightness();
  if (currentBrightness != lastBrightness) {
    lastBrightness = currentBrightness;
    if (pCharBrightness != nullptr) {
      NimBLECharacteristic* pChar = static_cast<NimBLECharacteristic*>(pCharBrightness);
      pChar->setValue(&currentBrightness, 1);
      pChar->notify();
      DEBUG_PRINT(F("BLE: Notified Brightness: "));
      DEBUG_PRINTLN(currentBrightness);
    }
  }

  // Check color
  uint32_t currentColor = strip.getMainSegment().colors[0];
  if (currentColor != lastColor) {
    lastColor = currentColor;
    if (pCharColor != nullptr) {
      NimBLECharacteristic* pChar = static_cast<NimBLECharacteristic*>(pCharColor);
      uint8_t colorBytes[3] = {
        (uint8_t)((currentColor >> 16) & 0xFF),  // Red
        (uint8_t)((currentColor >> 8) & 0xFF),   // Green
        (uint8_t)(currentColor & 0xFF)           // Blue
      };
      pChar->setValue(colorBytes, 3);
      pChar->notify();
      DEBUG_PRINTLN(F("BLE: Notified Color"));
    }
  }
}
// AI: end

/*
 * setPairingMode() - Enable/disable pairing mode
 * Called by onButton0DoubleClick() or when timeout expires
 */
void BLEUsermod::setPairingMode(bool enable) {
  if (pairingMode == enable) return;  // No change

  pairingMode = enable;

  if (enable) {
    pairingModeStartTime = millis();
    DEBUG_PRINT(F("BLE Usermod: pairing mode ENABLED for "));
    DEBUG_PRINT(PAIRING_TIMEOUT_SEC);
    DEBUG_PRINTLN(F(" seconds"));

    // TODO: Update BLE advertiser to allow pairing
  } else {
    DEBUG_PRINTLN(F("BLE Usermod: pairing mode DISABLED - re-locking"));

    // TODO: Update BLE advertiser to require bonding/pairing
  }
}

/*
 * onButton0DoubleClick() - Called when button0 is double-clicked
 * Enables pairing mode for 30 seconds
 * This will be called from button.cpp (Task 6)
 */
void BLEUsermod::onButton0DoubleClick() {
  DEBUG_PRINTLN(F("BLE Usermod: button0 double-click detected"));
  setPairingMode(true);
}

// ============================================================================
// Usermod Registration
// ============================================================================

static BLEUsermod instance;
REGISTER_USERMOD(instance);
