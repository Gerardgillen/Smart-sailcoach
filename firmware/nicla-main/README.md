# Nicla-BLE

Firmware for an Arduino **Nicla Sense ME** mounted on a boat hull. The
firmware reads the BHI260 sensor fusion rotation vectors and raw accelerometer
data, then broadcasts them over Bluetooth Low Energy (BLE).

The ESP32 or Node-RED gateway can use this orientation to calculate the true
boom angle relative to the boat.

## Features

- Uses the accelerometer, gyroscope, and magnetometer fusion output.
- Publishes normalized orientation quaternions and acceleration at 10 Hz each.
- Sends data only while a BLE central is connected.
- Automatically resumes advertising after disconnecting.
- Reports connection and sensor status over the serial monitor.
- Uses the onboard LED to show state:
  - Blue: advertising
  - Green: connected
  - Red: BLE initialization error

## Hardware and software

- Arduino Nicla Sense ME
- USB cable and a computer with [PlatformIO](https://platformio.org/)
- PlatformIO IDE extension for VS Code, or PlatformIO Core CLI
- BLE central/gateway compatible with the service and characteristic UUIDs below

The project is configured for:

- Platform: `nordicnrf52`
- Board: `nicla_sense_me`
- Framework: Arduino
- Serial monitor speed: `115200`

PlatformIO installs these libraries automatically:

- `arduino-libraries/ArduinoBLE`
- `arduino-libraries/Arduino_BHY2`

## BLE interface

| Item | Value |
|---|---|
| Device name | `NiclaMain` |
| Service UUID | `e905de3e-0000-44de-92c4-bb6e0bbb0212` |
| Characteristic UUID | `917649a1-d98e-11e5-9eec-0222a5d5c51b` |
| Characteristic properties | Read, Notify |
| Update rate | 10 Hz per packet type |
| Payload size | 20 bytes |

Notifications alternate between these two packet types.

**Orientation packet (version 2)**

| Offset | Size | Type | Description |
|---:|---:|---|---|
| 0 | 1 byte | `uint8_t` | Version `2` |
| 1 | 1 byte | `uint8_t` | RV accuracy (`0`-`3`) |
| 2 | 8 bytes | 4 × `int16_t` | RV quaternion `w,x,y,z`, value × 16384 |
| 10 | 8 bytes | 4 × `int16_t` | GRV quaternion `w,x,y,z`, value × 16384 |
| 18 | 2 bytes | `uint16_t` | Sequence number |

**Acceleration packet (version 3)**

| Offset | Size | Type | Description |
|---:|---:|---|---|
| 0 | 1 byte | `uint8_t` | Version `3` |
| 1 | 1 byte | `uint8_t` | Reserved (`0`) |
| 2 | 6 bytes | 3 × `int16_t` | Acceleration `x,y,z`, raw BHY2 units (mg) |
| 8 | 10 bytes | bytes | Reserved (`0`) |
| 18 | 2 bytes | `uint16_t` | Sequence number |

All multi-byte values use the Nicla's native little-endian representation.
The sequence number increments after each successful notification.

## Optional disconnect test

For BLE reconnect testing, uncomment the `disconnectedTesting();` line in
`src/main.cpp`. When a central has been connected for five seconds, the Nicla
sends one version 4 disconnect-test packet, prints the result over serial, and
disconnects itself. The test function is disabled by default and does not run
when that line remains commented out.

The version 4 packet uses byte `0` as the version (`4`), byte `1` as the reason
(`1` means deliberate test disconnect), bytes `2`-`5` as the little-endian
connection duration in milliseconds, and bytes `18`-`19` as the sequence
number.

## Getting started

1. Connect the Nicla Sense ME over USB.
2. Open this folder in VS Code with the PlatformIO extension installed.
3. Build and upload the firmware:

   ```text
   PlatformIO: Build
   PlatformIO: Upload
   ```

   Or use the PlatformIO CLI:

   ```powershell
   pio run -e nicla_sense_me
   pio run -e nicla_sense_me -t upload
   ```

4. Open the serial monitor:

   ```powershell
   pio device monitor -b 115200
   ```

   A successful startup prints:

   ```text
   NiclaMain ready, advertising
   ```

5. Connect a BLE central to `NiclaMain` and subscribe to the characteristic
   notifications.

## Serial diagnostics

The firmware prints one status line per second, including:

- BLE connection and notification subscription state
- Rotation sensor initialization state
- Whether quaternion data is available
- Notifications sent during the previous second
- Current sequence number and quaternion
- Sensor fusion accuracy

Examples of connection events:

```text
[BLE] connected to <central-address>
[BLE] disconnected from <central-address> -> advertising again
```

## Project layout

```text
.
├── platformio.ini   # PlatformIO environment and dependencies
├── src/
│   └── main.cpp     # Sensor, BLE, LED, and serial-monitor logic
└── README.md
```

## Troubleshooting

- **No serial output:** Confirm the monitor speed is `115200` and that the
  correct serial port is selected.
- **BLE does not advertise:** Check the red LED and serial output for a
  `BLE.begin()` failure, then reset the board.
- **No quaternion notifications:** Confirm the central is connected and has
  subscribed to the characteristic notifications.
- **Rotation data is unavailable:** Reset the board and verify that the
  Nicla sensor firmware and `Arduino_BHY2` dependency are up to date.

## License

No license is currently specified for this project.
