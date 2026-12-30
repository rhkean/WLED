#include "wled.h"
#include "usermod_ble.h"
#include "ble_callbacks.h"
#include "ble_characteristics.h"
#include <NimBLEDevice.h>
#include <NimBLEServer.h>
#include <NimBLEService.h>
#include <NimBLECharacteristic.h>
#include <StreamString.h>

// AI: below section - pairing type check and characteristic permissions (see usermod_ble.h "Security")
// setup_ble.py applies MYNEWT_VAL_BLE_SM_LEGACY=0 to NimBLE and to this usermod unless BLE_ALLOW_LEGACY_PAIRING is set
#if MYNEWT_VAL_BLE_SM_LEGACY && !defined(BLE_ALLOW_LEGACY_PAIRING)
  #error "BLE usermod: legacy pairing is compiled in but not allowed - setup_ble.py (library.json extraScript) did not run"
#endif
#if !MYNEWT_VAL_BLE_SM_LEGACY && defined(BLE_ALLOW_LEGACY_PAIRING)
  #warning "BLE usermod: BLE_ALLOW_LEGACY_PAIRING has no effect while MYNEWT_VAL_BLE_SM_LEGACY=0; remove that flag from build_flags"
#endif

// setup_ble.py sizes NimBLE's subscription store (CCCD records) for its paired phones (BLE_MAX_BONDS): one record per
// phone and characteristic that can notify or indicate. Too few, and NimBLE deletes the oldest pairing to make room.
static_assert(MYNEWT_VAL_BLE_STORE_MAX_CCCDS == MYNEWT_VAL_BLE_STORE_MAX_BONDS * (BLEUsermod::CH_COUNT + 1),
              "BLE usermod: subscription records must be 3 per paired phone (SI, Request, GATT Service Changed) - setup_ble.py did not run or is out of date");
static_assert(!MYNEWT_VAL_ENC_ADV_DATA, "BLE usermod: NimBLE's GAP Key Material characteristic can indicate too - add it to CCCDS_PER_BOND in setup_ble.py");

#ifndef WLED_ENABLE_BLE
  #error "BLE usermod: add -D WLED_ENABLE_BLE to build_flags, WLED's own files need it too"
#endif

// Use this for every writable characteristic: writes and subscriptions always need a paired, encrypted link.
// WRITE_NR = without response: several writes fit in one connection event, so long requests arrive much faster.
#define BLE_PROP_WRITE  (NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC)

// NimBLE host function without a public header: sets the ATT permissions of every
// Client Characteristic Configuration descriptor (subscribe/unsubscribe) at GATT registration.
extern "C" void ble_gatts_set_clt_cfg_perm_flags(uint8_t flags);
// AI: end

// String constants (saved in PROGMEM to reduce RAM usage)
const char BLEUsermod::_name[] PROGMEM = "Bluetooth";
const char BLEUsermod::_enabled[] PROGMEM = "enabled";
const char BLEUsermod::_noWifi[] PROGMEM = "wifi-off";
const char BLEUsermod::_pairButton[] PROGMEM = "pair-button";

// ============================================================================
// WLED Usermod Interface Implementation
// ============================================================================

/*
 * setup() - Called once at boot
 * Initialize BLE server, service, and characteristics
 */
void BLEUsermod::setup() {
  initDone = true;
  if (!enabled) {
    DEBUG_PRINTLN(F("BLE Usermod: disabled in config, skipping initialization"));
    return;
  }
  if (!isPairable(pairButton)) {  // no phone could pair (readFromConfig() reboots once there is a pairing button)
    DEBUG_PRINTF_P(PSTR("BLE Usermod: button %d is not a push or touch button, Bluetooth stays off\n"), pairButton);
    return;
  }

  DEBUG_PRINTLN(F("BLE Usermod: initializing NimBLE server"));
  initBLE();
  wifiOff = wantsWifiOff();  // don't connect first
  DEBUG_PRINTLN(F("BLE Usermod: initialization complete"));
}

/*
 * loop() - Called continuously
 * Monitor pairing mode timeout, update characteristics, process BLE events
 */
void BLEUsermod::loop() {
  // If disabled or initialization failed, exit early
  if (!enabled || pServer == nullptr) return;

  // Don't block the main loop - keep this quick
  if (strip.isUpdating()) return;

  // Check pairing mode timeout
  if (pairingMode && (millis() - pairingModeStartTime) > (PAIRING_TIMEOUT_SEC * 1000)) {
    DEBUG_PRINTLN(F("BLE Usermod: pairing mode timeout, re-locking"));
    setPairingMode(false);
  }

  // Drop connections that never encrypted with a bond
  enforceBondedOnly();

  updateWifi();

  // AI: below section - SI + Request characteristics (Task 15)
  const bool isConnected = static_cast<NimBLEServer*>(pServer)->getConnectedCount() > 0;
  updateBroadcast(isConnected);
  if (!isConnected) {
    if (linkActive) resetLink();  // phone gone: drop queued work and unsent messages
    return;
  }
  askForFastest();
  processInbox();     // the phone's request
  writeFirmware();    // an update that is arriving
  queueSiPush();   // state changed, subscribed, or asked for
  sendChunks();       // a few notifications per loop
  // AI: end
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
  top[FPSTR(_noWifi)] = noWifi;
  top[FPSTR(_pairButton)] = pairButton;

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

  const bool wasEnabled = enabled;
  enabled = top[FPSTR(_enabled)] | enabled;
  noWifi = top[FPSTR(_noWifi)] | noWifi;
  // AI: below section was generated by an AI
  // Bluetooth without a pairing button can't pair any phone. The saved settings (boot) are taken as they are,
  // setup() checks them; received ones may only name a push or touch button set up in the LED settings,
  // and may only switch Bluetooth on together with one.
  const int button = top[FPSTR(_pairButton)] | -1;  // -1: not in this packet
  const bool namesPairable = button >= 0 && isPairable(button);
  if (!initDone) {
    if (button >= 0) pairButton = button;
  } else {
    if (namesPairable) pairButton = button;
    else if (button >= 0) DEBUG_PRINTF_P(PSTR("BLE Usermod: refused pairing button %d (not a push or touch button)\n"), button);
    if (enabled && !wasEnabled && !namesPairable) {
      enabled = false;
      DEBUG_PRINTLN(F("BLE Usermod: refused to switch Bluetooth on without a pairing button"));
    }
  }
  // AI: end
  if (initDone && enabled != wasEnabled) doReboot = true;  // BLE is only started in setup()
  else if (initDone && enabled && pServer == nullptr && isPairable(pairButton)) doReboot = true;  // started without a pairing button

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
  if (pServer == nullptr) {  // setup() found no pairing button
    infoArr.add(F("off: no pairing button"));
    return;
  }

  // One text: the info page joins an array's entries without a separator (value + unit)
  infoArr.add(pairingMode ? F("enabled, pairing mode active") : F("enabled, paired devices only"));

  // TODO: Add more info (connected clients, etc.)
}

/*
 * appendConfigData() - Add usermod settings UI to web interface
 * Buffer size is limited, so keep it concise
 */
void BLEUsermod::appendConfigData() {
  // Text after the checkboxes
  oappend(F("addInfo('Bluetooth:enabled',1,'<br><i class=\"warn\">device will reboot after saving if this is changed</i>');"));
  oappend(F("addInfo('Bluetooth:wifi-off',1,'while Bluetooth is enabled<br><i class=\"warn\">Will not take effect until device is paired. If the phone loses the pairing, WiFi stays off: double-click the pairing button to pair again, or hold button 0 for 6 seconds to reenable the AP and connect over WiFi. Holding it for more than 10 seconds resets all settings!</i>');"));
  // AI: below section was generated by an AI
  // Pairing button: only the buttons that can be one (LED settings); none = no phone could pair, so no Bluetooth
  bool hasPairable = false;
  for (size_t b = 0; b < buttons.size(); b++) {
    if (!isPairable(b)) continue;
    if (!hasPairable) oappend(F("dd=addDD('Bluetooth','pair-button');"));
    hasPairable = true;
    oappend(F("addO(dd,'Button ")); oappend(b);
    oappend(F(" (GPIO ")); oappend((int)buttons[b].pin);
    oappend(buttons[b].type == BTN_TYPE_TOUCH ? F(", touch)',") : buttons[b].type == BTN_TYPE_PUSH ? F(", push)',") : F(", push inverted)',"));
    oappend(b); oappend(F(");"));
  }
  if (!hasPairable) {
    oappend(F("addInfo('Bluetooth:enabled',1,'<br><i class=\"warn\">Bluetooth needs a push or touch button to pair phones: set one up on the LED &amp; Hardware page first</i>');"
              "d.Sf.querySelectorAll('input[name^=\"Bluetooth:\"]').forEach(i=>i.disabled=true);"));
  }
  // BLE only starts in setup(): tick "Reboot after save?" while "enabled" differs from its saved value
  // (the page always sends "rb", which would otherwise cancel the reboot readFromConfig() asks for)
  // the page stays open after a save, so a save makes the current value the saved one (runs after svS() has read the form)
  oappend(F("(()=>{let e=d.Sf.querySelector('input[type=checkbox][name=\"Bluetooth:enabled\"]'),r=d.Sf.rb,s=e.checked,u=r.checked;"
            "r.addEventListener('change',()=>u=r.checked);e.addEventListener('change',()=>r.checked=e.checked!=s||u);"
            "d.Sf.addEventListener('submit',()=>{if(d.Sf.checkValidity()){s=e.checked;r.checked=u;}});})();"));
  // AI: end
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
  macAddress = strtoull(escapedMac.c_str(), nullptr, 16);
  String fullName = escapedMac.substring(6);
  fullName.toUpperCase();
  fullName = String(ble_proto::NAME_PREFIX) + '_' + fullName;
  NimBLEDevice::init(fullName.c_str());  // read by the phone once it's connected
  NimBLEDevice::setMTU(ble_proto::MTU_PREFERRED);  // larger notifications = fewer chunks; the phone picks the final MTU

  // Security: bonding is only allowed while pairing mode is on (setPairingMode toggles it).
  // Existing bonds still encrypt with their stored keys when bonding is off.
  DEBUG_PRINTLN(F("BLE Usermod: Setting security (bonding only in pairing mode, MITM)"));
  NimBLEDevice::setSecurityAuth(pairingMode, true, true);  // bonding=pairingMode, MITM=true, SC=true (legacy pairing compiled out)

  // Create the BLE server; NimBLE 2.x delivers security callbacks through the server callbacks
  DEBUG_PRINTLN(F("BLE Usermod: Creating BLE server"));
  pServer = NimBLEDevice::createServer();
  NimBLEServer* pSrv = static_cast<NimBLEServer*>(pServer);
  ble_usermod_detail::pairingModeFlag = &pairingMode;  // read by the repeat-pairing policy (ble_callbacks.h)
  pSrv->setCallbacks(new BLEUsermodServerCallbacks());

  // Create the service with 128-bit UUID
  DEBUG_PRINTLN(F("BLE Usermod: Creating BLE service"));
  NimBLEUUID serviceUUID(BLE_SERVICE_UUID_STR);
  pService = pSrv->createService(serviceUUID);
  NimBLEService* pSvc = static_cast<NimBLEService*>(pService);

  DEBUG_PRINTLN(F("BLE Usermod: Service created"));
  DEBUG_PRINT(F("  UUID: "));
  DEBUG_PRINTLN(BLE_SERVICE_UUID_STR);

  // AI: below section - SI + Request characteristics (Task 15)
  // No READ property: answers can be longer than the 512 bytes a characteristic value can hold,
  // so both are "write, then receive notifications" (framing in ble_characteristics.h).
  NimBLECharacteristic* pSi = pSvc->createCharacteristic(NimBLEUUID(BLE_CHAR_SI_UUID_STR), NIMBLE_PROPERTY::NOTIFY);
  pSi->setCallbacks(new BLEUsermodCharCallbacks(this, CH_SI));
  pChar[CH_SI] = pSi;

  NimBLECharacteristic* pRequest = pSvc->createCharacteristic(NimBLEUUID(BLE_CHAR_REQUEST_UUID_STR), BLE_PROP_WRITE | NIMBLE_PROPERTY::NOTIFY);
  pRequest->setCallbacks(new BLEUsermodCharCallbacks(this, CH_REQUEST));
  pChar[CH_REQUEST] = pRequest;
  DEBUG_PRINTLN(F("BLE: SI and Request characteristics created"));
  // AI: end

  // AI: below section - subscriptions require encryption too (READ_ENC only covers reads)
  // Must run before the GATT server starts (pAdv->start() below), when the descriptors are registered.
  ble_gatts_set_clt_cfg_perm_flags(BLE_ATT_F_READ | BLE_ATT_F_WRITE | BLE_ATT_F_WRITE_ENC);
  // AI: end

  // NimBLE 2.x: services start with the GATT server, which pAdv->start() below starts
  // Setup advertising with the service UUID
  DEBUG_PRINTLN(F("BLE Usermod: Starting advertising"));
  NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
  // 21 of 31 bytes: the flags take 3, the service UUID 18; the name is in the scan response (updateBroadcast())
  NimBLEAdvertisementData advertisement;
  advertisement.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);  // LE only: else dual-mode hosts may try BR/EDR
  advertisement.addServiceUUID(serviceUUID);
  pAdv->setAdvertisementData(advertisement);
  pAdv->setMinInterval(0x20);  // 20ms
  pAdv->setMaxInterval(0x40);  // 40ms
  pAdv->start();  // updateBroadcast() adds the scan response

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

// AI: below section - state in the advertisement
// Keeps advertising, with the current state in the packet. While a phone is connected, the board stays visible but
// refuses connections (BROADCAST_BUSY). Also starts advertising again when it has stopped (a connection ends it).
void BLEUsermod::updateBroadcast(bool isBusy) {
  using namespace ble_proto;
  const uint32_t now = millis();
  if (now - lastBroadcastCheck < BROADCAST_INTERVAL_MS) return;
  lastBroadcastCheck = now;

  // Already "no" one check before the WebSockets close (updateWifi()): the app then goes to BLE instead of reconnecting
  const bool hasWifi = WLEDNetwork.isConnected() && wifiOffChecks < WIFI_OFF_DELAY - 1;
  const Segment& seg = strip.getMainSegment();
  const uint32_t color = seg.colors[0];
  const uint8_t flags = (bri > 0 ? BROADCAST_ON : 0) | (isBusy ? BROADCAST_BUSY : 0) | (hasWifi ? BROADCAST_WIFI : 0);
  if ((flags ^ broadcast[0]) & BROADCAST_WIFI) siDirty = true;  // a connected phone gets the new IP address (or none) with the info
  const uint8_t preset = currentPlaylist > 0 ? currentPlaylist : currentPreset;  // a playlist is a preset too (1-250)
  uint8_t data[BROADCAST_LEN] = { flags, briLast, R(color), G(color), B(color), seg.mode, preset, seg.palette };  // same on/bri as /json/state
  for (int i = 0; i < 6; i++) data[8 + i] = macAddress >> (8 * (5 - i));

  NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
  const bool restart = !pAdv->isAdvertising() || ((flags ^ broadcast[0]) & BROADCAST_BUSY);
  if (!restart && memcmp(data, broadcast, sizeof(data)) == 0) return;

  if (restart) {
    pAdv->stop();
    pAdv->setConnectableMode(isBusy ? BLE_GAP_CONN_MODE_NON : BLE_GAP_CONN_MODE_UND);
    pAdv->setDiscoverableMode(BLE_GAP_DISC_MODE_GEN);  // the line above removes the flags Android's scan looks for
    // In units of 0.625 ms. Bluetooth 4.2 (classic ESP32) needs at least 100 ms when not connectable
    pAdv->setMinInterval(isBusy ? 0xA0 : 0x20);  // 100 ms, or 20 ms
    pAdv->setMaxInterval(isBusy ? 0xF0 : 0x40);  // 150 ms, or 40 ms
  }
  // 31 bytes: the name takes 2 + 11, the manufacturer data 2 + 2 (company ID) + BROADCAST_LEN
  char name[12];  // the GAP name (setup()); Android shows the advertised one in its paired devices
  snprintf(name, sizeof(name), "%s_%06X", NAME_PREFIX, (unsigned)(macAddress & 0xFFFFFF));
  uint8_t manufacturer[2 + BROADCAST_LEN] = { BROADCAST_COMPANY_ID & 0xFF, BROADCAST_COMPANY_ID >> 8 };
  memcpy(manufacturer + 2, data, sizeof(data));
  NimBLEAdvertisementData scanResponse;
  scanResponse.setName(name);
  scanResponse.setManufacturerData(manufacturer, sizeof(manufacturer));
  if (!pAdv->setScanResponseData(scanResponse)) return;  // tried again at the next check
  if (restart && !pAdv->start()) return;
  memcpy(broadcast, data, sizeof(data));
}
// AI: end

// AI: below section - SI + Request characteristics (Task 15)
// NimBLE host task: queue the write for loop(); WLED's state and JSON buffer aren't thread-safe
void BLEUsermod::onBleWrite(const uint8_t* data, size_t len, uint16_t connHandle) {
  std::lock_guard<std::mutex> lock(inboxMutex);
  peerHandle = connHandle;
  linkActive = true;
  receiveRequest(data, len);
}

// NimBLE host task, inboxMutex held: a write to Request, either a whole request (plain text) or a part of a longer one
// (see ble_characteristics.h). A complete request replaces one not yet started.
void BLEUsermod::receiveRequest(const uint8_t* data, size_t len) {
  using namespace ble_proto;
  if (len == 0) return;
  const uint8_t flags = data[0];
  const char* part = reinterpret_cast<const char*>(data);
  if (flags & FLAG_FIRST) {
    requestPartial = std::string();
    requestPartialLen = 0;
    firmwareLen = 0;
    if (len < FLAGS_LEN + HEADER_LEN) { requestErrorStatus = STATUS_BAD_REQUEST; return; }
    const size_t total = data[3] | data[4] << 8 | data[5] << 16 | static_cast<size_t>(data[6]) << 24;
    if (total == 0) { requestErrorStatus = STATUS_BAD_REQUEST; return; }
    const std::string line(part + FLAGS_LEN + HEADER_LEN, strnlen(part + FLAGS_LEN + HEADER_LEN, len - FLAGS_LEN - HEADER_LEN));
    const size_t lineLen = line.find('\n');
    if (line.compare(0, lineLen, "POST /update") == 0 || line.compare(0, 13, "POST /update?") == 0) {  // not collected: see writeFirmware()
      if (lineLen == std::string::npos || total <= lineLen + 1) { requestErrorStatus = STATUS_BAD_REQUEST; return; }
      firmwareLen = total - lineLen - 1;
      requestPartial.assign(part + FLAGS_LEN + HEADER_LEN + lineLen + 1, len - FLAGS_LEN - HEADER_LEN - lineLen - 1);
      requestInbox = line.substr(0, lineLen);
      requestWaiting = true;
      return;
    }
    const bool isUpload = line.compare(0, 12, "POST /upload") == 0;  // limited by the free memory only
    if (total > MAX_REQUEST_LEN && !isUpload) { requestErrorStatus = STATUS_PAYLOAD_TOO_LARGE; return; }
    if (total > getContiguousFreeHeap() || getContiguousFreeHeap() - total < MIN_HEAP_SIZE) {
      requestErrorStatus = isUpload ? STATUS_PAYLOAD_TOO_LARGE : STATUS_BUSY;
      return;
    }
    requestPartial.reserve(total);
    requestPartialLen = total;
    part += FLAGS_LEN + HEADER_LEN;
    len -= FLAGS_LEN + HEADER_LEN;
  } else if ((flags & ~FLAG_LAST) == 0) {
    part += FLAGS_LEN;
    len -= FLAGS_LEN;
    if (firmwareLen) {
      requestPartial.append(part, len);
      if (requestPartial.size() > UPDATE_WINDOW) { firmwareLen = 0; requestErrorStatus = STATUS_PAYLOAD_TOO_LARGE; }  // the phone didn't wait
      return;
    }
    if (requestPartialLen == 0) return;  // rest of a refused request
  } else {  // plain text
    requestPartial = std::string();
    requestPartialLen = 0;
    firmwareLen = 0;
    requestInbox.assign(part, len);
    requestWaiting = true;
    return;
  }
  const bool tooLong = len > requestPartialLen - requestPartial.size();
  if (!tooLong) requestPartial.append(part, len);
  if (!tooLong && !(flags & FLAG_LAST)) return;  // more to come
  if (!tooLong && requestPartial.size() == requestPartialLen) {
    requestInbox = std::move(requestPartial);
    requestWaiting = true;
  } else {
    requestErrorStatus = STATUS_BAD_REQUEST;
  }
  requestPartial = std::string();
  requestPartialLen = 0;
}

// NimBLE host task
void BLEUsermod::onBleSubscribe(Channel ch, bool notify, uint16_t connHandle) {
  peerHandle = connHandle;
  linkActive = true;
  subscribed[ch] = notify;
  // No state push on subscribe: Chrome on ChromeOS lost notifications sent before its subscribe call
  // had finished (2026-12-05). The phone asks for the state after subscribing instead (GET /json/si).
}

// While the phone has work to do it asks for a fast connection, but Android apps can't ask for less than about 15 ms.
// The board can: twice as many exchanges. The phone ends it by asking for its normal interval again.
// Asks again after a while: the phone refuses if another change to the connection is in progress.
void BLEUsermod::askForFastest() {
  if (millis() - lastFastestAsk < FASTEST_RETRY_MS) return;
  lastFastestAsk = millis();
  NimBLEServer* server = static_cast<NimBLEServer*>(pServer);
  const NimBLEConnInfo phone = server->getPeerInfo(0);  // only one can be connected
  if (phone.getConnInterval() <= FASTEST_INTERVAL || phone.getConnInterval() > PHONE_FAST_INTERVAL) return;
  server->updateConnParams(phone.getConnHandle(), FASTEST_INTERVAL, FASTEST_INTERVAL, phone.getConnLatency(), phone.getConnTimeout());
}

void BLEUsermod::resetLink() {
  {
    std::lock_guard<std::mutex> lock(inboxMutex);
    requestInbox.clear();
    requestWaiting = false;
    requestPartial = std::string();
    requestPartialLen = 0;
    firmwareLen = 0;
    requestErrorStatus = 0;
  }
  dropUpdate();
  for (uint8_t ch = 0; ch < CH_COUNT; ch++) {
    subscribed[ch] = false;
    tx[ch] = TxMessage();  // also frees the body
  }
  siDirty = false;
  linkActive = false;
}

void BLEUsermod::processInbox() {
  std::string request;
  bool haveRequest = false;
  uint16_t requestError = 0;
  {
    std::lock_guard<std::mutex> lock(inboxMutex);
    if (requestWaiting) { request.swap(requestInbox); requestWaiting = false; haveRequest = true; }
    requestError = requestErrorStatus;
    requestErrorStatus = 0;
  }
  if (haveRequest) handleRequest(request);
  else if (requestError && subscribed[CH_REQUEST]) startMessage(CH_REQUEST, requestError, std::vector<uint8_t>());
}

static String urlDecode(const std::string& text, bool plusIsSpace) {
  String result;
  for (size_t i = 0; i < text.size(); i++) {
    if (text[i] == '%' && i + 2 < text.size() && isxdigit(text[i + 1]) && isxdigit(text[i + 2])) {
      result += static_cast<char>(strtol(text.substr(i + 1, 2).c_str(), nullptr, 16));
      i += 2;
      continue;
    }
    result += plusIsSpace && text[i] == '+' ? ' ' : text[i];
  }
  return result;
}

// Content type of a file from its name (PROGMEM), nullptr if it isn't one of these
static const char* contentType(const String& path) {
  static const struct { const char* extension; const char* type; } types[] = {
    { ".json", CONTENT_TYPE_JSON }, { ".htm", CONTENT_TYPE_HTML }, { ".css", CONTENT_TYPE_CSS }, { ".js", CONTENT_TYPE_JAVASCRIPT },
    { ".gif", "image/gif" }, { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".ico", "image/x-icon" }, { ".svg", "image/svg+xml" },
  };
  for (const auto& entry : types) if (path.endsWith(entry.extension)) return entry.type;
  return nullptr;
}

// RequestData for a request over BLE, so that it's answered from the same route table as HTTP
class BLEUsermod::BleRequestData : public RequestData {
  public:
    BleRequestData(BLEUsermod& ble, const std::string& path, const std::string& query, const std::string& etag, char* body = nullptr, size_t bodyLen = 0)
      : body(body), bodyLen(bodyLen), _ble(ble), _path(urlDecode(path, false)), _query('&' + query + '&'), _etag(etag) {}
    char* const body;  // a POST's content, nullptr if it has none
    const size_t bodyLen;
    const String& path() const override { return _path; }
    bool hasArg(const __FlashStringHelper* name) const override {
      std::string arg = std::string("&") + reinterpret_cast<const char*>(name);  // flash is memory-mapped on ESP32
      return _query.find(arg + '=') != std::string::npos || _query.find(arg + '&') != std::string::npos;
    }
    String arg(const __FlashStringHelper* name) const override {
      std::string key = std::string("&") + reinterpret_cast<const char*>(name) + '=';
      size_t start = _query.find(key);
      if (start == std::string::npos) return String();
      start += key.size();
      return urlDecode(_query.substr(start, _query.find('&', start) - start), true);
    }
    void send(const StaticPage& page) override {
      String uploaded = page.file ? String(FPSTR(page.file)) : String();
      if (uploaded.length() > 0 && findFile(uploaded)) sendFile(uploaded, false);  // instead of the compiled-in page
      else _ble.sendStaticPage(page, _etag);
    }
    Print& beginText(int code, const char* type) override {
      _textCode = code;
      _text.print("Content-Type: ");
      _text.print(FPSTR(type));
      _text.print("\n\n");
      return _text;
    }
    void endText() override {
      _ble.startMessage(CH_REQUEST, _textCode, std::vector<uint8_t>(_text.begin(), _text.end()), true);
    }
    void sendFile(const String& path, bool download) override {
      strip.waitForBus();  // accessing FS can cause output glitches on single core MCUs
      const bool compressed = !WLED_FS.exists(path);  // only there as .gz, see findFile()
      File file = WLED_FS.open(compressed ? path + ".gz" : path, "r");
      if (!file) {
        _ble.startMessage(CH_REQUEST, ble_proto::STATUS_NOT_FOUND, std::vector<uint8_t>());
        return;
      }
      std::string meta;
      if (contentType(path)) meta += std::string("Content-Type: ") + contentType(path) + '\n';
      if (compressed) meta += "Content-Encoding: gzip\n";
      if (download) meta += std::string("Content-Disposition: attachment; filename=\"") + path.substring(path.lastIndexOf('/') + 1).c_str() + "\"\n";
      meta += '\n';
      const size_t len = file.size();
      _ble.startMessage(CH_REQUEST, ble_proto::STATUS_OK, std::vector<uint8_t>(meta.begin(), meta.end()), true);
      _ble.tx[CH_REQUEST].file = file;
      _ble.tx[CH_REQUEST].fileLen = len;
    }
  private:
    BLEUsermod& _ble;
    String _path;
    std::string _query;
    const std::string& _etag;
    StreamString _text;  // header lines and generated text
    uint16_t _textCode = 0;
};

static const char success[] = "{\"success\":true}";  // answer to a POST that asks for nothing back, as over HTTP

// POST /json/state, /json/si: a state patch. With "v":true the answer is the same as for GET, as over HTTP
void BLEUsermod::receiveState(BleRequestData& req) {
  bool valid = false;
  bool verbose = false;
  if (req.body) {
    if (!requestJSONBufferLock(USERMOD_ID_BLE)) {
      startMessage(CH_REQUEST, ble_proto::STATUS_BUSY, std::vector<uint8_t>());
      return;
    }
    DeserializationError error = deserializeJson(*pDoc, req.body);  // parsed in place
    JsonObject root = pDoc->as<JsonObject>();
    valid = !error && !root.isNull();
    if (valid) verbose = deserializeState(root);
    releaseJSONBufferLock();
  }
  uint16_t status = valid ? ble_proto::STATUS_OK : ble_proto::STATUS_BAD_REQUEST;
  std::vector<uint8_t> answer;
  if (verbose) status = buildJson(getJsonTarget(req.path()), req, answer);
  if (valid && !verbose) answer.assign(success, success + strlen(success));
  startMessage(CH_REQUEST, status, std::move(answer));
}

// POST /json/cfg: the same rules and answers as over HTTP, incl. the settings PIN ({"error":n} when refused)
void BLEUsermod::receiveSettings(BleRequestData& req) {
  uint8_t errorCode = ERR_JSON; // no body: same code as unparseable JSON
  const uint16_t status = req.body ? receiveConfig(req.body, USERMOD_ID_BLE, true, &errorCode) : ble_proto::STATUS_BAD_REQUEST;
  std::vector<uint8_t> answer;
  if (status == ble_proto::STATUS_OK) answer.assign(success, success + strlen(success));
  else if (errorCode != ERR_NONE) {
    char error[16];
    const int len = snprintf_P(error, sizeof(error), PSTR("{\"error\":%u}"), errorCode); // as serveJsonError() sends it
    answer.assign(error, error + len);
  }
  startMessage(CH_REQUEST, status, std::move(answer));
}

// POST /upload?name=<file name>: stores the body as a file, with the same steps as an upload over HTTP
void BLEUsermod::receiveUpload(BleRequestData& req) {
  const String name = req.arg(F("name"));
  uint16_t status = ble_proto::STATUS_BAD_REQUEST;
  const __FlashStringHelper* text = F("File name or content missing");
  if (!correctPIN) {
    status = ble_proto::STATUS_UNAUTHORIZED;
    text = F("Please unlock settings using PIN code!");
  }
  const bool secrets = name.indexOf(F("wsec.json")) >= 0;  // never overwrite passwords and OTA lock
  if (secrets) {
    status = ble_proto::STATUS_FORBIDDEN;
    text = F("Access Denied");
  }
  if (correctPIN && !secrets && name.length() > 0 && req.body) {
    strip.waitForBus();  // accessing FS can cause output glitches on single core MCUs
    File file = openUpload(name);
    const bool complete = file && file.write(reinterpret_cast<const uint8_t*>(req.body), req.bodyLen) == req.bodyLen;
    status = complete ? ble_proto::STATUS_OK : ble_proto::STATUS_INSUFFICIENT_STORAGE;
    text = F("Upload failed, storage full?");
    if (complete) text = closeUpload(file, name);
    if (!complete && file) file.close();
  }
  req.beginText(status, CONTENT_TYPE_PLAIN).print(text);
  req.endText();
}

// GET /json...: the same answers as over HTTP, see serveJson() (wled00/json.cpp)
void BLEUsermod::sendJson(BleRequestData& req) {
  const JsonTarget target = getJsonTarget(req.path());
  std::vector<uint8_t> answer;
  if (target == JsonTarget::PaletteNames) {  // constant JSON in flash, as HTTP sends it: no copy in RAM
    startMessage(CH_REQUEST, ble_proto::STATUS_OK, std::move(answer), false,
                 reinterpret_cast<const uint8_t*>(JSON_palette_names), strlen_P(JSON_palette_names));
    return;
  }
  const uint16_t status = buildJson(target, req, answer);
  startMessage(CH_REQUEST, status, std::move(answer));
}

// GET /presets.json. The file is read all at once, not while sending: WLED changes it in place, but not during this
// call (both run in the main loop).
void BLEUsermod::sendPresets(BleRequestData& req) {
  strip.waitForBus();  // accessing FS can cause output glitches on single core MCUs
  const String name = FPSTR(getPresetsFileName());
  File file;
  if (WLED_FS.exists(name)) file = WLED_FS.open(name, "r");
  if (!file) {
    startMessage(CH_REQUEST, ble_proto::STATUS_NOT_FOUND, std::vector<uint8_t>());
    return;
  }
  static const char meta[] = "Content-Type: application/json\n\n";
  const size_t metaLen = strlen(meta);
  const size_t size = file.size();
  std::vector<uint8_t> answer;
  bool complete = false;
  if (getContiguousFreeHeap() >= metaLen + size + MIN_HEAP_SIZE) {
    answer.resize(metaLen + size);
    memcpy(answer.data(), meta, metaLen);
    complete = file.read(answer.data() + metaLen, size) == size;
  }
  file.close();
  if (complete) startMessage(CH_REQUEST, ble_proto::STATUS_OK, std::move(answer), true);
  else startMessage(CH_REQUEST, ble_proto::STATUS_BUSY, std::vector<uint8_t>());
}

// GET /skin.css: the uploaded one, or 200 and empty CSS as over HTTP, because the page's start-up fails on a 404
// (loadSkinCSS() in index.js rejects on error).
// TODO: rather make loadSkinCSS() accept a missing skin, and answer 404 here (upstream web UI change).
void BLEUsermod::sendSkin(BleRequestData& req) {
  String uploaded = req.path();
  if (findFile(uploaded)) {
    req.sendFile(uploaded, false);
    return;
  }
  req.beginText(ble_proto::STATUS_OK, CONTENT_TYPE_CSS);
  req.endText();
}

// GET /live: the current LED colors for "Peek", in the same format as over WebSocket. The phone asks for each picture,
// so a slow connection gets fewer of them.
void BLEUsermod::sendLiveLeds(BleRequestData& req) {
  std::vector<uint8_t> answer(buildLiveLeds(nullptr, 0));
  buildLiveLeds(answer.data(), answer.size());
  startMessage(CH_REQUEST, ble_proto::STATUS_OK, std::move(answer));
}

// WLED leaves WiFi off as long as wifiOff is set (WLED::handleConnection())
static void switchWifiOff() {
  wifiOff = true;
  #ifndef WLED_DISABLE_ESPNOW
  if (statusESPNow == ESP_NOW_STATE_ON) {
    wled::espNow.stop();
    statusESPNow = ESP_NOW_STATE_UNINIT;
  }
  #endif
  MDNS.end();  // first, as in WLED::initConnection(): it would use the closed connection
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  apActive = false;
  interfacesInited = false;
}

// Not before a phone is paired: the board couldn't be reached at all
bool BLEUsermod::wantsWifiOff() {
  return noWifi && pServer != nullptr && NimBLEDevice::getNumBonds() > 0 && !WLEDNetwork.isEthernet();
}

// Switches WiFi off or back on when the setting or the paired phones have changed
void BLEUsermod::updateWifi() {
  const uint32_t now = millis();
  if (update || doReboot || now - lastWifiCheck < WIFI_CHECK_INTERVAL_MS) return;  // an update has its own rules
  lastWifiCheck = now;
  if (!wantsWifiOff()) {
    wifiOffChecks = 0;
    if (wifiOff) {
      wifiOff = false;
      forceReconnect = true;
    }
  } else if (!wifiOff) {
    if (++wifiOffChecks > WIFI_OFF_DELAY) {
      switchWifiOff();
      siDirty = true;  // a connected phone learns that there is no IP address any more
    }
    #ifdef WLED_ENABLE_WEBSOCKETS
    else if (wifiOffChecks == WIFI_OFF_DELAY) ws.closeAll(1012);  // as before a restart: otherwise the app takes up to a minute to notice
    #endif
  } else if (!apActive && WiFi.getMode() != WIFI_OFF && WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
    WiFi.mode(WIFI_OFF);  // switched on by a search for networks (at startup, or from the WiFi settings page)
  }
}

void BLEUsermod::answerText(uint16_t status, const String& text) {
  startMessage(CH_REQUEST, status, std::vector<uint8_t>(text.begin(), text.end()));
}

// POST /update?skipValidation=1: starts a firmware update, the same rules as over HTTP. The firmware follows, see writeFirmware()
void BLEUsermod::receiveUpdate(BleRequestData& req) {
  dropUpdate();  // one that the phone gave up
  uint16_t status = ble_proto::STATUS_BAD_REQUEST;
  String error;
  size_t len;
  {
    std::lock_guard<std::mutex> lock(inboxMutex);
    len = firmwareLen;
  }
  #ifdef WLED_DISABLE_OTA
  status = ble_proto::STATUS_NOT_IMPLEMENTED;
  error = F("This build does not support OTA update.");
  #else
  if (len == 0) error = F("No firmware");
  else if (getOTALock()) {
    status = ble_proto::STATUS_UNAUTHORIZED;
    error = getOTALock();
  } else if (Update.isRunning()) {
    status = ble_proto::STATUS_BUSY;
    error = F("Another update is running");
  } else {
    update = createOTA();
    if (update && beginOTA(update, len, req.arg(F("skipValidation")) == "1")) {
      switchWifiOff();  // about twice as fast without
      firmwareWritten = 0;
      confirmFirmware();
      return;
    }
    status = ble_proto::STATUS_INTERNAL_ERROR;
    error = getOTAResult(update).second;
    dropUpdate();
  }
  #endif
  {
    std::lock_guard<std::mutex> lock(inboxMutex);
    firmwareLen = 0;  // ignore what still arrives
  }
  answerText(status, error);
}

// Tells the phone how much of the firmware it may send by now (the request line isn't counted, so it's a little less)
void BLEUsermod::confirmFirmware() {
  firmwareConfirmed = firmwareWritten;
  lastFirmwareWrite = millis();
  answerText(ble_proto::STATUS_CONTINUE, String(firmwareWritten + UPDATE_WINDOW));
}

// Writes what has arrived of the firmware to flash
void BLEUsermod::writeFirmware() {
  if (!update) return;
  std::string part;
  size_t len;
  {
    std::lock_guard<std::mutex> lock(inboxMutex);
    if (requestWaiting) return;  // the data belongs to that request
    len = firmwareLen;
    if (len) part.swap(requestPartial);
  }
  if (len == 0) {  // the phone gave up
    dropUpdate();
    return;
  }
  String error;
  if (part.empty()) {
    if (millis() - lastFirmwareWrite < UPDATE_TIMEOUT_MS) return;
    error = F("No more data arrived");
  } else {
    const bool isLast = firmwareWritten + part.size() >= len;
    writeOTA(update, firmwareWritten, reinterpret_cast<uint8_t*>(&part[0]), part.size(), isLast);
    firmwareWritten += part.size();
    lastFirmwareWrite = millis();
    if (!isLast && !hasOTAFailed(update)) {
      if (firmwareWritten - firmwareConfirmed >= UPDATE_STEP) confirmFirmware();
      return;
    }
    error = getOTAResult(update).second;  // empty: done
  }
  {
    std::lock_guard<std::mutex> lock(inboxMutex);
    firmwareLen = 0;
    requestPartial = std::string();
  }
  doReboot = true;  // also after an error: gets WiFi back
  if (error.length() > 0) {
    answerText(ble_proto::STATUS_INTERNAL_ERROR, error);
    dropUpdate();
  } else answerText(ble_proto::STATUS_OK, F("Update successful! Rebooting now..."));
}

// Ends an update that isn't complete: the current firmware stays active. Restarts WLED, also to get WiFi back
void BLEUsermod::dropUpdate() {
  if (!update) return;
  DEBUG_PRINTF_P(PSTR("BLE: update dropped after %u bytes\n"), firmwareWritten);
  endOTA(update);
  update = nullptr;
  doReboot = true;
}

// Takes the text up to the next separator (or all of it) off the start of text
static std::string takeUntil(std::string& text, char separator) {
  const size_t end = text.find(separator);
  std::string part = text.substr(0, end);
  text.erase(0, end == std::string::npos ? end : end + 1);
  return part;
}

// Request line: "<METHOD> <path>[ <etag>]" (etag: of the copy the phone has, only used for web UI pages).
// A POST's body follows on the next line; it is parsed in place.
void BLEUsermod::handleRequest(std::string& request) {
  // Requests answered by the usermod itself. A path also matches everything below it, as in the web server
  struct Route {
    const char* method;
    const char* path;
    void (BLEUsermod::*handler)(BleRequestData& req);
  };
  static const Route routes[] = {
    { "POST", "/json/cfg",     &BLEUsermod::receiveSettings },
    { "POST", "/json/state",   &BLEUsermod::receiveState },
    { "POST", "/json/si",      &BLEUsermod::receiveState },
    { "POST", "/upload",       &BLEUsermod::receiveUpload },
    { "POST", "/update",       &BLEUsermod::receiveUpdate },
    { "GET",  "/json",         &BLEUsermod::sendJson },
    { "GET",  "/presets.json", &BLEUsermod::sendPresets },
    { "GET",  "/skin.css",     &BLEUsermod::sendSkin },
    { "GET",  "/live",         &BLEUsermod::sendLiveLeds },
  };

  if (!subscribed[CH_REQUEST]) {
    DEBUG_PRINTLN(F("BLE: request ignored - phone isn't subscribed to Request"));
    return;
  }
  const size_t lineEnd = request.find('\n');
  char* body = lineEnd == std::string::npos ? nullptr : &request[lineEnd + 1];
  const size_t bodyLen = body ? request.size() - lineEnd - 1 : 0;
  std::string line = request.substr(0, request.find_first_of("\r\n"));
  const std::string method = takeUntil(line, ' ');
  std::string query = takeUntil(line, ' ');
  const std::string path = takeUntil(query, '?');
  const std::string etag = takeUntil(line, ' ');
  if (method.empty() || path.empty() || path[0] != '/') {
    startMessage(CH_REQUEST, ble_proto::STATUS_BAD_REQUEST, std::vector<uint8_t>());
    return;
  }

  BleRequestData req(*this, path, query, etag, body, bodyLen);
  for (const Route& route : routes) {
    const size_t len = strlen(route.path);
    if (method != route.method || path.compare(0, len, route.path) != 0) continue;
    if (path.size() > len && path[len] != '/') continue;
    (this->*route.handler)(req);
    return;
  }
  const bool isGet = method == "GET";
  if (isGet && handleRoute(req)) return;  // the routes shared with HTTP: web UI pages
  String file = req.path();
  if (isGet && findFile(file)) {  // as HTTP does for an unknown path
    req.sendFile(file, false);
    return;
  }
  startMessage(CH_REQUEST, isGet ? ble_proto::STATUS_NOT_FOUND : ble_proto::STATUS_METHOD_NOT_ALLOWED, std::vector<uint8_t>());
}

// Compiled-in page: header lines, then the bytes straight from flash (no copy in RAM). 304 with only the ETag line
// when the phone already has this version. The ETag is the one HTTP sends, so the app can share one cache for both.
// As over HTTP, only a 200 has an ETag: the PIN page (401) must not be cached in place of the page that was asked for.
void BLEUsermod::sendStaticPage(const StaticPage& page, const std::string& knownEtag) {
  std::string meta;
  bool notModified = false;
  if (page.code == ble_proto::STATUS_OK) {
    char etag[32];
    generateEtag(etag, 0);
    notModified = (knownEtag == etag);
    meta = std::string("ETag: ") + etag + '\n';
  }
  if (!notModified) {
    meta += "Content-Type: ";
    meta += page.type;  // PROGMEM, but flash is memory-mapped on ESP32
    meta += '\n';
    if (page.gzip) meta += "Content-Encoding: gzip\n";
  }
  meta += '\n';
  std::vector<uint8_t> body(meta.begin(), meta.end());
  if (notModified) startMessage(CH_REQUEST, ble_proto::STATUS_NOT_MODIFIED, std::move(body), true);
  else startMessage(CH_REQUEST, page.code, std::move(body), true, page.data, page.len);
}

// The JSON answer to GET /json... (req: for its parameters), copied to out
uint16_t BLEUsermod::buildJson(JsonTarget target, const RequestData& req, std::vector<uint8_t>& out) {
  if (target == JsonTarget::Unknown || target == JsonTarget::Live) return ble_proto::STATUS_NOT_IMPLEMENTED;  // unknown: as HTTP
  if (!requestJSONBufferLock(USERMOD_ID_BLE)) return ble_proto::STATUS_BUSY;
  if      (target == JsonTarget::ModeData) serializeModeData(pDoc->to<JsonArray>());
  else if (target == JsonTarget::Effects)  serializeJsonTarget(target, req, pDoc->to<JsonArray>());
  else                                     serializeJsonTarget(target, req, pDoc->to<JsonObject>());
  size_t len = measureJson(*pDoc);
  out.resize(len + 1);  // serializeJson() also writes a terminating NUL
  serializeJson(*pDoc, reinterpret_cast<char*>(out.data()), out.size());
  out.resize(len);
  releaseJSONBufferLock();
  return ble_proto::STATUS_OK;
}

// Same array as HTTP's /json/fxdata (respondModeData(), wled00/json.cpp): for each effect, the text after '@' in its
// data, or "" without one; removed effects (empty data) are left out. HTTP writes it straight into its send buffer;
// here it goes through the JSON buffer (about 10 KB for ~220 effects, well within its size on ESP32).
void BLEUsermod::serializeModeData(JsonArray arr) {
  char line[256];
  for (size_t i = 0; i < strip.getModeCount(); i++) {
    strncpy_P(line, strip.getModeData(i), sizeof(line) - 1);
    line[sizeof(line) - 1] = '\0';
    if (line[0] == '\0') continue;
    char* params = strchr(line, '@');
    arr.add(params ? params + 1 : line + strlen(line));  // char* (not const): ArduinoJson copies the text
  }
}

void BLEUsermod::queueSiPush() {
  if (lastInterfaceUpdate != seenInterfaceUpdate) {  // WLED just pushed (or scheduled) a /ws update
    seenInterfaceUpdate = lastInterfaceUpdate;
    siDirty = true;
  }
  if (!subscribed[CH_SI]) {
    siDirty = false;
    return;
  }
  if (!siDirty || tx[CH_SI].active) return;  // never cut an SI message short; the next one follows it

  std::vector<uint8_t> body;
  static const std::string none;
  BleRequestData req(*this, "/json/si", none, none);
  if (buildJson(JsonTarget::StateInfo, req, body) != ble_proto::STATUS_OK) return;  // {"state","info"} as /ws sends; JSON buffer busy: try again next loop
  startMessage(CH_SI, ble_proto::STATUS_OK, std::move(body));
  siDirty = false;
}

void BLEUsermod::startMessage(Channel ch, uint16_t status, std::vector<uint8_t>&& body, bool meta, const uint8_t* ext, size_t extLen) {
  TxMessage& m = tx[ch];
  m.body = std::move(body);
  m.meta = meta;
  m.ext = ext;
  m.extLen = ext ? extLen : 0;
  m.file = File();
  m.fileLen = 0;
  m.status = status;
  m.sent = 0;
  m.headerSent = false;
  m.active = true;
  m.lastProgress = millis();
}

// Sends one chunk per BLE_CHUNK_INTERVAL_MS (or up to CHUNKS_PER_LOOP per loop when that is 0), taking turns
// between SI and Request so a long answer doesn't hold up SI pushes. Chunks are at most
// BLE_MAX_CHUNK_LEN bytes. NimBLE refuses a chunk when its buffers are full; it is retried next loop.
void BLEUsermod::sendChunks() {
  uint16_t handle = peerHandle;
  uint16_t mtu = static_cast<NimBLEServer*>(pServer)->getPeerMTU(handle);
  if (mtu < ble_proto::MTU_DEFAULT) mtu = ble_proto::MTU_DEFAULT;
  if (mtu > ble_proto::MTU_MAX) mtu = ble_proto::MTU_MAX;
  size_t maxChunk = std::min<size_t>(mtu - ble_proto::ATT_NOTIFY_OVERHEAD, BLE_MAX_CHUNK_LEN);

  uint32_t now = millis();
  for (uint8_t ch = 0; ch < CH_COUNT; ch++) {
    TxMessage& m = tx[ch];
    if (m.active && (!subscribed[ch] || now - m.lastProgress > TX_STALL_TIMEOUT_MS)) {
      DEBUG_PRINTLN(F("BLE: dropping a message that can't be delivered"));
      m = TxMessage();
    }
  }

  if (BLE_CHUNK_INTERVAL_MS && now - lastChunkAt < BLE_CHUNK_INTERVAL_MS) return;
  uint8_t budget = BLE_CHUNK_INTERVAL_MS ? 1 : CHUNKS_PER_LOOP;
  while (budget) {
    bool any = false;
    uint8_t start = nextChannel;
    for (uint8_t i = 0; i < CH_COUNT && budget; i++) {
      uint8_t ch = (start + i) % CH_COUNT;
      if (!tx[ch].active) continue;
      any = true;
      if (!sendNextChunk(static_cast<Channel>(ch), handle, maxChunk)) return;  // out of buffers
      nextChannel = (ch + 1) % CH_COUNT;  // the other characteristic goes first next time
      budget--;
    }
    if (!any) return;
  }
}

bool BLEUsermod::sendNextChunk(Channel ch, uint16_t handle, size_t maxChunk) {
  TxMessage& m = tx[ch];
  uint8_t buf[ble_proto::MTU_MAX];
  size_t pos = ble_proto::FLAGS_LEN;
  uint8_t flags = 0;

  size_t total = m.body.size() + m.extLen + m.fileLen;  // body (JSON or header lines), then ext (flash) or file
  if (!m.headerSent) {
    flags |= ble_proto::FLAG_FIRST | (m.meta ? ble_proto::FLAG_META : 0);
    uint32_t len = total;
    buf[pos++] = m.status & 0xFF;
    buf[pos++] = m.status >> 8;
    for (uint8_t i = 0; i < 4; i++) buf[pos++] = (len >> (8 * i)) & 0xFF;
  }
  size_t n = std::min(maxChunk - pos, total - m.sent);
  size_t fromBody = m.sent < m.body.size() ? std::min(n, m.body.size() - m.sent) : 0;
  if (fromBody) memcpy(buf + pos, m.body.data() + m.sent, fromBody);
  if (n > fromBody && m.ext) memcpy_P(buf + pos + fromBody, m.ext + (m.sent + fromBody - m.body.size()), n - fromBody);
  if (n > fromBody && m.fileLen) {
    const size_t filePos = m.sent + fromBody - m.body.size();
    if (!m.file.seek(filePos) || m.file.read(buf + pos + fromBody, n - fromBody) != n - fromBody) {  // changed or deleted meanwhile
      DEBUG_PRINTLN(F("BLE: reading a file failed, message dropped"));
      m = TxMessage();
      return true;
    }
  }
  pos += n;
  if (m.sent + n == total) flags |= ble_proto::FLAG_LAST;
  buf[0] = flags;

  if (!static_cast<NimBLECharacteristic*>(pChar[ch])->notify(buf, pos, handle)) return false;

  m.headerSent = true;
  m.sent += n;
  m.lastProgress = millis();
  lastChunkAt = m.lastProgress;
  if (flags & ble_proto::FLAG_LAST) m = TxMessage();  // done; frees the body
  return true;
}
// AI: end

/*
 * setPairingMode() - Enable/disable pairing mode
 * Called by onPairButtonDoubleClick() or when timeout expires
 */
void BLEUsermod::setPairingMode(bool enable) {
  if (pairingMode == enable) return;  // No change

  pairingMode = enable;

  if (enable) {
    pairingModeStartTime = millis();
    DEBUG_PRINT(F("BLE Usermod: pairing mode ENABLED for "));
    DEBUG_PRINT(PAIRING_TIMEOUT_SEC);
    DEBUG_PRINTLN(F(" seconds"));
  } else {
    DEBUG_PRINTLN(F("BLE Usermod: pairing mode DISABLED - re-locking"));
  }

  // Advertising stays on in both modes so bonded phones can reconnect; only new bonds are gated.
  // AI: below section - allow new bonds only during the pairing window (security #3)
  if (pServer != nullptr) {
    NimBLEDevice::setSecurityAuth(enable, true, true);  // bonding=enable, MITM=true, SC=true
  }
  // AI: end
}

// AI: below section - disconnect connections that are not encrypted with a bond (security #4)
/*
 * enforceBondedOnly() - Called from loop() about once a second
 * onAuthenticationComplete() already rejects failed or unbonded pairings; this catches phones
 * that connect but never encrypt. The timeout is paused while pairing mode is on.
 */
void BLEUsermod::enforceBondedOnly() {
  if (pServer == nullptr) return;
  uint32_t now = millis();
  if (now - lastAuthCheck < AUTH_CHECK_INTERVAL_MS) return;
  lastAuthCheck = now;

  NimBLEServer* pSrv = static_cast<NimBLEServer*>(pServer);
  std::vector<uint16_t> peers = pSrv->getPeerDevices();

  // Forget connections that have closed
  for (auto& p : pendingConns) {
    if (p.used && std::find(peers.begin(), peers.end(), p.handle) == peers.end()) p.used = false;
  }

  for (uint16_t handle : peers) {
    NimBLEConnInfo info = pSrv->getPeerInfoByHandle(handle);
    PendingConn* entry = nullptr;
    PendingConn* freeSlot = nullptr;
    for (auto& p : pendingConns) {
      if (p.used && p.handle == handle) entry = &p;
      else if (!p.used && freeSlot == nullptr) freeSlot = &p;
    }

    if (info.isEncrypted() && info.isBonded()) {
      if (entry != nullptr) entry->used = false;  // authorized
      continue;
    }

    if (entry == nullptr) {
      if (freeSlot == nullptr) {  // cannot track it, so do not trust it
        pSrv->disconnect(handle);
        continue;
      }
      *freeSlot = { handle, now, true };
      continue;
    }

    if (pairingMode) {
      entry->since = now;  // pause the clock during the pairing window
    } else if (now - entry->since > AUTH_TIMEOUT_MS) {
      DEBUG_PRINTLN(F("BLE Usermod: unbonded connection timed out - disconnecting"));
      pSrv->disconnect(handle);
      entry->used = false;
    }
  }
}
// AI: end

// AI: below section - detect a pairing button double-click without touching wled00/button.cpp
/*
 * handleButton() - WLED calls this every button cycle, for each configured button, before its own handling.
 * Returns false so WLED still handles the button normally (short press, long press, and its own
 * double-press preset if one is assigned). Same timing as WLED: two short presses (< 600 ms),
 * the second starting within 350 ms of the first release.
 */
bool BLEUsermod::handleButton(uint8_t b) {
  if (!enabled || pServer == nullptr || b != pairButton || !isPairable(b)) return false;  // its type may change at runtime

  uint32_t now = millis();
  if (btnFirstReleaseTime && now - btnFirstReleaseTime > BTN_DOUBLE_PRESS_MS && !btnWasPressed) {
    btnFirstReleaseTime = 0;  // second press never came
  }

  bool pressed = isButtonPressed(b);
  if (pressed == btnWasPressed || now - btnEdgeTime < BTN_DEBOUNCE_MS) return false;
  btnWasPressed = pressed;
  btnEdgeTime = now;

  if (pressed) {  // press edge
    btnPressTime = now;
    return false;
  }

  // release edge
  if (now - btnPressTime >= BTN_LONG_PRESS_MS) {  // long press: not part of a double-click
    btnFirstReleaseTime = 0;
  } else if (btnFirstReleaseTime && btnPressTime - btnFirstReleaseTime <= BTN_DOUBLE_PRESS_MS) {
    btnFirstReleaseTime = 0;
    onPairButtonDoubleClick();
  } else {
    btnFirstReleaseTime = now;  // first short press; wait for the second
  }
  return false;
}

// Momentary buttons only: a double-click on a switch or an analog input isn't a deliberate action
bool BLEUsermod::isPairable(int b) {
  if (b < 0 || b >= (int)buttons.size()) return false;  // int: a received value can be out of range
  const Button& btn = buttons[b];
  return btn.pin >= 0 && (btn.type == BTN_TYPE_PUSH || btn.type == BTN_TYPE_PUSH_ACT_HIGH || btn.type == BTN_TYPE_TOUCH);
}
// AI: end

/*
 * onPairButtonDoubleClick() - Called by handleButton() when the pairing button is double-clicked
 * Enables pairing mode for 30 seconds
 */
void BLEUsermod::onPairButtonDoubleClick() {
  DEBUG_PRINTLN(F("BLE Usermod: pairing button double-click detected"));
  setPairingMode(true);
}

// ============================================================================
// Usermod Registration
// ============================================================================

static BLEUsermod instance;
REGISTER_USERMOD(instance);
