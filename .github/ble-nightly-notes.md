Nightly Bluetooth (BLE) builds of WLED with the BLE usermod, from feature/ble-secure-usermod, synced with WLED main. Tested on a QuinLED ESP32 v2r2 and a custom-built ESP32-S3 WROOM-1 as of 2026-12-20. Other builds are untested as of this time, but provided for download and testing convenience.

I have also modified the WLED-App to support this usermod, and it will be available soon.

I am attempting to keep these builds in sync with WLED's v17.0.0-devV5 development build changes.

## What the BLE usermod adds

**Control from a phone over Bluetooth, with or without Wi-Fi**
- The WLED app can control the board over Bluetooth Low Energy in addition to or in place of Wi-Fi.
- Everything works as over Wi-Fi: the web UI page, effects, palettes, presets, Peek (live LED colors), and all settings pages.
- The same JSON API as over HTTP (`/json/state`, `/json/info`, `/json/si`, `/json/cfg` and the other `/json` paths), on two characteristics: SI (pushes like `/ws`) and Request (one request, one answer).
- The state is pushed on every change, at the same moments as WebSocket clients get it.

**Security**
- Only paired phones can connect; every connection is encrypted.
- Pairing only during a 30-second window opened by double-clicking the pairing button.
- LE Secure Connections pairing only (legacy pairing can be allowed with `BLE_ALLOW_LEGACY_PAIRING`).
- Advertises as Bluetooth LE only.
- The settings PIN and the OTA/settings locks apply over Bluetooth as over HTTP.

**Pairing**
- Pairing button setting: any push (normal or inverted) or touch button from the LED settings (default: button 0).
- Without a usable pairing button, Bluetooth stays off (no phone could pair); `/json/cfg` refuses to switch Bluetooth on without a valid button.
- Remembers 2 paired phones by default (the oldest is removed when a 3rd is added); this limit can be changed by setting the `BLE_MAX_BONDS` (1 to 8) build flag.

**Files and firmware**
- File editor, downloads and uploads over Bluetooth (incl. uploaded pages and skins).
- Firmware update over Bluetooth, streamed to flash; Wi-Fi is turned off while it runs to help prevent interruptions.

**Broadcast**
- Without a connection, every phone nearby sees: on/off, brightness, the first color, whether a phone is connected, whether the board is on a network, and its MAC address (for the app's device list and widgets).
- Effect, preset and palette are broadcast.

**Settings**
- Switch Bluetooth on or off (the board restarts; "Reboot after save?" is ticked for you).
- "WiFi off while Bluetooth is enabled": Wi-Fi and the access point stay off once a phone is paired.
- The Info page shows Bluetooth's status (pairing mode, paired devices only, off).

**Speed**
- Large MTU, write without response and short connection intervals for faster pages and uploads.

**Works together with**
- ESP-NOW remotes (except with "WiFi off").
- WebSockets and all other WLED features.
- Classic ESP32: the LED driver's interrupt runs on the Bluetooth core, so Bluetooth doesn't disturb the LEDs.

## Also in these builds (not yet in WLED main)
- All settings pages load and save their values over `/json/cfg` (WLED PR wled/WLED#6042 and follow-ups), so they work over Bluetooth too; the firmware is about 19 KB smaller on esp32dev.
- One route table for HTTP and Bluetooth requests.

## Boards
ESP32 (dev, Ethernet, WROVER), ESP32-S3 (WROOM-2, 16 MB opi, 8 MB opi/qspi/no PSRAM, 4 MB qspi) and the 16 MB opi underglow build, each also as a `_DEBUG` build with serial debug output. Two builds with all usermods plus BLE: QuinLED-ESP32 MiniV4 (8 MB flash, PSRAM) and ESP32-S3 8 MB opi (without BME68X_v2, whose Bosch library has no S3 version); their `_DEBUG` builds leave out MAX17048_v2, which doesn't compile with debug output. Release names differ from WLED's official ones (`_BLE`, `_BLE_DEBUG`, `_UNDERGLOW`, `_USERMODS_BLE`), so the app doesn't offer official (non-BLE) updates for these boards.
