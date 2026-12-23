#pragma once
/*
 * CAN2WLED: acceptance filter of the TWAI controller for a list of watched CAN IDs, all standard (11-bit) or all
 * extended (29-bit).
 *
 * The controller can compare each frame with one filter (an ID and a mask) or with two, and only reports frames that
 * match at least one of them, so other frames cause no interrupt. One filter compares the whole ID; two filters compare
 * whole standard IDs, but only the upper 16 bits of extended IDs. Hardware: ESP32 TRM v5.9, section 25.5.6.
 */
#include <stddef.h>
#include <stdint.h>
#include "esp_twai_onchip.h"

// Best setting (one filter, two filters or "accept all") for twai_node_config_mask_filter(): all watched IDs pass, and
// as few other IDs as possible. Returns "accept all" when there are no IDs, or when they are too different for any filter.
// With any other setting the driver drops all frames of the other ID format.
twai_mask_filter_config_t findBestCanFilter(const uint32_t *ids, size_t idCount, bool extended);
