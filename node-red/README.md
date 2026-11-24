# Smart Boat Node-RED flows

This repository contains the Smart Boat Node-RED configuration for boat
attitude, boom angle, GPS/map data, speed, race state, MQTT, and InfluxDB.

## Canonical flow

Import [Smart_Boat_mainFlow.json](./Smart_Boat_mainFlow.json) into Node-RED.
It is the complete export and includes:

- NiclaMain and NiclaBoom quaternion processing
- Timestamp matching between the boat and boom sensors
- Boat attitude and calibrated boom-angle dashboard
- GPS map and speed widgets
- MQTT and WebSocket inputs/outputs
- InfluxDB output and race-state processing

The flow expects Node-RED Dashboard 2 (`@flowfuse/node-red-dashboard`) and
`node-red-contrib-influxdb`. The required versions are recorded in the
flow's `global-config` node.

## Configuration before deployment

Review the broker and InfluxDB configuration nodes after importing. The
canonical flow currently references:

- Local Mosquitto: `mosquitto:1883`
- Azure MQTT host: `gerard-mqtt-11377.northeurope.azurecontainer.io:1883`
- InfluxDB: `http://influxdb2:8086`
- WebSocket path: `/ws/boat`

Credentials are not included in this backup. Configure authentication in
Node-RED rather than committing credentials or tokens to GitHub.

## MQTT inputs

The flow listens to the ESP32 gateway's topics on the Pi's Mosquitto:

| Topic | Used by |
| --- | --- |
| `raw/hull` | `True boom angle` (hull quaternion, `cal_acc`, `uptime_ms`) |
| `raw/boom` | `True boom angle` (boom quaternion) |
| `gw/status` | `True boom angle` (link health, passed on to InfluxDB) |
| `raw/gps` | `Speed over ground cal` and `GPS to map` |
| `raw/vane` | `Map sensor data` (wind for the boat screen; set the bow offset in `WIND_OFFSET`) |
| `GPSSimData` | `GPS to map` (simulator) |
| `sailcoach/race/cmd` | `Race control` (race and session commands) |

`raw/accel` is not used yet.

## GPS map

The map is on the **Boat attitude** page (`/dashboard/boat`), below the boat
widget. The `GPS to map` function feeds it from:

- `raw/gps` (the ESP32 gateway), and
- `GPSSimData` (the simulator in `tools/gps-sim`). Simulator data is ignored
  while the real GPS has had a fix in the last 10 s, and the marker is orange
  with a **SIM** badge when it is simulated.

The boat icon points along the hull compass heading from `True boom angle`,
or along the GPS course if there is no compass data. Node-RED keeps the last
10 minutes of track, so the trail comes back after a page reload. **Follow**
keeps the boat centred (dragging the map turns it off), **Centre** jumps to the
boat once, and **Clear trail** clears the track for every viewer. When the fix
is lost the marker turns grey and the line under the map says how long ago the
last fix was.

Leaflet and the OpenStreetMap tiles load from the internet, so the device
viewing the dashboard needs internet access for the map to draw.

## Sessions

Data is only logged to InfluxDB while a session is running. `Race control`
owns the session and keeps it in global context (`global.get("session")`),
so it survives a deploy, and a Node-RED restart too when `contextStorage` is
set to `localfilesystem` in `settings.js`.

- **Start:** `session_start`, or a race START or countdown when no session is running.
- **Stop:** `session_stop`, or RESET. A race STOP does not end the session,
  so one session can hold several races.
- Commands come from the boat screen (`/ws/boat`) or from shore on
  `sailcoach/race/cmd`, for example
  `{"cmd":"session_start","boat":"all","coach_session":"training_20261124"}`.
  `boat` can be `all`, the kit's `DEVICE_ID` or its `BOAT_ID`. `coach_session` is optional
  and lets one coach session link several boats.
- The session ID is made on the Pi: `<DEVICE_ID>_<YYYYMMDD>_<HHMM>` in UTC,
  for example `unit01_20261124_1015`.
- The state is published retained on `sailcoach/<DEVICE_ID>/session`:
  `{state, session_id, device_id, boat_id, started_at, ended_at, by, races}`.
- `Race control` output 3 sends one message per event (`session_start`,
  `session_stop`, `race_start`, `race_stop`) for the InfluxDB Store node.

Set the kit ID once per Pi with the `DEVICE_ID` environment variable on the
Node-RED container (for example `DEVICE_ID=unit01` in
`~/IOTstack/docker-compose.override.yml`). `BOAT_ID` is optional and falls back to
`DEVICE_ID`, so the race state topic becomes `sailcoach/unit01/race/state`.

## Calibration

1. Start both Nicla sensors and confirm they are online.
2. Hold the boom on the centreline and select **Tare boom**.
3. Place the boat level and select **Level boat**.
4. Use **Reset** to clear both calibrations.

The boom angle is only reported as live when a recent boom sample can be
paired with the boat sample. The dashboard retains the last valid boom angle
for display when the boom sensor goes offline.

## Repository layout

```text
Smart_Boat_mainFlow.json   # Canonical importable Node-RED flow
archive/                    # Older flow exports and historical source copies
README.md                   # Project and deployment notes
.gitignore                 # Local Node-RED state and credential exclusions
```

The old browser-capture HTML and its downloaded Node-RED editor assets were
removed because they are generated snapshots, not source needed to restore
the flow. The older source exports remain in `archive/` for reference.

## Backup workflow

Create a private GitHub repository, then from this directory run:

```powershell
git init
git add .
git commit -m "Back up Smart Boat Node-RED flows"
git branch -M main
git remote add origin https://github.com/<your-user>/<your-private-repo>.git
git push -u origin main
```

Use a GitHub token or SSH authentication when prompted. Do not put the token
in the remote URL or in a committed file.

## Exit Kisok mode for baot display

The on boat dashboard is websocket running in kisok mode on launch
To close temp

```bash
pkill -f lwrespawn
pkill chromium
```
Turn it off for good
```bash
sed -i '/start-boat-display.sh/s/^/#/' ~/.config/labwc/autostart
sudo reboot
```
Turn it back on later
```bash
sed -i '/start-boat-display.sh/s/^#//' ~/.config/labwc/autostart
sudo reboot
````

For quck test lunach one time
```bash
~/boat-display/kiosk/start-boat-display.sh &
```

