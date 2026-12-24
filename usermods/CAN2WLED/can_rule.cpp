#include "can_rule.h"

// store a frame (interrupt, the only writer): the version is odd while the data is incomplete
void WatchedId::store(const uint32_t (&newData)[2], uint32_t newLen) {
  const uint32_t oldVersion = version.load(std::memory_order_relaxed);
  version.store(oldVersion + 1, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);   // the other core must see the odd version before the new data
  data[0].store(newData[0], std::memory_order_relaxed);
  data[1].store(newData[1], std::memory_order_relaxed);
  len.store(newLen, std::memory_order_relaxed);
  version.store(oldVersion + 2, std::memory_order_release);
}

// copy a frame that has not been evaluated yet; false if there is none, or the interrupt was writing (then try again later)
bool WatchedId::readNew(uint32_t (&newData)[2], uint8_t &newLen) {
  const uint32_t before = version.load(std::memory_order_acquire);
  if (before == seenVersion || (before & 1)) return false;
  newData[0] = data[0].load(std::memory_order_relaxed);
  newData[1] = data[1].load(std::memory_order_relaxed);
  newLen = len.load(std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_acquire);   // the data must be read before the version is checked again
  if (version.load(std::memory_order_relaxed) != before) return false;
  seenVersion = before;
  return true;
}

// does a frame with the rule's ID match? a byte the frame does not carry only matches where its mask is 0
bool CanRule::matches(const uint8_t *data, uint8_t len) const {
  if (useFormula) return equation.isPositive(data, len);
  for (uint8_t i = 0; i < CAN_DATA_LEN; i++) {
    if (dataMask[i] && (i >= len || ((data[i] ^ dataValue[i]) & dataMask[i]))) return false;
  }
  return true;
}
