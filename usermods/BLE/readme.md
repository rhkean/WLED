# BLE Usermod - Secure Bluetooth Low Energy Control

Adds secure Bluetooth Low Energy (BLE) support to WLED using NimBLE, allowing control of LEDs from mobile devices via encrypted, bonded connections.

## Features

- **Secure by Default:** Only allows connections from bonded (paired) devices
- **Encrypted:** All communication encrypted; authentication required
- **Button-Activated Pairing:** Pairing mode enabled only via button0 double-click (30-second timeout)
- **Full Endpoint Coverage:** BLE characteristics mirror HTTP/JSON endpoints
- **Real-Time Sync:** Characteristics notify clients of state changes
- **Data Chunking:** Large responses automatically chunked for MTU compatibility

## Usage

### Installation

1. This usermod is included in custom builds with the `BLE` identifier
2. Add `BLE` to `custom_usermods` in platformio.ini or platformio_override.ini
3. Build and flash to your ESP32-S3 (or ESP32 with sufficient space)

### Initial Pairing

1. **Enable pairing mode:** Double-click button 0
   - Device will advertise and accept new BLE connections for 30 seconds
   - Pairing mode auto-disables after timeout or successful pairing

2. **Pair from mobile app:**
   - Scan for WLED BLE device
   - Initiate pairing (requires PIN or just-works pairing)
   - Bond information saved in device NVS (survives power loss)

3. **Regular use:** Double-click button 0 again if you need to pair additional devices

### Mobile Client Development

**Service UUID (128-bit):**
```
47c08578-33a2-490b-b15c-2917f9874268
```

**Characteristic UUIDs:** See [BLE_UUIDs_Reference.md](../../.claude_documents/BLE_UUIDs_Reference.md)

**Example discovery:**
```
1. Scan for BLE device advertising service UUID 47c08578-33a2-490b-b15c-2917f9874268
2. Connect (requires bonding on first connection)
3. Subscribe to state notifications (characteristics 0xA0XX)
4. Write to control characteristics to change LED state
```

## Configuration

Settings available in WLED web UI under "BLE" section (future versions):

- `enabled` — Enable/disable BLE (default: true if compiled)
- `bleName` — Advertised device name (future)
- `txPower` — BLE transmit power in dBm (future)

## Characteristics

### State Control (Read + Write + Notify)
- **Power** (0xA001): bool (0x00 or 0x01)
- **Brightness** (0xA002): uint8 (0–255)
- **Color** (0xA003): uint32 (RGB as 0xRRGGBB)
- **Effect** (0xA004): uint16 (effect ID)
- **Speed** (0xA005): uint8 (0–255)
- **Intensity** (0xA006): uint8 (0–255)
- **Palette** (0xA007): uint16 (palette ID)

### Configuration (Read + Write)
- **Segments** (0xB001): JSON array (chunked if needed)
- **Presets** (0xB002): JSON array (read-only list)
- **Config** (0xB003): JSON object (full settings, chunked)

### Info (Read-Only)
- **Version** (0xC001): String "17.0.0-devV5"
- **Uptime** (0xC002): uint32 (seconds)
- **Free Heap** (0xC003): uint32 (bytes)
- **LED Count** (0xC004): uint16 (pixels)
- **Max Segments** (0xC005): uint16
- **Segment Count** (0xC006): uint16
- **Effect List** (0xC007): JSON array (chunked)

### Control (Write-Only / Triggers)
- **Preset Save** (0xD001): uint8 (preset ID to save to)
- **Preset Load** (0xD002): uint8 (preset ID to load from)
- **Reboot** (0xD003): any value (triggers restart)
- **Reset Config** (0xD004): any value (factory reset)

## Build Flags

The following flags are set for the BLE build environment:

```
-D WLED_DISABLE_ALEXA           # Save space
-D WLED_DISABLE_BLYNK           # Save space
-D WLED_DISABLE_HUESYNC         # Save space
-D WLED_DISABLE_LOXONE          # Save space
-D WLED_DISABLE_INFRARED        # Save space
-D WLED_DISABLE_WEBSOCKETS      # Save space
-D WLED_DISABLE_MQTT            # Save space
-D WLED_DISABLE_2D              # Save space
-D WLED_DISABLE_PXMAGIC         # Save space
-D WLED_DISABLE_ESPNOW          # Save space
-D WLED_MAX_BUTTONS=7           # 7 buttons available
```

Adjust as needed if code doesn't fit or if you need specific features.

## Security Model

### Threat Model
- **Authorized users:** BLE pairing is out-of-band; assumes secure pairing process
- **Bonded device:** Device must have been paired before; no anonymous connections
- **Encryption:** All traffic encrypted (AES-128 by default in NimBLE)
- **Authentication:** BLE pairing provides mutual authentication

### Limitations
- **Range:** BLE limited to ~50-100m (depending on antenna and environment)
- **Pairing Window:** 30 seconds to prevent brute-force pairing
- **Device Limit:** ~8-16 bonds in NVS (device-dependent, typically not limiting)

## Troubleshooting

### Device won't advertise
- Check if `enabled` is true in config
- Verify NimBLE library is properly included
- Check serial debug output for errors

### Can't connect even after pairing
- Ensure button0 double-click was detected (watch for serial output)
- Verify pairing mode is active (LED should indicate, app should show pairing UI)
- Check mobile app supports BLE pairing

### Characteristics not updating
- Verify notification subscriptions are active
- Check LED state is actually changing
- Monitor free heap (BLE needs heap for buffers)

### Code doesn't fit
- Further disable features in `platformio_override.ini`
- Consider using base ESP32 build with fewer features
- Check for memory leaks in BLE characteristic updates

## Development Notes

**File Structure:**
```
usermods/BLE/
├── library.json              # Metadata
├── usermod_ble.h             # Class declaration + UUIDs
├── usermod_ble.cpp           # Implementation
└── readme.md                 # This file
```

**Implementation Status:**
- ✅ Skeleton & registration
- ✅ Configuration interface
- ⏳ NimBLE initialization (Task 3)
- ⏳ Characteristic read/write (Tasks 4-5)
- ⏳ Button integration (Task 6)
- ⏳ Full endpoint coverage (Tasks 7-12)

## References

- [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino)
- [BLE UUIDs Reference](../../.claude_documents/BLE_UUIDs_Reference.md)
- [BLE Design Document](../../.claude_documents/BLE_Usermod_Design.md)
- [WLED Documentation](https://kno.wled.ge)
