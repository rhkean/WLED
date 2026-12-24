# Underglow design: LEDs, CAN signals, effects and relays

Status: 2026-12-24. Paths starting with `docs/temp/` are local and not part of the repo.

Labels: **[decided]** by the user · **[proposed]** by Claude, not confirmed · **[open]** still to decide or measure.
Unless it says "tested", statements about WLED come from reading the code and were not tried on a board.

## Paused (2026-12-24)

Paused until the user has redesigned the custom board: the KiCad version with the TCAN3403 transceiver was lost and was never on GitHub.
The last saved version (`kicad_ESP32-S3_WLED_UnderGlow_Hat`, June 14, 2026) still has the TCAN4550, a CAN controller connected over SPI. CAN2WLED needs a
plain transceiver on the ESP32's own CAN controller, so the new board has to connect TX and RX of the transceiver to two GPIOs.

| | State |
|---|---|
| Settings, formulas, hardware filter | done; formulas and filter tested on the PC and on boards |
| Interrupt, `loop()`, slots, applying the JSON (`CAN2WLED.cpp`) | written, **never compiled for a board, not tested** |
| Rules and message storage (`can_rule.*`) | tested on the PC only |
| Effects, relays, layout preset, light sleep | not started |
| Recorder for the car (ESP32RET for the S3, with SavvyCAN on the laptop) | builds; not flashed, not tested; its pins are placeholders. Not part of this repo |

To continue, in this order:

1. Get the CAN pins of the new board (RX, TX, and standby if it's connected).
2. Build CAN2WLED for the classic ESP32 and the S3 and fix what the compiler finds. This doesn't need the new board.
3. Test on a board: message to `loop()` to JSON, and whether the LEDs stall during web requests (section 6).
4. Set the recorder's pins, record in the car, confirm the signal table (section 5), and replay the recording through the rules on the PC.
5. Go on with section 10.

## 1. Goal

Messages on the car's CAN bus control WLED: turn signals, brake, reverse, doors. Built for the user's 2024 GR86, but to be
published as open source, so nothing car-specific is fixed in the code.

| Part | Job | Status |
|---|---|---|
| `CAN2WLED` usermod | receives messages, evaluates rules, applies JSON; later light sleep | settings, startup and formulas done; running the rules is written, but not built or tested |
| `user_fx` usermod | our own turn signal effects | nothing written |
| `multi_relay` usermod (exists in WLED) | switches the power of underglow/grille (high-side switch + Bosch relay) and interior (high-side switch) | not tried |
| Presets | layout (boot preset), looks, and the JSON of the rules | nothing written |

It's for display only: a signal shorter than one pass of `loop()` may be missed; delays under 200 ms don't matter [decided].

## 2. LED layout

The user's own custom board (ESP32-S3) has 8 pins designated for LED outputs; this design uses 6 of them [decided]:

| Output | Normal look | CAN signals |
|---|---|---|
| right side strip (underglow) | underglow look | front corner: turn; rear corner: turn; rear corner to strip end: brake; behind the turn segment to strip end: reverse |
| left side strip (underglow) | same | same, left side |
| grille ornaments | always the same effect as the underglow | none |
| right DRL | LEDs 2-12: own effect; LED 1: DemonEye | LEDs 2-12: right turn |
| left DRL | same | LEDs 2-12: left turn |
| interior | its own effect | doors, once the message is confirmed |

- **Turn segments: 11 LEDs each** [decided]: 4 underglow corners + 2 DRLs = 6 segments, 66 LEDs; 3 segments (33 LEDs) per side.
- **DRL turn segment** = LEDs 2-12 counted from 1 = `"start":1, "stop":12` (WLED counts from 0; `stop` is not included).
- **DemonEye** = LED 1 of each DRL board, `"start":0, "stop":1`: its own segment, changed by an effect or preset, not affected by the
  underglow setting [decided].
- **Brake** [decided]: from the start of the rear turn segment to the end of the strip. **Reverse** [decided]: from the end of the rear
  turn segment to the end of the strip. Same on both sides.
  Example with a made-up 60 LED strip, numbered from front to rear, turn segments at made-up places:

  | Segment | LEDs (from 0) | start | stop |
  |---|---|---|---|
  | underglow | 0-59 | 0 | 60 |
  | front turn | 5-15 | 5 | 16 |
  | rear turn | 40-50 | 40 | 51 |
  | brake | 40-59 | 40 | 60 |
  | reverse | 51-59 | 51 | 60 |

  The physical rear corner of the car would be near LED 45 (counted from 1), so the rear turn segment wraps around the corner and
  reverse is on the rear only.

  The right and left strips meet in the center of the rear [decided], so the rear looks like this:

  | State | left corner | center (both strip ends) | right corner |
  |---|---|---|---|
  | brake | red | red | red |
  | reverse | underglow | white | underglow |
  | brake + reverse | red | white | red |
  | brake + left turn | amber / black, blinking | red | red |

  While braking, the turn corner alternates between amber and black, not red [decided]. The brake segment goes to the end of the strip
  so that braking stays visible next to the blinking corner.

- WLED numbers all outputs in one row: add the first LED number of the strip's output to these values.
- [open] LED count of every strip; start/stop of the underglow corners; which end
  the data enters; direction of the sweep on each segment (set with the segment's `rev`).

### Segments

The layout preset creates (defines) all of them at boot; the last column says whether they are also switched on then.
18 in total; ESP32 allows 32 (64 with PSRAM). A higher ID is drawn on top. IDs [proposed]:

| ID | Segment | On at boot? |
|---|---|---|
| 0, 1 | underglow right, left | on |
| 2 | grille | on |
| 3, 4 | DRL right, left, LEDs 2-12, normal look | on |
| 5 | interior | [open] |
| 6, 7 | DemonEye right, left | off |
| 8, 9 | brake right, left | off |
| 10, 11, 12 | turn right: DRL, front corner, rear corner | off |
| 13, 14, 15 | turn left: DRL, front corner, rear corner | off |
| 16, 17 | reverse right, left | off |

**Priority where segments share LEDs** [decided], high to low: reverse, turn (light phase, then black phase), brake. Brake lies under both;
turn and reverse don't overlap. So braking while signalling and reversing shows all three. A switched-off segment isn't drawn, so what
lies below shows through.

## 3. Power and relays

| Part | Power |
|---|---|
| DRLs | from the headlight itself [decided] |
| underglow + grille | together through one Bosch relay, its coil driven by a TPS1HC120-Q1 [decided]; relay 0 [proposed] |
| interior | its own high-side switch, TPS1HC120-Q1 [decided]; driven like a relay by `multi_relay`: relay 1 [proposed] |

- **Underglow off = underglow strips and grille completely off, including the CAN signals on the corners** [decided]. So only the
  relay has to switch; segments and rules stay as they are:
  `{"MultiRelay":{"relay":0,"on":"t"}}` (`"t"` toggles; `true` / `false` switch on / off)
- DRL turn signals and interior keep working then. DRLs light up only when the headlights power them, so no headlight rule is needed.
- **Off button:** should only manage the underglow [decided]. WLED's own main switch turns off all LEDs, including DRLs, interior
  and signals. First version [proposed]: the main switch always stays on; the toggle preset above is used instead (interface or
  physical button). [open] Can the real power button be redirected by a small usermod of our own? Not examined.

**`multi_relay` usermod**
- Up to 4 relays (build option `MULTI_RELAY_MAX_RELAYS`, max 8), numbered from 0.
- Setting `external` on: the relay doesn't follow the main switch and changes only by command (JSON, HTTP, MQTT, button).
- It reads its part of the normal state JSON, so a preset or rule can switch LEDs and relay together:
  `{"seg":[{"id":5,"on":true}],"MultiRelay":{"relay":1,"on":true}}`
- The setting `active-high` is misnamed: ticked, the pin goes LOW for "on" (code: `invert`). For an input that is on when HIGH, like
  the enable input of the TPS1HC120-Q1, leave it unticked.
- `external` relays are off at start; the boot preset can switch them on (`setup()` of the usermods runs before the boot preset).
- WLED's built-in relay has only one pin and follows the main switch: not suitable.

**Data lines:** WLED keeps sending data to strips without power (relay off, headlights off). LEDs can then glow faintly or be damaged;
best blocked on the board. The low data pins in light sleep (section 9) don't cover this, because WLED is awake.

## 4. Presets and JSON

- Everything is in `presets.json` on the board: slots 1-250. **0 means "no preset"** and can't be used.
- **Layout preset** [decided]: one preset creates all segments with `start`/`stop`, effect and colour; the signal segments are off. It's
  set as the boot preset in the LED settings. Segments exist only in memory, so this has to run first.
- **All other JSON refers to segments by `id` only**, never with `start`/`stop`. Unknown IDs are ignored.
- `stop` is the LED boundary, not an action. **Never use `"stop":0`:** it deletes the segment. Presets saved the normal way with
  "Save segment bounds" write `{"stop":0}` for unused slots and can delete the signal segments. For looks: bounds off, "Checked
  segments only", or a plain command with IDs.
- Keep the signal and DemonEye segments unselected (`"sel":false`), or changes in the interface affect them too. Master brightness
  still applies to all LEDs.
- Without `id`, the position in the list counts. All entries of a list take effect with the same frame; unlisted segments don't change.
- There's no duration for a preset or segment, only for playlists (`dur`, tenths of a second). WLED runs only one playlist at a time and
  any preset cancels it, so playlists are **not** suitable for the signals.
- `"tt":0` = no fade for this one call. Without it, switching on takes the normal transition time.

Example (left side only; LED numbers and effect number 220 are made up):

```json
{
  "0": {},
  "1": {"n":"Layout (boot)", "on":true, "bri":128,
    "MultiRelay":{"relay":0,"on":true},
    "seg":[
      {"id":1,  "start":0,   "stop":120, "on":true,  "fx":28,  "n":"Underglow left"},
      {"id":4,  "start":121, "stop":132, "on":true,  "fx":2,   "sel":false, "n":"DRL left"},
      {"id":7,  "start":120, "stop":121, "on":false, "fx":0,   "sel":false, "n":"DemonEye left"},
      {"id":9, "start":100, "stop":120,  "on":false, "fx":0,   "sel":false, "col":[[255,0,0]],   "n":"Brake left"},
      {"id":13, "start":121, "stop":132, "on":false, "fx":220, "sel":false, "col":[[255,100,0]], "n":"Turn left DRL"},
      {"id":14, "start":5,   "stop":16,  "on":false, "fx":220, "sel":false, "col":[[255,100,0]], "n":"Turn left front"},
      {"id":15, "start":100, "stop":111, "on":false, "fx":220, "sel":false, "col":[[255,100,0]], "n":"Turn left rear"}
    ]},
  "2": {"n":"Brake on",  "tt":0, "seg":[{"id":8,"on":true},{"id":9,"on":true}]},
  "3": {"n":"Brake off", "tt":0, "seg":[{"id":8,"on":false},{"id":9,"on":false}]},
  "4": {"n":"Turn left", "tt":0, "seg":[{"id":13,"on":true,"o1":"t"},{"id":14,"on":true,"o1":"t"},{"id":15,"on":true,"o1":"t"}]},
  "5": {"n":"Underglow on/off", "MultiRelay":{"relay":0,"on":"t"}}
}
```

This shows the principle only: the real layout has to create all 18 segments in ID order, because WLED adds a new segment at the end
of its list, whatever `id` says.

## 5. CAN2WLED: rules

**A rule = name, ID (with extended checkbox), equation, preset slot** [decided]. Max. 32 rules, 16 in builds
without PSRAM support (`BOARD_HAS_PSRAM` not set) [decided].

**Action: JSON from a preset slot** [decided, user idea]. The slot only stores the JSON; it isn't loaded as a preset:
- It's written and tested in WLED's preset editor. CAN2WLED reads it into memory at startup and applies it with `deserializeState()`,
  as the infrared code (`ir.cpp`) and the RF433 usermod do.
- Advantages over running the preset: a playlist isn't cancelled (unless the JSON contains `fx`), no file access per signal, and
  several rules can act in the same pass.
- After a preset is edited, the slots must be read again: watch `presetsModifiedTime`.
- WLED's JSON memory is shared: if it's busy, the rule is checked again in the next pass (section 6).
- `{"ps":n}` inside the JSON is ignored if n is already the current preset.
- [open] Maximum length: 256 characters were agreed for JSON inside the rule; for slots see the proposal in section 6.
- No direct segment control in C++ [decided]: JSON lets every rule be customized. (Also, `getSegment()` with an unknown ID returns the main
  segment, so the wrong LEDs would change.)

**Triggering:** each rule remembers its last result; only the change from false to true applies the JSON. After start or saving settings, it
begins as false. "Off" needs its own rule, except for turn signals (the effect ends itself).

**One rule looks at one message only** [decided]. "Turn AND headlights" isn't needed, because DRLs without headlight power stay dark anyway.

### Equations

Syntax as in RaceChrono [decided]: https://racechrono.com/support/equations. Per rule, the checkbox "RaceChrono Formula" replaces the data mask
and data value with a formula [decided]. Bytes are `A` to `H`, the whole message is `raw`. The rule runs when the result is greater than 0, not when it's
0 or less [decided]; inside a formula everything but 0 is true, as in C (`&&`, `||`, `!`, `if`).

[proposed]
- Everything from "Basics", "Operators", "Variables and constants" and "Basic functions"; not `device()` and `channel()`.
- `start()` checks the text and translates it once into a short list of steps; `loop()` only runs the steps.
- An invalid equation switches off only its own rule, and the page says which one.
- Message too short for a byte that's used: false. `NaN`: false. Max. 128 characters.
- Precedence as in C: `G & 4 == 0` means `G & (4 == 0)`; correct is `(G & 4) == 0`.

### Signals for the GR86

All still to be confirmed in the car. Bytes in the sources count from 0 (byte 4 = `E`).

| Signal | ID | Equation | Source |
|---|---|---|---|
| Left turn | 390 | `G & 4` | opendbc; gr86.org (the bit blinks with the lamp) |
| Right turn | 390 | `G & 8` | same |
| Brake on / off | 139 | `E & 4` / `(E & 4) == 0` | ft86 gen2 page, opendbc |
| Reverse on / off | 228 | `C & 1` / `(C & 1) == 0` | ft86 gen2 page only |
| Door front left / right | 3AC | `E & 1` / `E & 2` (either: `E & 3`) | opendbc, other Subarus |
| Low / high beam (probably not needed) | 3AC | `H & 2` / `H & 4` | opendbc, other Subarus |
| Ignition, ACC, dome light | - | - | not found |

Sample IDs: `docs/temp/CAN2WLED/can_ids_ft86_gen2.csv`, downloaded sources in `docs/temp/CAN2WLED/sources/`.

## 6. CAN2WLED: data flow

1. **`start()`** [decided except details]: makes one entry per different ID from the active rules (rules with the same ID share it), sets the
   hardware filter and starts the controller.
2. **Interrupt** [decided]: stores only the latest message per watched ID; no queue, no rule evaluation. Other IDs are ignored.
3. **`loop()`** [decided]: makes one copy of each new message and evaluates all rules with that ID against the same copy, in rule order.
4. A rule that changes from false to true applies its JSON.

The code for this section is written, but not yet built or tested on a board. The rest of this section up to "Hardware filter" is **[proposed]**
unless marked otherwise. "Slot" always means a preset slot; the entry for an ID is a "watched ID".

### Who runs when

| Code | Runs in | May touch |
|---|---|---|
| `onRxDone()` | interrupt, on the core that started the controller | only the watched IDs |
| `loop()` | WLED's main task | watched IDs (reading), rules, actions |
| `readFromConfig()` | main task at boot, **web server task** when settings are saved | rules; watched IDs only while the controller is stopped |

So two things have to be protected, both without a lock of our own:

- **Interrupt <-> `loop()`:** the version counter of each watched ID (see below).
- **Settings <-> `loop()`** [decided]: WLED's JSON lock (`requestJSONBufferLock()`). WLED always holds it while it calls `readFromConfig()`, so `loop()`
  only has to take it before it uses the rules. `addToConfig()` is also called with this lock held, and `appendConfigData()` runs in the same task
  as saving, so they need nothing more.

### Data structures

```cpp
// latest message of one watched ID; written by the interrupt, read by loop()
struct WatchedId {
  uint32_t id;                          // bit 31 set = extended ID; only changed while the controller is stopped
  std::atomic<uint32_t> version{0};     // odd = the interrupt is writing; changes with every message
  std::atomic<uint32_t> data[2];        // 8 data bytes
  std::atomic<uint32_t> len;            // number of data bytes
  uint32_t seenVersion = 0;             // only loop(): version it has already evaluated
};

struct CanRule {
  // as now: name, id, ext, preset (= slot number), and useFormula with formula + equation, or dataMask + dataValue
  uint8_t watched;                      // index in watchedIds
  bool    lastResult = false;           // only loop(): to find the change from false to true
  char   *action = nullptr;             // JSON text from the preset slot, nullptr = none

  bool matches(const uint8_t *data, uint8_t len) const;   // formula > 0, or mask and value
};

WatchedId watchedIds[MAX_RULES];        // worst case: every rule has its own ID
uint8_t   watchedCount;
bool          reloadActions;            // set when settings were read
unsigned long actionsTime;              // presetsModifiedTime when the slots were read
```

- About 25 bytes per watched ID (0.8 KB for 32 rules, 0.4 KB for 16) and about 100 bytes per rule (3.1 / 1.6 KB), plus formulas and actions.
- `data` is two 32-bit values, because the chip can read or write these in one step; 64 bits would need a lock.
- Two rules with the same slot each keep their own copy of the JSON: simpler, and signals have short JSON.

### Data flow

```text
 CAN bus -> hardware filter -> onRxDone()                     interrupt
                                 find the watched ID, store the message
                                        |
                                   watchedIds[]               version counter, no lock
                                        |
                               loop()   v                     main task
                                 new version? -> JSON lock (busy: next pass) -> copy -> rules with this ID, in rule order
                                 false -> true? -> deserializeState(action)

 presets.json --(start, or presets changed)--> loop(): action texts in memory
 settings page --(readFromConfig, web server task)--> rules     JSON lock
```

### Interrupt -> loop()

The interrupt never waits, and `loop()` never blocks the interrupt. The version counter shows whether a copy is complete:

```cpp
// interrupt, the only writer
version = version + 1;                  // odd: writing
data[0], data[1], len = message;
version = version + 1;                  // even: complete

// loop()
before = version;
if (before == seenVersion || before is odd) -> next ID     // nothing new, or being written
copy data and len;
if (version != before) -> next ID                          // overwritten while copying: again in the next pass
```

- The real code needs the right memory order (`std::atomic_thread_fence`), because interrupt and `loop()` can run on different cores.
- No "new" flag: setting it in the interrupt and clearing it in `loop()` could lose a message that arrives in between.
- The interrupt finds the ID by comparing one after the other: at most 32 comparisons, no search structure needed.
- `onRxDone()` skips remote frames (they carry no data) and always returns false, because it wakes no task.
- During flash writes the interrupt is delayed (the driver's interrupt isn't in IRAM in the framework build), so messages can be lost. Harmless,
  because the car repeats them.

### loop(): evaluate and apply

1. No watched ID with a new message, and no slots to read: return. This check is only a hint, made without the lock.
2. `requestJSONBufferLock()`. If it fails, return and try again in the next pass.
3. Usermod off or controller not running: release the lock and return.
4. Settings or presets have changed: read the slots again (see below).
5. For each watched ID with a new message: copy it, store `seenVersion`, evaluate its rules in rule order and store the results. A rule that changes
   from false to true applies its JSON right away.
6. `releaseJSONBufferLock()`.

- No list of waiting rules is needed: while the lock is busy nothing is evaluated, and afterwards the newest message decides.
- A signal that comes and goes while the lock is busy is missed.
- The JSON is applied with `CALL_MODE_NO_NOTIFY`, so that signals aren't sent to other WLED devices [decided]: these can use their own CAN2WLED.
- **Disadvantage:** `requestJSONBufferLock()` waits up to 250 ms if the lock is taken, and `loop()` stands still for that time. Any new message during a
  web request is enough, e.g. with the WLED page open in the car. Measure on a board whether the LEDs really stall. If so, propose an optional
  waiting time for `requestJSONBufferLock()` to WLED (default 250 ms, CAN2WLED uses 0).
- Debug builds print two lines each time the lock is used, so there is a lot of output with many messages.

### Settings -> loop()

`readFromConfig()` stops the controller (so the interrupt can't write), replaces the rules, sets `reloadActions`, builds `watchedIds` and starts the
controller. WLED holds the JSON lock for all of this. All rules begin with false again.

### Reading the slots

- In `loop()`, not in `setup()`: when `reloadActions` is set or `presetsModifiedTime` differs from `actionsTime`. It uses the
  JSON memory, which `loop()` has locked at that point.
- Each used slot is read with `readObjectFromFileUsingId()`, name and quick load label are removed, and the rest is kept as text (`p_malloc()`: PSRAM if
  the board has it).
- A rule whose slot is empty or too long doesn't run. The settings page should say so, like for an invalid formula (not done yet; now only in debug output).
- Maximum length of an action [decided]: 512 characters, can be changed with the build flag `-D CAN2WLED_MAX_JSON_LEN=...` (name [proposed]).
  The turn signal example has about 100.
- `presetsModifiedTime` counts in seconds: a preset saved twice in the same second may be read only once.

### Memory (worst case)

Every rule has its own ID, a formula of 128 characters and a JSON text of 512 characters (the default):

| Data | Per rule | 32 rules, with PSRAM | 16 rules, without PSRAM |
|---|---|---|---|
| Latest messages (`watchedIds`) | 24 bytes | 0.8 KB DRAM | 0.4 KB DRAM |
| Rules | 100 bytes | 3.1 KB DRAM | 1.6 KB DRAM |
| Formula texts | 144 bytes | 4.5 KB DRAM | 2.3 KB DRAM |
| Translated formulas | up to 432 bytes | 13.5 KB DRAM | 6.8 KB DRAM |
| JSON texts | 516 bytes | 16.1 KB **PSRAM** | 8.1 KB DRAM |
| **DRAM in total** | | **22 KB** | **19 KB** |

- Calculated from the code and this proposal, not measured on a board. The largest translated formula (429 bytes) was measured on the PC with
  `.1+.1+.1...`, the most wasteful formula found.
- Not included: up to about 1 KB for memory management, and the CAN driver's own memory.
- Formulas are in DRAM because the framework keeps allocations of up to 4096 bytes there when it can.

### Still to decide

- No message for a longer time (car switched off while braking): the last state stays; to be solved together with light sleep [decided].
- [open] Do the LEDs stall while `loop()` waits for the JSON lock? Measure on a board (see above).
- [open] Pass duration with all rules firing at once: measure on both boards.

No longer needed: list of waiting presets, queue length option.

### Hardware filter (committed, reviewed by the user)

- The controller drops messages no rule needs. `findBestCanFilter()` picks the best one or two filters for the IDs of all rules.
- One filter checks a whole 11- or 29-bit ID; two filters check a whole 11-bit ID, but only the upper 16 bits of a 29-bit ID.
- The driver passes only one ID format: with 11-bit and 29-bit rules together, there's no hardware filter; the page says so.
- It can only be set while the controller is stopped, so it's set in `start()`.
- Target: about 75% of unwatched IDs blocked with 8 watched IDs, about 50% with 12, calculated in 50-100 ms. Tested on ESP32 and S3
  (self-test without a bus): 0 errors, at most 11.3 ms.
- Explanation and results: `docs/temp/CAN2WLED/filter/can_filter.md`. A learning scan of the bus is only a future idea.

### Settings (first version committed; preset not yet replaced by the slot)

`enabled`, `br` bitrate, `pin` [RX, TX], `ext` allow extended IDs, `rules` with `n` name, `ps` preset, `ex` extended, `id`, `dm` data mask,
`dv` data value, or with `rf` (RaceChrono Formula) `eq` formula. `ps` becomes the slot number.
- `ext` off: extended rules are deleted; the page asks first. Usermod disabled: controls greyed out, pins released.
- The controller only listens, it never sends or acknowledges.
- `settings.js` is readable; `settings_js.py` minifies it during the build. Maintainers don't have to do anything.
- Idea for the data structures: profiles for several vehicles (bitrate + rules) [open].

## 7. Turn signal effects (`user_fx` usermod)

`user_fx` is WLED's place for users' own effects: a function per effect, registered with `strip.addEffect(255, ...)`; it then appears in WLED with
sliders and checkboxes. **Several styles planned: fill (wipe), chase and others** [decided]. Changing the style means setting another effect on
the turn segments; the CAN rules stay the same.

One run of the effect covers a whole blink [decided, user idea]:

| Phase | What you see |
|---|---|
| 1. sweep | the 11 LEDs light up in the style of the effect |
| 2. dark | whole segment black, still covering the underglow |
| 3. finished | no new blink: the segment switches itself off and the underglow shows again |

- **Restart:** `"o1":"t"` flips checkbox 1; the effect starts over when it changes. So each blink of the car re-synchronizes it. Necessary, because
  applying the same preset again doesn't restart an effect, and neither does `on`: a switched-off segment's effect keeps running unseen.
  `"t"` for `o1` isn't in the WLED docs, only in the code (`json.cpp:308`).
- **Switching off:** `SEGMENT.on = false` directly (not `setOption()`, which starts a fade). Should apply in the same frame. **Test this first**, together
  with the restart. Fallback: separate "off" rule.
- One rule per side: no "off" rule, no black preset, no playlist. The sides are independent, so hazard lights work too.
- Time base: the start time of this run, not the global clock. The built-in Wipe/Chase use the global clock and don't begin at the first LED.
- [proposed] Shared code for start, restart, dark phase and switching off; each effect only draws its sweep. Colour from the segment, direction
  through `rev`; sliders for sweep time, total time and soft edge.
- Total time = a bit longer than the car's blink cycle [open: measure from the recording]. Example sweep of 0.45 s: 41 ms per LED, about 2 frames.
- Faster blinking (broken bulb): the restart cuts the dark phase short.
- The three segments of a side have the same length and start together, so they stay in step.
- The effect number depends on the build: only the layout preset (or a style preset) should contain it.

## 8. Checks in the car

- Which IDs are on the chosen connector, and how often; confirm the signal table.
- Do the turn bits blink with the lamp? Length of a blink cycle and of the longest dark phase.
- Does the bus go silent when parked? After how long, and how often does it wake up?

## 9. Light sleep (later step, part of CAN2WLED) [decided]

Light sleep, data pins low while sleeping, wake by the WUP signal (wake-up pattern) of the CAN bus.

- **Sleep:** stop CAN and LED output, relays off, data pins low and locked (`gpio_hold_en()`), Wi-Fi/Bluetooth off, transceiver to standby, wake
  on RX low (`gpio_wakeup_enable()`, `esp_sleep_enable_gpio_wakeup()`), `esp_light_sleep_start()`.
- **Wake:** the reverse. Memory is kept, so no restart. The waking message is lost; the phone has to reconnect.
- The transceiver needs standby with wake-up over the bus, and its standby pin on a GPIO. The user has already thought of the hardware side.
- WLED has no light sleep; the `deep_sleep` usermod restarts the board. Automatic light sleep isn't in the framework build (`CONFIG_PM_ENABLE` off).
- [open] When to sleep. [proposed] After a set time without a CAN message.

## 10. Next steps

1. Equation engine: done, in the usermod (`can_equation.*`). Tests and board timing: `docs/temp/CAN2WLED/equation/`.
2. Data flow, `loop()` and JSON from the slots (section 6): written, PC test of `can_rule.*` in `docs/temp/CAN2WLED/rule/`. Next: build, then test on boards.
3. Settings page: slot instead of preset, message for empty or too long slots (the formula is done).
4. Effects: small test of restart and self switch-off on a board, then the first styles.
5. The filter stays in its own file, but shares its ID constants with `can_rule.h`, so that nothing is declared twice.
6. `readme.md`: corrected on 2026-12-24 to match the code; check it again after the board tests and before publishing.
7. Test in the car. Light sleep.
8. TODO, only after the simple true/false rules are complete: use the value of an equation in the JSON, e.g. more brake pressure = brighter
   red. All of this is [proposed] or [open]:
   - `CanEquation::evaluate()` already returns the number and whether it's an integer or a real number, so the engine doesn't change. `int(...)` in
     the formula makes an integer. The value is handled in `can_rule.*`, next to `matches()`.
   - Each rule needs a setting: run on true, or pass the value.
   - Placeholder in the JSON, e.g. `{"bri":"%d"}`. It must be in quotes, because WLED's editor refuses invalid JSON. WLED accepts numbers as text for
     `bri`, `sx` and `ix`, among others; colours must be checked.
   - The usermod replaces the placeholder itself. Text from a preset is never used as a `printf()` format, because a wrong placeholder could crash
     the board.
   - [open] When is it applied? Now a rule only fires when it changes from false to true. A value must be applied each time it changes, possibly
     with a limit, e.g. 10 times per second.

[open] Pin numbers of the board: LED outputs, CAN RX/TX, the two TPS1HC120-Q1 enable inputs. WLED on the S3 drives 4 LED outputs through RMT and up to 8 more through the parallel (LCD) output, so 6 to 8 outputs fit.

## 11. Dropped

| Idea | Why |
|---|---|
| Evaluating rules in the interrupt; queue | equations are too much for it; the latest message is enough |
| ID mask per rule | confusing, not needed |
| Two presets per rule, hold time | rule stays simple; the effect does it |
| Playlists for blinking | only one at a time, any preset cancels it |
| Black "off" preset and "off" rule for turn signals | the effect has its own dark phase |
| Running presets from rules; JSON text inside the rule | JSON from a preset slot |
| Changing segments directly in C++ | not configurable per rule |
| Rule for DRL with headlights | the headlight powers the DRL |
| Segments stay lit for CAN signals when underglow is off | user: everything off |
