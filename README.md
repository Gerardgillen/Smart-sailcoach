# Smart Sailcoach

A telemetry and coaching system for a sailing dinghy. Sensors on the boat measure how the hull heels and pitches, where the boom is, the boat's speed and course, and the apparent wind. A Raspberry Pi on board turns that into live numbers on a touchscreen for the sailor, records each session, and sends a reduced feed to a coach on shore who can watch several boats at once and start races remotely.

![Boat display settings and calibration screen](docs/images/boat-display-settings-calibration.png)

## How it works

```
 On the boat                                                  On shore
 ───────────                                                  ────────
 Hull IMU  (Nicla Sense ME) ─BLE─┐
 Boom IMU  (Nicla Sense ME) ─BLE─┤
 GPS       (UART)  ──────────────┼─► ESP32 gateway ─MQTT─► Raspberry Pi
 Wind vane (AS5600, I2C) ────────┘   (Wi-Fi)                 │
                                                             ├─ Node-RED: attitude, boom angle,
                                                             │  speed, race state, calibration
                                                             ├─ InfluxDB + Grafana (raw and 10 s data)
                                                             ├─ Postgres (sailors, sessions, summaries)
                                                             ├─ 480×800 touchscreen race display
                                                             └─ 1 Hz feed ─MQTT─► Azure broker ─► Coach Node-RED
                                                                                  (fleet map, race start,
                                                                                   sessions, sailors)
```

1. Two Arduino Nicla Sense ME boards (hull and boom) stream orientation quaternions over BLE.
2. The ESP32 gateway collects BLE, GPS and the wind-vane angle and publishes JSON on MQTT (`raw/hull`, `raw/boom`, `raw/accel`, `raw/vane`, `raw/gps`, `gw/status`).
3. Node-RED on the Pi computes heel, pitch, heading, boom angle relative to the hull, speed over ground and race state, writes them to InfluxDB while a session is running, and drives the on-boat display over a WebSocket.
4. A reduced feed goes to an MQTT broker on Azure, where the coach's Node-RED shows the fleet, starts races, and browses past sessions.

## Hardware

| Part | Role |
|---|---|
| ESP32 dev board (`esp32dev`) | BLE central, GPS and wind-vane reader, Wi-Fi/MQTT gateway |
| 2 × Arduino Nicla Sense ME | Hull and boom IMUs (BHY2 sensor fusion), boom unit battery powered |
| GPS module (NMEA, 9600 baud) | Position, speed and course, on ESP32 UART2 (GPIO16/17) |
| AS5600 magnetic encoder | Wind-vane angle, on ESP32 I2C (GPIO21/22), DIR pin to GND |
| Raspberry Pi + Pi Touch Display (480×800 portrait) | Node-RED, Mosquitto, InfluxDB, Grafana, Postgres (IOTstack/Docker) and the kiosk display |
| 3D-printed enclosures | Boom IMU case and wind vane, in `hardware/3d-prints/` (highest `_V` number is the latest) |

## Repository layout

| Folder | What it is |
|---|---|
| `firmware/esp32-gateway` | ESP32 BLE-to-MQTT gateway (PlatformIO). Topic and JSON reference in its README |
| `firmware/nicla-main` | Hull Nicla Sense ME firmware (PlatformIO) |
| `firmware/nicla-boom` | Boom Nicla Sense ME firmware (PlatformIO), README in `readme.mb` |
| `firmware/wind-vane` | AS5600 test and tuning sketches |
| `node-red` | Main Pi flow, `Smart_Boat_mainFlow.json`, and its setup guide. `archive/` is reference only |
| `dashboard/boat` | Touchscreen race display (plain HTML/CSS/JS) and kiosk install scripts |
| `postgres` | Pi database schema, test seed data and a small query flow |
| `grafana`, `influx` | Grafana dashboard and the InfluxDB 10 s summary task |
| `azure` | Coach Node-RED for the Azure VM (fleet, sessions and sailors pages) |
| `tools` | GPS simulator (Docker), fleet simulator and an MQTT connectivity test |
| `shared` | Sample payloads (older topic names) |
| `hardware` | 3D-print STLs and a KiCad PCB project (schematic not started) |
| `docs` | Data organisation plan, roadmap and screenshots |

## Getting started

### 1. Firmware

Install [PlatformIO](https://platformio.org/), then for the gateway:

```bash
cd firmware/esp32-gateway
cp include/secrets.example.h include/secrets.h   # then fill in your Wi-Fi networks
# set MQTT_HOST near the top of src/main.cpp to your Pi's IP address
pio run -t upload
pio device monitor -b 115200
```

Flash `firmware/nicla-main` and `firmware/nicla-boom` the same way (`pio run -t upload`). The Niclas may need to be put into bootloader mode (reset procedure) before an upload starts.

### 2. Raspberry Pi

The Pi runs [IOTstack](https://sensorsiot.github.io/IOTstack/) with Mosquitto, Node-RED, InfluxDB 2, Grafana and Postgres. Then:

- **Node-RED**: install `@flowfuse/node-red-dashboard`, `node-red-contrib-influxdb` and `node-red-contrib-postgresql`, import `node-red/Smart_Boat_mainFlow.json`, and enter the InfluxDB token, Postgres login and Azure broker login in their config nodes. See [`node-red/README.md`](node-red/README.md).
- **InfluxDB**: create buckets `dinghy_raw` and `dinghy_summary` and add the task in `influx/summary_10s.flux`.
- **Postgres**: load `postgres/schema.sql` (and `seed.sql` for test data). See [`postgres/README.md`](postgres/README.md).
- **Grafana**: import `grafana/dinghy-session.json`. See [`grafana/README.md`](grafana/README.md).
- **Display**: `bash dashboard/boat/kiosk/install.sh && sudo reboot`. See [`dashboard/boat/README.md`](dashboard/boat/README.md).

The Pi's local Mosquitto has no login and is meant for a private on-boat network only.

### 3. Coach server (optional)

The coach's Node-RED runs on an Azure VM and talks to the boats through an MQTT broker that needs a username and password. Setup is in [`azure/README.md`](azure/README.md).

### Testing without hardware

- `tools/gps-sim`: publishes a fake GPS track (`docker compose up -d --build`).
- `tools/fleet-sim`: publishes several fake boats to the coach broker.
- `dashboard/boat/display/config.js`: set `demo: true` to run the display on its own in a browser at 480×800.

## Secrets

No credentials are stored in this repository. Wi-Fi networks go in the git-ignored `firmware/esp32-gateway/include/secrets.h` (copy `secrets.example.h`). Node-RED keeps tokens and passwords in its own encrypted credentials file, which is not exported with the flows. The coach server reads its logins from `~/.node-red/coach.env` on the VM (see `azure/node-red/coach.env.example`). Wi-Fi passwords from the original per-component repositories were replaced with `REDACTED_WIFI_PASSWORD` when they were merged into this one.

## Generated files

`dashboard/boat/node-red/*.json` and `azure/node-red/coach-flow.json` are generated. Edit the source and rebuild:

```bash
cd dashboard/boat && node tools/build-flows.js   # boat display flows
node azure/tools/build-coach-flow.js             # coach flow, from azure/node-red/src/
```

## License

[MIT](LICENSE). The Barlow fonts in `dashboard/boat/display/fonts/` are under the [SIL Open Font License](dashboard/boat/display/fonts/OFL.txt).
