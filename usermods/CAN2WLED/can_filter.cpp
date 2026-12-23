#include "can_filter.h"

static constexpr unsigned STD_ID_BITS  = 11;
static constexpr unsigned EXT_ID_BITS  = 29;
static constexpr unsigned EXT_LOW_BITS = 13;   // lower bits of an extended ID that two filters cannot compare
static constexpr int MAX_SPLIT_BITS = 11;      // ID bits used to split the watched IDs between two filters; all 16 of an
                                               // extended ID took up to 340 ms on an ESP32, and were no better on real IDs

// number of values with idBits bits that pass at least one of two filters (mask bit 1 = must match)
static uint32_t passingIds(unsigned idBits, uint32_t id1, uint32_t mask1, uint32_t id2, uint32_t mask2) {
  const uint32_t all = 1UL << idBits;
  // each compared bit halves the number of IDs that pass a filter
  uint32_t count = (all >> __builtin_popcount(mask1)) + (all >> __builtin_popcount(mask2));
  if (!((id1 ^ id2) & mask1 & mask2)) count -= all >> __builtin_popcount(mask1 | mask2);   // IDs that pass both
  return count;
}

// Two filters: tries every useful filter 1 that passes the first watched ID; filter 2 is then the tightest one for the
// IDs that are left. One of the two filters has to pass the first ID, so for standard IDs no other pair is better than
// the best one found. Extended IDs that differ in more than MAX_SPLIT_BITS bits: only the upper ones of these bits decide
// which IDs share a filter, so there may be a slightly better pair. At most 2^11 rounds of idCount steps, no heap.
twai_mask_filter_config_t findBestCanFilter(const uint32_t *ids, size_t idCount, bool extended) {
  twai_mask_filter_config_t best = {};   // mask 0: accept all
  if (!idCount) return best;

  // one filter: compare the ID bits that are the same in all watched IDs
  uint32_t varying = 0;                  // ID bits that are not the same in all watched IDs
  for (size_t i = 1; i < idCount; i++) varying |= ids[i] ^ ids[0];
  best.mask = (extended ? TWAI_EXT_ID_MASK : TWAI_STD_ID_MASK) & ~varying;
  best.id = ids[0] & best.mask;
  best.is_ext = extended;

  // From here on, IDs without the bits that two filters cannot compare. When these low bits are the same in all watched
  // IDs, they probably are in the other IDs on the bus too: then one filter gets no credit for comparing them.
  const unsigned lowBits = extended ? EXT_LOW_BITS : 0;
  const unsigned idBits = (extended ? EXT_ID_BITS : STD_ID_BITS) - lowBits;
  const uint32_t allBits = (1UL << idBits) - 1;
  const uint32_t firstId = ids[0] >> lowBits;
  const uint32_t varyingLow = varying & ((1UL << lowBits) - 1);
  varying >>= lowBits;
  uint32_t bestCount = 1UL << (__builtin_popcount(varying) + (varyingLow ? __builtin_popcount(varyingLow) : lowBits));

  // two filters
  uint32_t splitBits = varying;
  while (__builtin_popcount(splitBits) > MAX_SPLIT_BITS) splitBits &= splitBits - 1;   // leave out the lowest bits
  uint32_t ignored = splitBits;          // split bits that filter 1 does not compare
  while (ignored) {
    ignored = (ignored - 1) & splitBits; // next combination of split bits, down to 0
    uint32_t needed = 0;                 // bits in which the IDs for filter 1 differ from the first ID
    uint32_t restAnd = allBits, restOr = 0;   // AND / OR of the IDs left for filter 2
    size_t i = 1;
    for (; i < idCount; i++) {
      const uint32_t id = ids[i] >> lowBits, diff = id ^ firstId;
      if (diff & splitBits & ~ignored) {
        restAnd &= id; restOr |= id;
        if ((restAnd ^ restOr) == varying) break;   // filter 2 would be as wide as one filter for all IDs
      } else needed |= diff;
    }
    if (i < idCount || (needed & splitBits) != ignored) continue;   // needed: fewer ignored bits give the same two groups
    const uint32_t mask1 = allBits & ~needed;
    const uint32_t mask2 = allBits & ~(restAnd ^ restOr);   // compare the bits that are the same in all IDs left
    const uint32_t count = passingIds(idBits, firstId, mask1, restAnd, mask2) << lowBits;
    if (count < bestCount) {
      bestCount = count;
      best = twai_make_dual_filter((firstId & mask1) << lowBits, mask1 << lowBits, (restAnd & mask2) << lowBits, mask2 << lowBits, extended);
    }
  }
  return best;
}
