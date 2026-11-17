# ESP32 BLE-to-MQTT Gateway

Firmware for an ESP32 gateway that receives orientation data from two Nicla
devices over BLE, publishes it over MQTT, and publishes GPS data received on a
UART connection.

The active PlatformIO firmware is [`src/main.cpp`](src/main.cpp). The project
also contains `ESP32-BLE.ino`, an older standalone sketch; PlatformIO builds
the source under `src/`.

## What it does

- Scans for and connects to both Nicla BLE peers:
  - `NiclaMain` for hull orientation data.
  - `NiclaBoom` for boom orientation data.
- Subscribes to BLE notifications and accepts 20-byte packet versions 2 and 3.
- Validates both quaternions in each packet before accepting the sample.
- Converts the `NiclaMain` compass quaternion to heading, roll, and pitch.
- Connects to one of the Wi-Fi networks configured in `src/main.cpp`, trying
  the configured networks in sequence.
- Connects to the configured MQTT broker and publishes orientation, boom,
  status, and GPS messages.
- Reconnects BLE peers when notifications stop arriving for three seconds.

BLE scanning and connection attempts are managed separately so the ESP32 does
not scan and connect at the same time. Wi-Fi modem sleep is intentionally
left enabled because Wi-Fi and BLE share the ESP32 radio.

## Hardware connections

The GPS uses ESP32 hardware serial port 2:

| GPS signal | ESP32 pin |
| --- | ---: |
| GPS TX | GPIO 16 (`RX_Pin`) |
| GPS RX | GPIO 17 (`TX_Pin`) |

The GPS baud rate is `9600`.

The AS5600 wind vane encoder uses the ESP32 I2C bus:

| AS5600 signal | ESP32 pin |
| --- | ---: |
| SDA | GPIO 21 |
| SCL | GPIO 22 |

The I2C bus runs at `100 kHz`.

The two Nicla devices must advertise the BLE services and characteristics
configured in `src/main.cpp`:

| Peer | Service UUID | Characteristic UUID |
| --- | --- | --- |
| NiclaMain | `e905de3e-0000-44de-92c4-bb6e0bbb0212` | `917649a1-d98e-11e5-9eec-0222a5d5c51b` |
| NiclaBoom | `a7c1b3f0-1234-4abc-9def-1a2b3c4d5e6f` | `b8d2c4e1-5678-4bcd-aefc-6f7e8d9c0a1b` |

## BLE packet format

Orientation notifications use a version 2 packet with this layout:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 1 byte | Packet version (`2`) |
| 1 | 1 byte | Compass accuracy (`0`–`3`) |
| 2 | 16 bytes | RV and GRV quaternions: eight little-endian `int16` values |
| 18 | 2 bytes | Sequence number: little-endian `uint16` |

The eight quaternion values are scaled by `16384`. The first four values are
the RV quaternion (with compass heading); the next four values are the GRV
quaternion (gyro-only). Both quaternions must have a squared length between
`0.8` and `1.2`.

NiclaMain alternates orientation packets with acceleration version 3 packets:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 1 byte | Packet version (`3`) |
| 1 | 1 byte | Reserved (`0`) |
| 2 | 6 bytes | X, Y, Z acceleration as little-endian `int16` in mg |
| 8 | 10 bytes | Reserved (`0`) |
| 18 | 2 bytes | Sequence number: little-endian `uint16` |

When the optional Nicla disconnect test is enabled, it sends one version 4
packet immediately before disconnecting. The ESP32 recognizes this packet and
logs the deliberate test disconnect instead of counting it as malformed data.

## Configuration

Network and MQTT settings are constants near the top of
[`src/main.cpp`](src/main.cpp), including:

- Wi-Fi network list and credentials.
- MQTT host and port.
- MQTT client ID.
- MQTT credentials.
- MQTT topics.

The current firmware contains Wi-Fi credentials directly in the source.
Replace them with your own values before deploying or sharing the project.
The MQTT connection is configured for port `1883` with empty username and
password values.

## MQTT topics

| Topic | Retained | Purpose |
| --- | --- | --- |
| `nicla/01/orientation` | No | `NiclaMain` orientation |
| `nicla/01/boom` | No | `NiclaBoom` orientation |
| `nicla/01/acceleration` | No | `NiclaMain` acceleration |
| `nicla/01/status` | Yes | Gateway and BLE link health |
| `GPS/01/loc` | No | Valid GPS location data |
| `Encoder/01/data` | No | AS5600 wind vane angle |

### Orientation

`nicla/01/orientation` publishes the calculated Euler angles and both
quaternions:

```json
{
  "heading": 123.45,
  "roll": 1.23,
  "pitch": -4.56,
  "qw": 0.99,
  "qx": 0.01,
  "qy": 0.02,
  "qz": 0.03,
  "gw": 0.98,
  "gx": 0.04,
  "gy": 0.05,
  "gz": 0.06,
  "acc": 3,
  "seq": 42,
  "ms": 123456
}
```

`nicla/01/boom` publishes the two quaternions and the packet metadata:

```json
{
  "qw": 0.99,
  "qx": 0.01,
  "qy": 0.02,
  "qz": 0.03,
  "gw": 0.98,
  "gx": 0.04,
  "gy": 0.05,
  "gz": 0.06,
  "acc": 3,
  "seq": 42,
  "ms": 123456
}
```

Orientation and boom messages are rate-limited to a maximum of 20 messages per
second per peer.

### Acceleration

`nicla/01/acceleration` publishes raw accelerometer values in mg and converted
values in g:

```json
{
  "ax": 0,
  "ay": 0,
  "az": 1000,
  "ax_g": 0.0,
  "ay_g": 0.0,
  "az_g": 1.0,
  "seq": 43,
  "ms": 123456
}
```

### Status

The retained status message includes `online`, `wifi_rssi`, and one object for
each BLE peer. Each peer object includes connection state, received packet
rate, sample age, BLE RSSI, invalid packet count, disconnect count, and the
last disconnect reason. The gateway publishes status every two seconds and
uses an MQTT Last Will message of `{"online":false}`.

### GPS

`GPS/01/loc` is published once per second whenever MQTT is connected. The
message is sent even before a GPS fix is available; validity fields indicate
which values are current:

```json
{
  "location_valid": true,
  "latitude": 51.123456,
  "longitude": -0.123456,
  "altitude_valid": true,
  "altitude_m": 10.5,
  "date_valid": true,
  "date": "2026-01-02",
  "time_valid": true,
  "time": "12:34:56.78",
  "satellites_valid": true,
  "satellites": 8,
  "hdop_valid": true,
  "hdop": 1.2
}
```

### Encoder

`Encoder/01/data` publishes every 100 ms while MQTT is connected:

```json
{
  "angle_deg": 12.34,
  "valid": true,
  "raw": 2048,
  "sensor_deg": 180.0,
  "ms": 123456
}
```

`angle_deg` is relative to `bowOffsetDeg`. Set that constant in
[`src/main.cpp`](src/main.cpp) to the sensor reading when the vane points at
the bow.

## Building and uploading

Install PlatformIO and the recommended PlatformIO IDE extension, connect an
ESP32 development board, and run these commands from the repository root:

```text
pio run
pio run --target upload
pio device monitor
```

The serial monitor uses `115200` baud. PlatformIO installs the dependencies
declared in [`platformio.ini`](platformio.ini):

- `PubSubClient`
- `NimBLE-Arduino`
- `TinyGPSPlus`

## Runtime diagnostics

The serial monitor reports:

- Wi-Fi connection attempts, connection changes, and signal strength.
- MQTT connection failures and client state.
- BLE discovery, connection, subscription, and disconnect results.
- Periodic peer status including packet rate, invalid packets, and drops.
- GPS readings once per second, including a waiting-for-fix message until a
  valid location is available.
- GPS publish failures.
