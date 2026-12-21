# BLE Usermod - Secure Bluetooth Low Energy Control

Adds secure Bluetooth Low Energy (BLE) support to WLED using NimBLE, allowing control of LEDs from mobile devices via encrypted, bonded connections.

## Features

- **Secure by Default:** Only allows connections from bonded (paired) devices
- **Encrypted:** All communication encrypted; authentication required
- **Button-Activated Pairing:** Pairing mode enabled only via a double-click on the pairing button (button 0 unless set otherwise, 30-second timeout)
- **Same data as HTTP:** two characteristics carry WLED's JSON API (`/json/state`, `/json/info`, `/json/si`)
- **Real-Time Sync:** the state is pushed on every change, at the same moments as WebSocket (`/ws`) clients are updated
- **Data Chunking:** answers are split into notifications that fit the connection's MTU

## Usage

### Installation

1. This usermod is included in custom builds with the `BLE` identifier
2. Add `BLE` to `custom_usermods` in platformio.ini or platformio_override.ini, and `-D WLED_ENABLE_BLE` to `build_flags`
3. Build and flash to your ESP32-S3 (or ESP32 with sufficient space)

### Initial Pairing

1. **Enable pairing mode:** Double-click the pairing button (button 0 by default)
   - Device will advertise and accept new BLE connections for 30 seconds
   - Pairing mode turns off by itself after 30 seconds

2. **Pair from mobile app:**
   - Scan for WLED BLE device
   - Initiate pairing (requires PIN or just-works pairing)
   - Bond information saved in device NVS (survives power loss)

3. **Regular use:** Double-click the pairing button again if you need to pair additional devices

### Mobile Client Development

1. Scan for service `47c08578-33a2-490b-b15c-2917f9874268` and connect (pair during the window the first time).
2. Android: request MTU 517 (iOS negotiates by itself).
3. Subscribe to **SI** and **Request** (subscribing needs an encrypted link).
4. Write `GET /json/info` to Request. `info.mac` is the device's Wi-Fi MAC (not its BLE address).
5. Write `GET /json/si` to Request for the current state and info. New ones arrive on SI after every change.
6. Change the state with `POST /json/si` on Request, with the patch (`{"on":true}`, `{"bri":128}`) on the next line.

## Configuration

In the web UI under Settings → Usermods, section "Bluetooth":

- `enabled` — Enable/disable BLE (default: true). WLED restarts when it changes.
- `pair-button` — The WLED button whose double-click opens the pairing window (default: button 0). The list shows only the push (normal or inverted) and touch buttons set up in the LED settings. Set the button up on the LED & Hardware page first, as for macros. Without one, no phone could pair: Bluetooth stays off and its settings are greyed out, until a pairing button is set up (the board then restarts once). Settings sent as JSON (`/json/cfg`) may only switch Bluetooth on together with a valid `pair-button`; an invalid `pair-button` is ignored. Holding button 0 for 6 or 10 seconds (WLED's access point, factory reset) stays on button 0.
- `wifi-off` — Switch WiFi off while BLE is enabled (default: false), including the access point. Only takes effect once a phone is paired. Everything that needs a network stops working: the web UI over WiFi, sync, ESP-NOW remotes, MQTT, NTP and so on. Removing the board on the phone doesn't bring WiFi back, as the board still has the phone stored. To get back in, double-click the pairing button and pair again, or hold button 0 for 6 seconds: the WLED access point opens until the next restart. Don't hold it for more than 10 seconds: that resets all settings.

Possible later:

- `bleName` — Advertised device name (future)
- `txPower` — BLE transmit power in dBm (future)

## Characteristics

| Name | UUID | Properties |
|---|---|---|
| SI | `47c08578-33a2-490b-b15c-2917f9874B04` | Notify |
| Request | `47c08578-33a2-490b-b15c-2917f9874B05` | Write, Write without response (both encrypted) + Notify |

Neither is readable: answers can be larger than the 512 bytes a characteristic value can hold, so they always arrive as notifications.

### SI (state + info)
Works like WLED's `/ws`: pushes carry `{"state":…,"info":…}`, the same as `GET /json/si`.
- **Notify** the current state and info whenever WLED updates its `/ws` clients (any change from any source, at most once a second). There is no push on subscribe: ask for the state with `GET /json/si` on Request.
- Not writable: changes go to Request, as `POST /json/state` or `POST /json/si`.

### Request
- **Write** one request: `<METHOD> <path>[ <etag>]`, e.g. `GET /json/info` or `GET / 1796845043-00-0000`. A `POST` has its body on the next line. If it fits, it is written as plain text in one write; longer ones (up to 16 KB; uploads up to the board's free memory) are split, see Message framing.
- **Notify** the answer as one message.

| Path | Answer |
|---|---|
| `/json/info` | Same as HTTP `GET /json/info` |
| `/json/state` | Same as HTTP `GET /json/state` |
| `/json/si` | `{"state":…,"info":…}` (what `/ws` sends) |
| `/json/effects` | Same as HTTP `GET /json/effects` (effect names) |
| `/json/fxdata` | Same as HTTP `GET /json/fxdata` (effect parameters) |
| `/json/palx?page=<n>` | Same as HTTP `GET /json/palx?page=<n>` (palette colors, one page at a time) |
| `/json/palettes` | Same as HTTP `GET /json/palettes` (palette names) |
| `/json/cfg`, `/json/net`, `/json/pins` and the other `/json` paths | Same as over HTTP, except `/json/live` (501) |
| `/presets.json` | The presets file, with a `Content-Type` header line (404 if there is none) |
| `/live` | The current LED colors for Peek, binary, in the format of the WebSocket's `{"lv":true}`: `L`, version (1; 2 = matrix, then width and height), then R, G, B per LED. One picture per request |
| `/edit` | The file editor and its functions (`?func=list`, `edit`, `download`, `delete`), as over HTTP: 401 while the settings are locked, 403 for the file with the passwords. `download` adds a `Content-Disposition` header line with the file's name |
| `POST /upload?name=<file name>` | Stores the body as a file, as an upload over HTTP does (without its multipart format). 401 while the settings are locked, 413 if it doesn't fit in the board's free memory, 507 if its storage is full |
| `POST /update` | Firmware update, the body is the .bin file. `?skipValidation=1` accepts another release name. 401 while the settings or updates are locked, 500 with the reason if it fails. WiFi is off while it runs. The board restarts afterwards, also if the update has failed. See Message framing |
| `/skin.css` | The uploaded skin, or empty CSS as over HTTP |
| Any other file in the board's storage, e.g. `/cfg.json` | The file, as over HTTP (never the one with the passwords) |
| `/` | The web UI page (gzip), or the welcome page on a new device as over HTTP (`/?sliders` skips it), with header lines (see below). With the ETag of the copy the phone has: 304 and no content if it's still current. An uploaded `/index.htm` is sent instead, without ETag |
| `/common.js`, `/iro.js`, `/style.css`, `/cpal.htm` and the other compiled-in web UI files | As over HTTP, with header lines and ETag as for `/`. An uploaded version is sent instead, without ETag |
| `/settings`, `/settings/<page>` | The settings pages, as over HTTP: the PIN page with status 401 and no ETag while the settings are locked. They load their values from `/json/cfg` and save them there |
| `POST /json/state`, `POST /json/si` | A state patch, as over HTTP: with `"v":true` the answer is the new state (and info), otherwise `{"success":true}`. |
| `POST /json/cfg` | Same as HTTP `POST /json/cfg`: applies and saves settings, or enters the settings PIN (`{"pin":"1234","sv":false}`). `{"success":true}`, 401 (settings PIN required, wrong, or sent less than 3 seconds after the last attempt) or 403 (OTA password required) |

Errors: 404 (unknown path), 501 (unknown `/json` path), 405 (method other than `GET`, except for the `POST` paths above), 400 (malformed request or JSON), 413 (longer than 16 KB, or an upload that doesn't fit in memory), 503 (busy or too little memory). One request at a time: a new request cancels an answer still being sent. Subscribe to Request before writing to it.

### Message framing
Every answer or push is one message, sent as one or more notifications (chunks). A notification is at most 244 bytes, or MTU − 3 if the MTU is smaller (longer ones are truncated, and some phones and computers lose large ones), so the board splits it:

```
first chunk:  [flags][status u16 LE][body length u32 LE][body ...]
other chunks: [flags][body ...]
flags: 0x80 = first chunk, 0x40 = last chunk (0xC0 = the whole message in one chunk),
       0x20 = (first chunk) the body starts with header lines
```

With flag 0x20 the body starts with text header lines, like HTTP headers, ended by an empty line; the content follows (the body length includes the lines). Page answers use them:
```
ETag: 1796845043-00-0000
Content-Type: text/html
Content-Encoding: gzip

<gzip-compressed page>
```
A 304 answer has only the `ETag` line. The ETag is the same one HTTP sends for the page.

**Speed:** write without response, so that several writes fit in one connection event. A write from a phone that isn't paired is then ignored without an error, so write once with response after connecting. When the phone switches to an interval of 15 ms or less, the board asks for 7.5 ms.

**Long requests (phone → board)** use the same chunks, one per write (at most 512 bytes, or MTU − 3 without response; 495 fills two radio packets exactly and is the fastest), with the two status bytes set to 0. The board handles the request once all of it has arrived, and drops an unfinished one when the phone disconnects or starts another:
```
first write:  [0x80][0 0][request length u32 LE][request ...]
other writes: [0x00][request ...]
last write:   [0x40][request ...]
```

**Firmware updates** are too long to collect in memory, so the board writes them to flash as they arrive. The phone sends the first write and then waits for messages with status 100. Their body says up to which byte of the request it may send by now, e.g. `20480`; the board sends the next one after writing 4 KB. Any other status is the final answer, also before the end. The update is dropped, and the board restarts with its current firmware, when the phone disconnects, sends another request, or sends nothing for 10 seconds.

Status codes are HTTP-style (100, 200, 304, 400, 401, 403, 404, 405, 413, 500, 501, 503). Error messages have an empty body, except for uploads and updates. To reassemble, start a new buffer on a first chunk (dropping any unfinished one), append each chunk's body bytes, and parse the JSON after the last chunk. Constants: `ble_characteristics.h`.

## Broadcast

The board also sends its state to every phone nearby, without a connection or pairing, as service data of the service UUID in the scan response:

| Byte | Content |
|---|---|
| 0 | Flags: `0x01` the light is on, `0x02` a phone is connected, so no other one can connect now, `0x04` the board is connected to a network |
| 1 | Brightness (when off: the one it had before) |
| 2-4 | First color of the main segment: red, green, blue |
| 5-10 | MAC address, the same as `mac` in `/json/info` |

More bytes may follow in later versions. The board advertises the short name `WLED`; its full name, `WLED_` and the last 6 digits of the MAC address, can be read once connected. While a phone is connected, the board is still visible, but refuses connections.

## Build Flags

Required in every build with this usermod:

```
-D WLED_ENABLE_BLE                             # WLED's own files need it too, not only the usermod
```

`platformio_override.ini.sample` has two example envs, `esp32dev_ble` and `esp32s3dev_16MB_opi_ble`. Each extends the official env, adds `BLE` to `custom_usermods`, and sets a release name ending in `_BLE`, so the WLED app doesn't offer official (non-BLE) updates for the board.

Optional:

```
-D BLE_MAX_BONDS=3                             # paired phones the board remembers (1 to 8, default: 2)
```

Pairing one more phone than that makes the board forget the phone paired longest ago. The build sizes NimBLE's subscription store to match (3 records per phone), since NimBLE would otherwise drop a pairing when that store runs out.

All other WLED features stay enabled, WebSockets included. NimBLE-Arduino `^2.6.0` is installed automatically from this usermod's `library.json`; don't add it to the env's `lib_deps`.

### Pairing type

A phone must always pair during the 30 s window (double-click the pairing button) before it can read, write or subscribe, and every link is encrypted. There is no open-access build: in Bluetooth LE, pairing and encryption are the same mechanism, so a phone can only prove it is the paired one by encrypting.

By default only **LE Secure Connections** pairing is accepted; no build flag is needed. To also accept older **legacy** pairing (for old phones or adapters), add one flag:

```
-D BLE_ALLOW_LEGACY_PAIRING
```

Secure Connections is still used whenever the phone supports it.

How it works: legacy pairing is compiled out of NimBLE with `MYNEWT_VAL_BLE_SM_LEGACY=0`. NimBLE compiles its own sources without this usermod's headers, so `setup_ble.py` (this usermod's `library.json` `extraScript`) applies the define to the build environment NimBLE is set up from. The build log shows which mode was chosen (`BLE usermod: Secure Connections pairing only` or `... legacy pairing allowed`). Two checks catch mistakes:
- The build stops with an error if legacy pairing ends up compiled in without `BLE_ALLOW_LEGACY_PAIRING`, i.e. if the script didn't run.
- A warning is shown if `BLE_ALLOW_LEGACY_PAIRING` is set but `-D MYNEWT_VAL_BLE_SM_LEGACY=0` is also in `build_flags` (remove it).

## Security Model

### Threat Model
- **Authorized users:** BLE pairing is out-of-band; assumes secure pairing process
- **Bonded device:** Device must have been paired before; no anonymous connections
- **Encryption:** All traffic of a connection encrypted (AES-128 by default in NimBLE)
- **Broadcast:** On/off, brightness, one color, whether the board is connected to a network and the MAC address are sent unencrypted and can be read by anyone nearby (see [Broadcast](#broadcast))
- **Authentication:** BLE pairing provides mutual authentication

### Limitations
- **Range:** BLE limited to ~50-100m (depending on antenna and environment)
- **Pairing Window:** 30 seconds to prevent brute-force pairing
- **Device Limit:** 2 paired phones by default (`BLE_MAX_BONDS`; the oldest is replaced) and one connection at a time

## Troubleshooting

### Device won't advertise
- Check if `enabled` is true in config
- Verify NimBLE library is properly included
- Check serial debug output for errors

### Can't connect even after pairing
- Ensure the pairing button double-click was detected (watch for serial output)
- Verify pairing mode is active (LED should indicate, app should show pairing UI)
- Check mobile app supports BLE pairing

### No SI pushes or Request answers
- Verify the phone is subscribed to the characteristic (answers aren't sent otherwise)
- SI pushes follow WLED's `/ws` updates: at most once a second, only after a change
- Messages that can't be sent for 5 s are dropped (`BLE: dropping a message that can't be delivered` in a debug build)

### Code doesn't fit
- Further disable features in `platformio_override.ini`
- Consider using base ESP32 build with fewer features
- Check for memory leaks in BLE characteristic updates

## Development Notes

**File Structure:**
```
usermods/BLE/
├── library.json              # Metadata, NimBLE dependency, build script
├── setup_ble.py              # Build script: Secure Connections only (see "Pairing type")
├── usermod_ble.h             # Class declaration + UUIDs
├── usermod_ble.cpp           # Implementation
├── ble_callbacks.h           # NimBLE server and characteristic callbacks
├── ble_characteristics.h     # Message framing constants
└── readme.md                 # This file
```

**Implementation Status:**
- ✅ Secure pairing (30 s window, bonded + encrypted only, Secure Connections)
- ✅ Pairing button double-click detection (`handleButton()` hook, `pair-button` setting)
- ✅ SI + Request characteristics (`/json/state`, `/json/info`, `/json/si`), not yet tested on hardware
- ⏳ Web UI files and a file manifest over Request
- Not planned: OTA updates over BLE (use Wi-Fi)

## References

- [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino)
- [WLED Documentation](https://kno.wled.ge)
