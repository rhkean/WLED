# CAN2WLED

Runs a WLED preset when a matching CAN message is received, the same way a button press runs its macro.
For example, a car's turn signal message can switch the LEDs to an "indicator" preset and back.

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
| `-D CAN2WLED_QUEUE_LEN=n` | 16 | matched presets waiting to be applied |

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
| `ps` | preset to run; 0 = rule off |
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

Rules are edge-triggered: cars repeat most messages every 10 to 100 ms, so a rule runs its preset only when a frame
with its ID changes it from "not matching" to "matching". Frames with other IDs do not change a rule's state.

### Example: turn signal on and off

Assume (example values, look up the real ones for your car) the left turn signal is bit 5 of data byte 1 in
standard message `3C0`:

| `n` | `ps` | `id` | `dm` | `dv` |
|---|---|---|---|---|
| Turn signal left on | 3 | `3C0` | `00 20` | `00 20` |
| Turn signal left off | 1 | `3C0` | `00 20` | `00 00` |

Preset 3 runs when the bit turns on, preset 1 when it turns off. In `cfg.json`:

```json
"CAN2WLED": {
  "enabled": true, "br": 500000, "pin": [4, 5], "ext": false,
  "rules": [
    { "n": "Turn signal left on",  "ps": 3, "ex": false, "id": "3C0", "dm": "0020000000000000", "dv": "0020000000000000" },
    { "n": "Turn signal left off", "ps": 1, "ex": false, "id": "3C0", "dm": "0020000000000000", "dv": "0000000000000000" }
  ]
}
```

## Info page

Shows the bus state (active, warning, passive, bus-off), the number of received frames (only those that pass the
hardware filter, see Notes), the number of matches lost because the queue was full, and the last preset that was run.

## Notes

- The CAN controller's hardware filter is set from the rules' IDs whenever the settings are saved, so that the ESP32
  has to handle fewer frames. It works best with up to about 12 different IDs; with more, most frames pass. A frame that
  passes without a rule for its ID is ignored. All frames pass when no rule is active.
- With both standard and extended IDs in active rules, the hardware filter is off because of a limitation of the ESP32's
  TWAI driver. All frames then reach the ESP32, which may impact performance.
- Frames are checked in the CAN driver's receive interrupt. While WLED writes to flash (e.g. saving a preset or the
  configuration), frames can be lost; repeated messages are seen again a few milliseconds later.
- After bus-off the usermod starts the driver's recovery automatically.
