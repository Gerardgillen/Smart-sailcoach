# Smart-sailcoach

Telemetry for a sailing dinghy. Hull and boom IMUs (Nicla Sense ME), GPS and an AS5600 wind vane feed an ESP32 gateway, which publishes over MQTT to Node-RED on a Raspberry Pi. Node-RED computes attitude, boom angle, speed and race state, stores it in InfluxDB, forwards it to Azure, and drives the on-boat touchscreen display.

| Folder | What it is | Came from |
|---|---|---|
| `firmware/esp32-gateway` | ESP32 BLE-to-MQTT gateway (GPS, wind vane, Wi-Fi) | `ESP32-BLE` repo |
| `firmware/nicla-main` | Hull Nicla Sense ME | `Nicla-BLE` repo |
| `firmware/nicla-boom` | Boom Nicla Sense ME | `Nicla-BLE---Boom` repo |
| `firmware/wind-vane` | Standalone AS5600 encoder sketch | local only |
| `node-red` | Main Node-RED flow (`Smart_Boat_mainFlow.json`) | `Node-Red-code` repo |
| `dashboard/boat` | 480×800 kiosk race display for the Pi | `boat-display` repo |
| `tools/gps-sim` | GPS simulator (Docker) | `Sim_GPS` repo |
| `tools/azure-mqtt-test` | Azure MQTT broker test script | local only |
| `shared` | Sample MQTT payloads | local only |
| `hardware` | 3D-print STLs and the KiCad PCB | local only |
| `docs` | Telemetry data organisation plan | local only |

Each imported folder keeps its full commit history (`git log -- firmware/nicla-main`).

## Secrets

Before building the gateway, copy `firmware/esp32-gateway/include/secrets.example.h` to `secrets.h` in the same folder and fill in your Wi-Fi networks. `secrets.h`, `.env` and `KEY_API.txt` are git-ignored. Wi-Fi passwords that were in the old repos' history were replaced with `REDACTED_WIFI_PASSWORD` during the import.

## Building firmware

```bash
cd firmware/esp32-gateway   # or nicla-main / nicla-boom
pio run                     # build
pio run -t upload           # flash
pio device monitor -b 115200
```
