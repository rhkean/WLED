/*
 * CAN2WLED usermod
 *
 * Listens on the ESP32 TWAI (CAN) controller, to run a preset when a received frame matches a rule.
 * So far: settings, and starting and stopping the controller. Received frames are not evaluated yet.
 *
 * The controller's acceptance filter is set from the rule IDs each time the bus starts (at boot and when settings are
 * saved), so that frames no rule needs cause as few interrupts as possible. The driver's filter only passes one ID
 * format, so with both formats in the rules there is no filter.
 *
 * The controller always runs in listen-only mode: it never sends a frame or an acknowledge, so it cannot disturb
 * the car's bus.
 *
 * Config keys (cfg.json "um" -> "CAN2WLED"): br bitrate, pin [RX, TX], ext extended IDs allowed, rules
 * (array) with n name, ps preset, ex extended ID, id ID, rf RaceChrono formula, and depending on rf: eq formula, or
 * dm data mask and dv data value (hex strings; dm/dv: 2 digits per byte, spaces ignored).
 * The settings page names the rule fields CAN2WLED:rules:<index>:<key>. Saved through /json/cfg (fJ()), they arrive
 * as the rules array; saved through the settings form (set.cpp), as an object with "<index>:<key>" keys, because the
 * form handler splits off only one level. readFromConfig() accepts both.
 */
#include "wled.h"
#include "soc/soc_caps.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"
#include "can_equation.h"
#include "can_filter.h"
#include "settings_js.h"   // generated from settings.js by settings_js.py

static_assert(SOC_TWAI_SUPPORTED, "CAN2WLED needs a chip with a TWAI (CAN) controller");

#ifdef BOARD_HAS_PSRAM
static constexpr uint8_t  MAX_RULES        = 32;      // rules per board
#else
static constexpr uint8_t  MAX_RULES        = 16;      // fewer without PSRAM, to save DRAM
#endif
static constexpr uint8_t  CAN_DATA_LEN     = CanEquation::MAX_FRAME_LEN;
static constexpr uint32_t MAX_STD_ID       = 0x7FF;
static constexpr uint32_t MAX_EXT_ID       = 0x1FFFFFFF;
static constexpr uint32_t DEFAULT_BITRATE  = 500000;
static constexpr size_t   RULE_NAME_LEN    = 32;      // max characters of a rule name, as for preset names (index.js)
static constexpr size_t   HEX_TEXT_LEN     = 2 * CAN_DATA_LEN + 1; // "0020...00" + terminator

// one CAN frame -> preset rule
struct CanRule {
  uint32_t id = 0;          // an ID too large for its format never matches
  uint8_t  dataMask[CAN_DATA_LEN] = {0};
  uint8_t  dataValue[CAN_DATA_LEN] = {0};
  uint8_t  preset = 0;      // 0 = rule unused
  bool     ext = false;     // extended 29-bit ID
  bool     useFormula = false;   // true: the formula decides (result > 0) instead of dataMask and dataValue
  String   formula;         // text in RaceChrono syntax
  CanEquation equation;     // the translated formula; empty if the formula is not valid
  char     name[RULE_NAME_LEN + 1] = ""; // what the rule is for, e.g. "Turn signal left on"

  // can this rule ever match? not if it is off, its ID is too large or its formula is not valid
  bool isUsable() const { return preset && id <= (ext ? MAX_EXT_ID : MAX_STD_ID) && !(useFormula && equation.error()); }
};

class CAN2WLED : public Usermod {
  private:
    bool enabled = false;
    bool initDone = false;
    int8_t rxPin = -1;
    int8_t txPin = -1;
    uint32_t bitrate = DEFAULT_BITRATE;
    bool allowExtIds = false;   // false: rules with an extended ID are deleted when settings are read
    CanRule rules[MAX_RULES];
    uint8_t ruleCount = 0;   // rules in use: rules[0..ruleCount-1]

    twai_node_handle_t node = nullptr;

    static const char _name[];

    static bool onRxDone(twai_node_handle_t handle, const twai_rx_done_event_data_t *event, void *context);
    esp_err_t setFilter();
    bool start();
    void stop();

    template<typename Get> void readRule(Get get);

  public:
    void setup() override;
    void loop() override;
    void addToJsonInfo(JsonObject &root) override;
    void addToConfig(JsonObject &root) override;
    bool readFromConfig(JsonObject &root) override;
    void appendConfigData(Print &settingsScript) override;
    uint16_t getId() override { return USERMOD_ID_CAN2WLED; }
};

const char CAN2WLED::_name[] PROGMEM = "CAN2WLED";

// RX interrupt callback; returns true when a higher-priority task was woken (FreeRTOS ISR convention)
bool CAN2WLED::onRxDone(twai_node_handle_t, const twai_rx_done_event_data_t *, void *) {
  return false;
}

// let the TWAI hardware drop frames that no rule needs; only possible while the node is stopped
esp_err_t CAN2WLED::setFilter() {
  uint32_t ids[MAX_RULES];
  size_t idCount = 0, extCount = 0;
  for (uint8_t i = 0; i < ruleCount; i++) {
    const CanRule &rule = rules[i];
    if (!rule.isUsable()) continue;
    ids[idCount++] = rule.id;
    if (rule.ext) extCount++;
  }
  if (extCount && extCount < idCount) {   // both ID formats: only the default "accept all" passes both
    DEBUG_PRINTLN("CAN2WLED: standard and extended IDs, no filter");
    return ESP_OK;
  }
  twai_mask_filter_config_t filter = findBestCanFilter(ids, idCount, extCount > 0);
  DEBUG_PRINTF_P(PSTR("CAN2WLED: %s filter, ID %08X, mask %08X\n"), filter.dual_filter ? "dual" : "single", (unsigned)filter.id, (unsigned)filter.mask);
  return twai_node_config_mask_filter(node, 0, &filter);
}

// allocate pins, create and enable the TWAI node; returns false (and leaves everything released) on failure
bool CAN2WLED::start() {
  if (node) return true;
  if (rxPin < 0 || txPin < 0 || rxPin == txPin) return false;
  PinManagerPinType pins[2] = { { rxPin, false }, { txPin, true } };
  if (!PinManager::allocateMultiplePins(pins, 2, PinOwner::UM_CAN2WLED)) {
    DEBUG_PRINTLN("CAN2WLED: pins not available");
    return false;
  }

  twai_onchip_node_config_t nodeConfig = {};
  nodeConfig.io_cfg.tx = (gpio_num_t)txPin;
  nodeConfig.io_cfg.rx = (gpio_num_t)rxPin;
  nodeConfig.io_cfg.quanta_clk_out = GPIO_NUM_NC;
  nodeConfig.io_cfg.bus_off_indicator = GPIO_NUM_NC;
  nodeConfig.bit_timing.bitrate = bitrate;
  nodeConfig.tx_queue_depth = 1;   // this usermod never transmits
  nodeConfig.flags.enable_listen_only = 1;   // never send or acknowledge

  esp_err_t err = twai_new_node_onchip(&nodeConfig, &node);
  if (err == ESP_OK) {
    twai_event_callbacks_t callbacks = {};
    callbacks.on_rx_done = onRxDone;
    err = twai_node_register_event_callbacks(node, &callbacks, this);
    if (err == ESP_OK) err = setFilter();
    if (err == ESP_OK) err = twai_node_enable(node);
    if (err != ESP_OK) { twai_node_delete(node); node = nullptr; }
  }
  if (err != ESP_OK) {
    DEBUG_PRINTF_P(PSTR("CAN2WLED: TWAI start failed (%d)\n"), (int)err);
    PinManager::deallocateMultiplePins(pins, 2, PinOwner::UM_CAN2WLED);
    return false;
  }
  DEBUG_PRINTF_P(PSTR("CAN2WLED: started, %u bit/s\n"), (unsigned)bitrate);
  return true;
}

// disable and delete the node (stops the ISR), release pins
void CAN2WLED::stop() {
  if (!node) return;
  twai_node_disable(node);
  twai_node_delete(node);
  node = nullptr;
  PinManagerPinType pins[2] = { { rxPin, false }, { txPin, true } };
  PinManager::deallocateMultiplePins(pins, 2, PinOwner::UM_CAN2WLED);
}

// start the bus at boot (readFromConfig() has already run)
void CAN2WLED::setup() {
  if (enabled) start();
  initDone = true;
}

void CAN2WLED::loop() {
}

// Info page: is the controller running?
void CAN2WLED::addToJsonInfo(JsonObject &root) {
  JsonObject user = root["u"];
  if (user.isNull()) user = root.createNestedObject("u");
  JsonArray infoArr = user.createNestedArray(_name);
  if (!enabled) { infoArr.add("disabled"); return; }
  if (!node)    { infoArr.add("not running (check pins)"); return; }
  infoArr.add("running");
}

// write settings to cfg.json (keys: see top of file)
void CAN2WLED::addToConfig(JsonObject &root) {
  JsonObject top = root.createNestedObject(_name);
  top["enabled"] = enabled;
  top["br"] = bitrate;
  JsonArray pins = top.createNestedArray("pin");
  pins.add(rxPin);
  pins.add(txPin);
  top["ext"] = allowExtIds;
  char text[HEX_TEXT_LEN];
  JsonArray ruleList = top.createNestedArray("rules");
  for (uint8_t i = 0; i < ruleCount; i++) {
    const CanRule &rule = rules[i];
    JsonObject ruleJson = ruleList.createNestedObject();
    ruleJson["n"] = String(rule.name);   // copied: a const char* would only be referenced
    ruleJson["ps"] = rule.preset;
    ruleJson["ex"] = rule.ext;
    snprintf_P(text, sizeof(text), PSTR("%lX"), (unsigned long)rule.id); ruleJson["id"] = text;
    ruleJson["rf"] = rule.useFormula;
    if (rule.useFormula) { ruleJson["eq"] = rule.formula; continue; }
    formatHexBytes(rule.dataMask, CAN_DATA_LEN, text);  ruleJson["dm"] = text;
    formatHexBytes(rule.dataValue, CAN_DATA_LEN, text); ruleJson["dv"] = text;
  }
}

// add one rule (ignored when all rules are in use, or when it has an extended ID and these are not allowed); get(key) returns the rule's JSON value for a key
template<typename Get> void CAN2WLED::readRule(Get get) {
  bool ext;
  getJsonValue(get("ex"), ext, false);
  if (ruleCount >= MAX_RULES || (ext && !allowExtIds)) return;
  CanRule &rule = rules[ruleCount++];
  strlcpy(rule.name, get("n") | "", sizeof(rule.name));
  getJsonValue(get("ps"), rule.preset, (uint8_t)0);
  rule.ext = ext;
  rule.id = strtoul(get("id") | "0", nullptr, 16);
  getJsonValue(get("rf"), rule.useFormula, false);
  if (rule.useFormula) {
    const char *formula = get("eq") | "";
    if (strnlen(formula, CanEquation::MAX_TEXT_LEN + 1) <= CanEquation::MAX_TEXT_LEN) rule.formula = formula;   // too long: stays empty, which is not valid either
    if (!rule.equation.compile(rule.formula.c_str())) {
      DEBUG_PRINTF_P(PSTR("CAN2WLED: rule %u: %s at character %u\n"), (unsigned)ruleCount, rule.equation.error(), (unsigned)rule.equation.errorPos() + 1);
    }
    return;
  }
  String hex = get("dm") | "";
  hex.replace(" ", "");
  parseHexBytes(hex.c_str(), rule.dataMask, CAN_DATA_LEN);   // missing bytes stay 0
  hex = get("dv") | "";
  hex.replace(" ", "");
  parseHexBytes(hex.c_str(), rule.dataValue, CAN_DATA_LEN);
}

// read settings from cfg.json; restarts the bus when running
bool CAN2WLED::readFromConfig(JsonObject &root) {
  JsonObject top = root[_name];
  if (top.isNull()) return false;
  stop();   // uses the old pins; the ISR will read the rules: stop it before they change
  bool configComplete = true;
  configComplete &= getJsonValue(top["enabled"], enabled, false);
  configComplete &= getJsonValue(top["br"], bitrate, DEFAULT_BITRATE);
  configComplete &= getJsonValue(top["ext"], allowExtIds, false);
  configComplete &= getJsonValue(top["pin"][0], rxPin, -1);
  configComplete &= getJsonValue(top["pin"][1], txPin, -1);
  // all rules are replaced: rules that are not sent (removed on the settings page) are gone
  ruleCount = 0;
  for (auto &rule : rules) rule = CanRule();
  JsonVariant ruleData = top["rules"];
  if (ruleData.is<JsonArray>()) {   // cfg.json, JSON API, settings page saved through /json/cfg
    for (JsonObject ruleJson : ruleData.as<JsonArray>()) readRule([&](const char *key) -> JsonVariant { return ruleJson[key]; });
  } else if (ruleData.is<JsonObject>()) {   // settings form: {"0:ps":3, "0:n":"...", "1:ps":1, ...}
    JsonObject ruleFields = ruleData.as<JsonObject>();
    unsigned count = 0;   // highest index + 1
    for (JsonPair field : ruleFields) count = max(count, (unsigned)atoi(field.key().c_str()) + 1);
    for (unsigned i = 0; i < min(count, (unsigned)MAX_RULES); i++)
      readRule([&](const char *key) -> JsonVariant {   // look up now: fieldKey is gone after the return
        char fieldKey[16];
        snprintf_P(fieldKey, sizeof(fieldKey), PSTR("%u:%s"), i, key);
        return ruleFields[fieldKey];
      });
  }
  if (initDone && enabled) start();   // at boot, setup() starts it
  return configComplete;
}

// Settings page: send settings.js (minified during the build), which completes the page's CAN2WLED section
void CAN2WLED::appendConfigData(Print &settingsScript) {
  settingsScript.printf_P(PSTR("const canMaxRules = %u, canNameLength = %u, canFormulaLength = %u, canFormulaErrors = {"),
                          (unsigned)MAX_RULES, (unsigned)RULE_NAME_LEN, (unsigned)CanEquation::MAX_TEXT_LEN);
  for (uint8_t i = 0; i < ruleCount; i++) {   // rule index: message; the messages are fixed texts without quotes
    const CanEquation &equation = rules[i].equation;
    if (equation.error()) settingsScript.printf_P(PSTR("%u:'%s (character %u)',"), (unsigned)i, equation.error(), (unsigned)equation.errorPos() + 1);
  }
  settingsScript.print("};\n");
  settingsScript.print(FPSTR(CAN2WLED_settings_js));
}

static CAN2WLED can2wled;
REGISTER_USERMOD(can2wled);
