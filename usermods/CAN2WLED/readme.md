# CAN2WLED

Controls WLED with CAN messages: when a message matches a rule, the usermod applies the JSON stored in a preset slot.
For example, a car's brake message can switch on a red segment.

> **Work in progress:** the code that runs the rules has not been built or tested on a board yet.

The usermod uses the ESP32's built-in CAN controller (TWAI) in listen-only mode: it never sends a frame or an
acknowledge, so it cannot disturb the bus it listens to.

## Hardware

- An ESP32 with a TWAI controller: ESP32, ESP32-S2, ESP32-S3 or ESP32-C3. ESP8266 is not supported (the usermod is
  skipped in ESP8266 builds).
- A 3.3 V CAN transceiver (e.g. SN65HVD230) between the ESP32 and the bus: transceiver RXD to the ESP32 RX pin,
  TXD to the TX pin, CANH/CANL to the bus.
- Classic CAN only (up to 8 data bytes); CAN FD frames are not handled.

## Installation

Add `CAN2WLED` to `custom_usermods` of your build environment in `platformio_override.ini`, for example:

```ini
[env:esp32dev_CAN2WLED]
extends = env:esp32dev
custom_usermods = ${env:esp32dev.custom_usermods} CAN2WLED
```

More examples: [platformio_override.ini.sample](platformio_override.ini.sample).

### Build options

Optional: without them the defaults apply. To override, add the flag to `build_flags`.

| Option | Default | Meaning |
|---|---|---|
| `-D CAN2WLED_MAX_JSON_LEN=n` | 512 | maximum length of a rule's JSON, in characters |

## Settings

Usermods settings page, section "CAN2WLED" (keys as stored in `cfg.json`):

| Key | Setting |
|---|---|
| `enabled` | usermod on/off; off releases both pins and locks the other settings on the page |
| `br` | bitrate: 125, 250, 500 kbit/s or 1 Mbit/s (default 500 kbit/s) |
| `pin` | RX and TX GPIO |
| `ext` | allow extended (29-bit) IDs in the rules (default off) |
| `rules` | list of rules (see below), at most 32 (16 in builds without PSRAM support) |

On the settings page, "+" adds a rule at the end, "-" removes the last rule, and the ✕ after a rule's title removes
that rule (the rules after it move up). A new installation starts with no rules.

Most cars mainly use standard (11-bit) IDs. When "Allow extended IDs" is on, each rule can be set to an extended (29-bit)
ID. Switching it off deletes all rules with an extended ID; the settings page asks first.

Each rule:

| Key | Setting |
|---|---|
| `n` | name, up to 32 characters (e.g. the CAN message it is for) |
| `ps` | preset slot (1-250) with the JSON to apply; 0 = rule off |
| `ex` | extended 29-bit ID (unchecked = standard 11-bit ID); only if extended IDs are allowed |
| `id` | message ID, hex: up to `7FF` (standard) or `1FFFFFFF` (extended) |
| `rf` | "RaceChrono Formula": use a formula instead of data mask and data value |
| `eq` | the formula, up to 128 characters (only with `rf`) |
| `dm` | data mask, up to 8 hex bytes: 1 bits are compared, 0 bits are ignored |
| `dv` | data value, up to 8 hex bytes: the value the masked bits must have |

`dm` and `dv` take 2 hex digits per byte, spaces are allowed but not required (`00 20 00 00` = `00200000`); missing
bytes are 0. They are stored without spaces.

With "RaceChrono Formula", a rule matches when the ID and its format are the same and the result of the formula is greater
than 0. The syntax is that of [RaceChrono](https://racechrono.com/support/equations), without `device()` and `channel()`:
`A` to `H` are the data bytes, for example `G & 4` or `(G & 4) == 0`. If a frame is too short for a byte the formula reads,
the rule does not match. A rule with an invalid formula is off, and the settings page shows the error.

Without a formula, a rule matches a frame when the ID and its format are the same and for every data byte
`(frame byte AND dm) == (dv AND dm)`. A data byte that the frame does not carry only matches where its mask is 0.

Rules are edge-triggered: cars repeat most messages every 10 to 100 ms, so a rule applies its JSON only when a frame
with its ID changes it from "not matching" to "matching". Frames with other IDs do not change a rule's state. After a
start and after saving the settings, all rules begin as "not matching".

### The JSON of a rule

The usermod only uses the preset slot as storage: it applies the JSON like a JSON API call and does not load the preset,
so a running playlist normally goes on. Changes made by rules are not sent to other WLED devices.

A rule changes segments that already exist. Create them once in a layout preset, then switch them on and off with
short signal presets. (This guide is based on WLED's code and has not been tried on a board with this usermod yet.)

**1. Layout preset.** Set up all segments, including those for the signals (e.g. brake left and right), with their LEDs,
effect and color. Switch the signal segments off and unselect them, so that changes in the interface don't affect them.
Save this as a preset with "Save segment bounds" checked, and enter its number in the LED settings under "Apply preset ...
at boot". Where segments share LEDs, the one with the higher ID is drawn on top.

**2. Segment IDs.** IDs count from 0. The interface shows a segment's name instead of its number once it has one; the `id` of
each segment is in `http://<your WLED's address>/json/state`.

**3. Signal presets.** Create a preset, uncheck "Use current state" and enter the JSON under "API command". It should contain
only what changes. "On" and "off" are two presets, for example with the brake segments 8 and 9:

```json
{"tt":0,"seg":[{"id":8,"on":true},{"id":9,"on":true}]}
```

```json
{"tt":0,"seg":[{"id":8,"on":false},{"id":9,"on":false}]}
```

`"tt":0` switches without a fade. Other segment values can be changed too, e.g. `fx` (effect), `col` (colors) or `bri`
(brightness), see the [JSON API](https://kno.wled.ge/interfaces/json-api/).

**4. Test and use.** Run the presets by hand first. Then enter their numbers in the rules.

Please note:

- Always give the `id`. Without it, the position in the list counts.
- Don't use `start`, `stop` or `len` in signal presets. `"stop":0` deletes the segment.
- A rule cannot switch on a segment that does not exist, so the layout preset has to run first.
- Don't save signal presets with "Use current state": they would contain all segments and are usually too long.
- The JSON is limited to 512 characters (see Build options). A rule does nothing if its slot is empty or the JSON is too long;
  so far only a debug build reports this.
- After a preset is changed, the usermod reads the JSON again by itself.

### Example: brake light on and off

Assume (example values, look up the real ones for your car) the brake light is bit 5 of the second data byte in
standard message `3C0`:

| `n` | `ps` | `id` | `dm` | `dv` |
|---|---|---|---|---|
| Brake on | 3 | `3C0` | `00 20` | `00 20` |
| Brake off | 4 | `3C0` | `00 20` | `00 00` |

The JSON in slot 3 is applied when the bit turns on, the one in slot 4 when it turns off. In `cfg.json`:

```json
"CAN2WLED": {
  "enabled": true, "br": 500000, "pin": [4, 5], "ext": false,
  "rules": [
    { "n": "Brake on",  "ps": 3, "ex": false, "id": "3C0", "rf": false, "dm": "0020000000000000", "dv": "0020000000000000" },
    { "n": "Brake off", "ps": 4, "ex": false, "id": "3C0", "rf": false, "dm": "0020000000000000", "dv": "0000000000000000" }
  ]
}
```

## Info page

Shows whether the CAN controller is running, not running (check the pins), or the usermod is disabled.

## Notes

- The CAN controller's hardware filter is set from the rules' IDs whenever the settings are saved, so that the ESP32
  has to handle fewer frames. It works best with up to about 12 different IDs; with more, most frames pass. A frame that
  passes without a rule for its ID is ignored. All frames pass when no rule is active.
- With both standard and extended IDs in active rules, the hardware filter is off because of a limitation of the ESP32's
  TWAI driver. All frames then reach the ESP32, which may impact performance.
- The receive interrupt only stores the latest frame of each ID; the rules are evaluated in WLED's main loop. A signal that
  is shorter than one pass of the loop can be missed, so use this for display only.
- While WLED writes to flash (e.g. saving a preset or the configuration), frames can be lost; repeated messages are seen
  again a few milliseconds later.
- If the messages stop (e.g. the car is switched off), the last state stays.
