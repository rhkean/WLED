/*
 * The data of the CAN2WLED rules, and the test whether a frame matches a rule.
 *
 * WatchedId passes the latest frame of an ID from the RX interrupt to loop() without a lock.
 */
#pragma once
#include <Arduino.h>
#include <atomic>
#include "can_equation.h"

static constexpr uint8_t  CAN_DATA_LEN     = CanEquation::MAX_FRAME_LEN;
static constexpr uint32_t MAX_STD_ID       = 0x7FF;
static constexpr uint32_t MAX_EXT_ID       = 0x1FFFFFFF;
static constexpr uint32_t EXT_ID_FLAG      = 1UL << 31; // set in WatchedId::id for an extended ID
static constexpr uint8_t  NOT_WATCHED      = 255;     // CanRule::watched of a rule that can never match
static constexpr size_t   RULE_NAME_LEN    = 32;      // max characters of a rule name, as for preset names (index.js)

// latest frame of one ID; written by the RX interrupt, read by loop()
struct WatchedId {
  uint32_t id = 0;                     // with EXT_ID_FLAG; only changed while the controller is stopped
  std::atomic<uint32_t> version{0};    // odd: the interrupt is writing; changes with every frame
  std::atomic<uint32_t> data[2] = {};  // the data bytes; 32 bits are read and written in one step
  std::atomic<uint32_t> len{0};        // number of data bytes
  uint32_t seenVersion = 0;            // the version loop() has evaluated

  void store(const uint32_t (&newData)[2], uint32_t newLen);
  bool hasNew() const { return version.load(std::memory_order_relaxed) != seenVersion; }
  bool readNew(uint32_t (&newData)[2], uint8_t &newLen);
};

// one rule: CAN frame -> JSON of a preset slot
struct CanRule {
  uint32_t id = 0;          // an ID too large for its format never matches
  uint8_t  dataMask[CAN_DATA_LEN] = {0};
  uint8_t  dataValue[CAN_DATA_LEN] = {0};
  uint8_t  preset = 0;      // preset slot with the JSON; 0 = rule unused
  bool     ext = false;     // extended 29-bit ID
  bool     useFormula = false;   // true: the formula decides (result > 0) instead of dataMask and dataValue
  String   formula;         // text in RaceChrono syntax
  CanEquation equation;     // the translated formula; empty if the formula is not valid
  char     name[RULE_NAME_LEN + 1] = ""; // what the rule is for, e.g. "Turn signal left on"
  uint8_t  watched = NOT_WATCHED;   // index in watchedIds
  bool     lastResult = false;      // did the latest frame match? the JSON is applied when this changes to true
  char    *action = nullptr;        // the JSON text; nullptr: slot empty or JSON too long

  // can this rule ever match? not if it is off, its ID is too large or its formula is not valid
  bool isUsable() const { return preset && id <= (ext ? MAX_EXT_ID : MAX_STD_ID) && !(useFormula && equation.error()); }
  bool matches(const uint8_t *data, uint8_t len) const;
};
