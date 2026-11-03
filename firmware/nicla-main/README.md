# Nicla-BLE

Firmware for an Arduino **Nicla Sense ME** mounted on a boat hull. The
firmware reads the BHI260 sensor fusion rotation vector and broadcasts the
boat orientation as a quaternion over Bluetooth Low Energy (BLE).

The ESP32 or Node-RED gateway can use this orientation to calculate the true
boom angle relative to the boat.

## Features

- Uses the accelerometer, gyroscope, and magnetometer fusion output.
- Publishes a normalized quaternion at 10 Hz.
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
| Update rate | 10 Hz |
| Payload size | 20 bytes |

Each notification contains the following packed fields:

| Offset | Size | Type | Description |
|---:|---:|---|---|
| 0 | 4 bytes | `float` | Quaternion `w` |
| 4 | 4 bytes | `float` | Quaternion `x` |
| 8 | 4 bytes | `float` | Quaternion `y` |
| 12 | 4 bytes | `float` | Quaternion `z` |
| 16 | 4 bytes | `uint32_t` | Sequence number |

The payload uses the Nicla's native little-endian representation. Consumers
should decode IEEE-754 32-bit floats and a little-endian 32-bit unsigned
sequence number. The sequence number increments after each successful
notification.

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

5. Connect a BLE central to `NiclaMain` and subscribe to the quaternion
   characteristic notifications.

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
