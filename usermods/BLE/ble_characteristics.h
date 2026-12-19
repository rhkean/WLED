#pragma once
#ifndef BLE_CHARACTERISTICS_H
#define BLE_CHARACTERISTICS_H

#include <stddef.h>
#include <stdint.h>

// AI: below section - message framing shared by the SI and Request characteristics (see readme "Protocol")
//
// Every answer or push from the board is one message, sent as one or more notifications ("chunks"):
//   chunk       = flags (1 byte) + data
//   first chunk = flags + status (uint16, little-endian) + body length (uint32, little-endian) + start of body
// A notification can't be longer than the connection's MTU - 3 (NimBLE silently truncates longer ones),
// so the body is split across as many chunks as needed. The phone collects data until a chunk has
// FLAG_LAST, then parses the body (UTF-8 JSON for the /json routes). A chunk with FLAG_FIRST always
// starts a new message: the phone drops any unfinished one.
// FLAG_META (first chunk only): the body starts with text header lines "Name: value\n", ended by an empty
// line "\n", like HTTP headers (ETag, Content-Type, Content-Encoding); the content follows. The body length
// includes them. File answers (web UI pages) carry them; JSON answers don't.
//
// A request longer than one write is sent the same way, in several writes: the first one has the flags,
// two unused bytes (0) in place of the status, and the full length. Shorter requests are written as plain text;
// their first byte is a letter, never a flags byte (0x80, 0x00 or 0x40).
//
// A firmware update ("POST /update") is too long to collect in memory, so it's written to flash as it arrives. The phone
// sends the first write, then waits: the board answers with STATUS_CONTINUE messages, whose body says up to which byte
// of the request the phone may send by now (decimal text). Any other status is the final answer, also before the end.
namespace ble_proto {
  constexpr uint8_t FLAG_FIRST = 0x80;  // first chunk of a message (carries the header)
  constexpr uint8_t FLAG_LAST  = 0x40;  // last chunk of a message (both flags set: single-chunk message)
  constexpr uint8_t FLAG_META  = 0x20;  // first chunk only: the body starts with header lines (see above)

  constexpr size_t FLAGS_LEN  = 1;
  constexpr size_t HEADER_LEN = 6;      // status (2) + body length (4)

  constexpr uint16_t ATT_NOTIFY_OVERHEAD = 3;    // opcode + attribute handle in every notification
  constexpr uint16_t MTU_DEFAULT         = 23;   // Bluetooth minimum, used until the phone negotiates more
  constexpr uint16_t MTU_MAX             = 527;  // NimBLE's BLE_ATT_MTU_MAX
  constexpr uint16_t MTU_PREFERRED       = 517;  // what the board offers (Android's maximum request)

  // HTTP-style status codes in the message header
  constexpr uint16_t STATUS_CONTINUE           = 100;  // firmware update: send more (see above)
  constexpr uint16_t STATUS_OK                 = 200;
  constexpr uint16_t STATUS_NOT_MODIFIED       = 304;  // file request with the current ETag: header lines only, no content
  constexpr uint16_t STATUS_BAD_REQUEST        = 400;  // unparseable request line or JSON
  constexpr uint16_t STATUS_UNAUTHORIZED       = 401;  // settings PIN missing, wrong, or sent too soon after the last attempt
  constexpr uint16_t STATUS_FORBIDDEN          = 403;  // upload of the file that holds the passwords
  constexpr uint16_t STATUS_NOT_FOUND          = 404;  // unknown path
  constexpr uint16_t STATUS_METHOD_NOT_ALLOWED = 405;  // method the path doesn't take
  constexpr uint16_t STATUS_PAYLOAD_TOO_LARGE  = 413;  // request longer than MAX_REQUEST_LEN, or upload that doesn't fit in memory
  constexpr uint16_t STATUS_INTERNAL_ERROR     = 500;  // firmware update failed
  constexpr uint16_t STATUS_NOT_IMPLEMENTED    = 501;  // unknown /json path
  constexpr uint16_t STATUS_INSUFFICIENT_STORAGE = 507;  // upload that doesn't fit in the board's storage
  constexpr uint16_t STATUS_BUSY               = 503;  // JSON buffer busy or too little memory; retry

  // Broadcast: what any phone nearby can read without connecting or pairing. Sent in the scan response, after the full
  // name, as manufacturer data: the company ID (little-endian), then flags, brightness, the main segment's first color
  // (R, G, B), its effect, the preset (the running playlist, else the preset; 0 = none), its palette, then the MAC
  // address that /json/info reports. Phones keep one manufacturer data per company ID, so there is no second one.
  constexpr uint8_t  BROADCAST_ON    = 0x01;  // the light is on; when off, the brightness is the one it had before
  constexpr uint8_t  BROADCAST_BUSY  = 0x02;  // a phone is connected: no other one can connect now
  constexpr uint8_t  BROADCAST_WIFI  = 0x04;  // the board is connected to a network: a phone on the same one can reach it there
  constexpr uint16_t BROADCAST_COMPANY_ID = 0x02E5;  // Espressif, in the Bluetooth SIG's company identifiers
  constexpr size_t   BROADCAST_LEN   = 14;
  constexpr char     NAME_PREFIX[]   = "WLED";  // the full name is "WLED_<last 6 digits of the MAC>"
}
// AI: end

#endif // BLE_CHARACTERISTICS_H
