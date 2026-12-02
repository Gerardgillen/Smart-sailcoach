# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

Layout: `firmware/` (esp32-gateway, nicla-main, nicla-boom, wind-vane), `node-red/`, `grafana/`, `influx/`, `dashboard/boat/`, `postgres/` (Pi database: sailors, boats, sessions, summaries), `azure/` (coach Node-RED for the Azure VM), `tools/` (gps-sim, fleet-sim, azure-mqtt-test), `shared/` (sample payloads), `hardware/` (3D prints, KiCad), `docs/`.

## What this is

A telemetry system for a sailing dinghy: on-boat sensors (hull IMU, boom IMU, GPS, AS5600 wind-vane encoder) feed an ESP32 gateway, which publishes over MQTT to Node-RED on a Raspberry Pi. Node-RED computes boat attitude / boom angle / speed / race state, writes to InfluxDB, forwards to an Azure MQTT broker, and drives a touchscreen race display. It is a monorepo with no single build; each folder under `firmware/` is its own PlatformIO project.

## Current vs. historical code

- **`firmware/` is the active firmware** (gateway, both Niclas, wind vane). Older experiments (UART links, the I2C NICLAMain design, LoRa peer-to-peer, IMU tests) are not in this repo; they live in archived GitHub repos and in `sensorCode/` on Gerard's PC. Check with the user before reviving any of them.
- **`node-red/Smart_Boat_mainFlow.json` is the canonical Node-RED flow.** `archive/` is reference only.
- In projects that contain both a `.ino` and `src/main.cpp`, PlatformIO builds `src/`; the `.ino` is an older standalone sketch.

## Active data path (firmware + main flow)

```
NiclaMain (hull, Nicla Sense ME) ─BLE─┐
NiclaBoom (boom, Nicla Sense ME) ─BLE─┼─► ESP32 gateway (firmware/esp32-gateway) ─MQTT─► Node-RED ─► InfluxDB / Azure MQTT / /ws/boat display
GPS (UART2, GPIO16/17, 9600) ─────────┤
AS5600 wind vane (I2C, GPIO21/22) ────┘
```

- **BLE packets are 20 bytes and the formats differ between the two Niclas.**
  - NiclaMain (`firmware/nicla-main/`): byte 0 is the version. v2 = orientation (RV + GRV quaternions as 8× int16 scaled by 16384, accuracy byte, uint16 seq). v3 = acceleration in mg. v4 = deliberate disconnect-test marker. Alternates v2/v3 at 10 Hz each.
  - NiclaBoom (`firmware/nicla-boom/`): v2 = RV + GRV quaternions as 8× int16 scaled by 16384, accuracy byte, uint16 seq, at 20 Hz. A second characteristic (`c9e3d5f2-...`) carries the battery voltage as uint16 millivolts every 30 s; the gateway adds it to `gw/status` as `boom.battery_v`. Its README file is named `readme.mb`.
  - Service/characteristic UUIDs must match between each Nicla's `src/main.cpp` and the gateway's `src/main.cpp`. Changing a packet layout means updating the Nicla firmware, the gateway parser, and (if fields change) the Node-RED function nodes together.
- Both Niclas start BHY2 in `NICLA_STANDALONE` mode on purpose, so the library does not start its own BLE service that would conflict.
- **Gateway MQTT topics**: `raw/hull`, `raw/boom`, `raw/accel`, `raw/vane`, `raw/gps`, and `gw/status` (retained). The topic table and JSON shapes are in `firmware/esp32-gateway/README.md`; sample payloads are in `shared/data_stuct.txt` and `shared/raw data.txt` (these samples predate the topic rename). Check which topics the Node-RED flow subscribes to before relying on either.
- Wi-Fi list, MQTT host and credentials, topics, and the vane `bowOffsetDeg` are constants at the top of `firmware/esp32-gateway/src/main.cpp (Wi-Fi networks are in the git-ignored `include/secrets.h`; copy `secrets.example.h`)`. The gateway tries each Wi-Fi network in turn. Wi-Fi modem sleep stays on deliberately because Wi-Fi and BLE share the radio, and BLE scan and connect are deliberately kept separate.
- **Node-RED main flow** subscribes to the topics above plus `GPSSimData` (the simulator), matches boat and boom samples by timestamp to compute boom angle relative to the hull, handles calibration (Tare boom / Level boat / Reset), writes to InfluxDB (`http://influxdb2:8086`, buckets `dinghy_raw` / `dinghy_summary`, only while a session runs; see the InfluxDB logging section of `node-red/README.md`), sends a reduced 1 Hz feed to the Azure broker on `sailcoach/<DEVICE_ID>/live|status|session|race/state|event` (`Fleet feed (Azure)`; see the Azure coach feed section of `node-red/README.md`), takes coach commands from Azure on `sailcoach/race/cmd` (and the coach's typed-in wind on `sailcoach/wind`), refuses START/countdown until a sailor is picked on the boat screen (`Sailor` node, list from Postgres `users`), copies the coach's sailor list (retained `sailcoach/users`, made on the Azure Sailors page) into Postgres `users` with the same user_id, saves each session (with its sailor) and its summary to Postgres at START/STOP, answers the coach's session requests on `sailcoach/<DEVICE_ID>/request` (session list from Postgres, 10 s charts from InfluxDB), and serves the display WebSocket at `/ws/boat`. It needs `@flowfuse/node-red-dashboard` (Dashboard 2), `node-red-contrib-influxdb` and `node-red-contrib-postgresql`. The Pi runs IOTstack/Docker, so the broker host is `mosquitto`, not `localhost`.

## Boat display (`dashboard/boat/`)

A 480×800 portrait kiosk page (plain HTML/CSS/JS, no build step, offline fonts) for the Pi Touch Display. It receives `{"type":"frame",...}` messages from Node-RED twice a second over `/ws/boat` and sends START/STOP back (a race and a session are one: START opens a new session, STOP ends it). Race commands also arrive from shore on MQTT `sailcoach/race/cmd`, and state is published retained on `sailcoach/<DEVICE_ID>/race/state`. Node-RED owns the race state, and the screen only displays it.

- **The `node-red/*.json` flows are generated.** Edit the function source in `tools/build-flows.js`, then regenerate:
  ```bash
  cd dashboard/boat && node tools/build-flows.js
  ```
- Display settings are in `display/config.js` (`demo`, `wsUrl`, `theme`, `staleAfter`, `noGoHalfAngle`).
- To test without hardware, open `display/index.html` at 480×800 and either turn on demo mode, add `?ws=ws://<pi-ip>:1880/ws/boat`, or run `node tools/sim.js` (needs the `mqtt` npm package and a broker on localhost:1883) to publish fake telemetry on `sailcoach/boat1/telemetry`.
- Pi install: `bash <boat-display folder>/kiosk/install.sh && sudo reboot` (on Gerard's Pi the folder is `~/Boat_Display/boat-display`). If it does not start at boot, `kiosk/check.sh` says why.
- The standalone display flow uses `sailcoach/...` topics, while the gateway publishes `nicla/01/...`. The race-display nodes are also merged into the main flow. Check which flow is meant before you change topic mappings.

## Commands

Firmware (run inside the specific project folder, e.g. `firmware/esp32-gateway`):
```bash
pio run                      # build
pio run -t upload            # flash
pio device monitor -b 115200 # all boards use 115200 baud
```
Nicla boards may need bootloader mode (reset procedure) before an upload will start.

The firmware in this repo has no unit tests.

GPS simulator (`tools/gps-sim`, Python + paho-mqtt, configured via env vars in `docker-compose.yml`, publishes to `GPSSimData`):
```bash
docker compose up -d --build
```

## Other folders

- `azure/`: the coach's Node-RED for the Azure VM (Node-RED installed with npm, not Docker; run with `--settings azure/node-red/settings.js`, as a systemd service; Dashboard 2 pages `/dashboard/fleet`, `/dashboard/sessions` and `/dashboard/sailors`; the Sailors page keeps the master sailor list in the `file` context store). `azure/node-red/coach-flow.json` is generated: edit `azure/node-red/src/`, then `node azure/tools/build-coach-flow.js`. Logins come from `~/.node-red/coach.env` on the VM, never the repo. `tools/fleet-sim` publishes fake boats to the same topics for testing. Setup in `azure/README.md`.
- `postgres/`: the Pi's Postgres database (pgAdmin backup, readable `schema.sql`, test `seed.sql`) and a separate Node-RED flow, `sailing_coach_db_flow.json`, that answers `sailcoach/db/users|history` MQTT requests from it. Session IDs (`unit01_YYYYMMDD_HHMMSS`) and device IDs (`unit01`) are text and match InfluxDB's tags. The main flow writes sessions and summaries through `start_session()` / `end_session()` in `schema.sql`. See `postgres/README.md`.
- `grafana/`: the per-Pi Grafana dashboard JSON and setup notes. `influx/`: the InfluxDB task that builds `summary_10s`.

- `hardware/3d-prints/`: STL enclosures for the boom IMU and the wind vane. The highest `_V` number is the latest.
- `hardware/pcb/`: KiCad project; the schematic is currently empty.
- Credentials never go in the repo: Wi-Fi passwords are in the gateway's git-ignored `include/secrets.h`, and the Azure key stays in `KEY_API.txt` outside the repo (also git-ignored). Don't copy them into docs, flows, or commits. Node-RED flow exports intentionally contain no credentials.
