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
| GPS TX | GPIO 16 (`GPS_RX_PIN`) |
| GPS RX | GPIO 17 (`GPS_TX_PIN`) |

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
| `raw/hull` | No | Hull orientation and compass quaternion |
| `raw/boom` | No | Boom orientation quaternion |
| `raw/accel` | No | Hull acceleration |
| `raw/vane` | No | AS5600 vane reading |
| `raw/gps` | No | Valid GPS fields |
| `gw/status` | Yes | Gateway and BLE link health |

### Hull

`raw/hull` publishes Euler angles and the compass (RV) quaternion:

```json
{
  "heading_deg": 123.45,
  "heel_deg": 1.23,
  "pitch_deg": -4.56,
  "qw": 0.99,
  "qx": 0.01,
  "qy": 0.02,
  "qz": 0.03,
  "cal_acc": 3,
  "seq": 42,
  "uptime_ms": 123456
}
```

### Boom

`raw/boom` publishes the boom RV quaternion and packet metadata:

```json
{
  "qw": 0.99,
  "qx": 0.01,
  "qy": 0.02,
  "qz": 0.03,
  "cal_acc": 3,
  "seq": 42,
  "uptime_ms": 123456
}
```

### Acceleration

`raw/accel` publishes acceleration in g:

```json
{
  "ax_g": 0.0,
  "ay_g": 0.0,
  "az_g": 1.0,
  "seq": 43,
  "uptime_ms": 123456
}
```

### Status

The retained `gw/status` message includes `online`, `fw`, `mac`, `uptime_ms`,
`wifi_rssi_dbm`, and `hull`/`boom` objects. Peer objects include `connected`,
`rate_hz`, `age_ms`, `rssi_dbm`, `bad`, `drops`, `disconnects`, and
`last_reason`. The `boom` object also has `battery_v` (volts, two decimals)
when the NiclaBoom firmware sends its battery voltage and the gateway heard it
in the last two minutes; otherwise the field is left out. The gateway reads the
NiclaBoom battery characteristic (`c9e3d5f2-9abc-4cde-8f01-2b3c4d5e6f70`,
uint16 millivolts) when it connects and then takes its notifications; older
NiclaBoom firmware without it still connects. The gateway publishes status every two seconds and uses an MQTT
Last Will message of `{"online":false}`.

### GPS

`raw/gps` is published once per second whenever MQTT is connected. Fields that
are not valid are omitted:

```json
{
  "fix": true,
  "lat": 51.123456,
  "lon": -0.123456,
  "sog_kn": 4.25,
  "cog_deg": 123.5,
  "sats": 8,
  "hdop": 1.2,
  "utc": "2026-01-02T12:34:56Z",
  "uptime_ms": 123456
}
```

### Vane

`raw/vane` publishes every 100 ms while MQTT is connected:

```json
{
  "valid": true,
  "raw": 2048,
  "sensor_deg": 180.0,
  "uptime_ms": 123456
}
```

When the vane is invalid, only `valid:false` and `uptime_ms` are sent.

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
