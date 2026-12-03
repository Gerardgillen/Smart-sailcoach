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

The flow expects Node-RED Dashboard 2 (`@flowfuse/node-red-dashboard`),
`node-red-contrib-influxdb` and `node-red-contrib-postgresql` (install all
three in the palette before importing, or the flow will not start). The
required versions are recorded in the flow's `global-config` node.

## Configuration before deployment

Review the broker and InfluxDB configuration nodes after importing. The
canonical flow currently references:

- Local Mosquitto: `mosquitto:1883`
- Azure MQTT host: `gerard-mqtt-11377.northeurope.azurecontainer.io:1883`
  (config node `Azure broker`, see [Azure coach feed](#azure-coach-feed))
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
| `gw/status` | `True boom angle` and `Store (InfluxDB)` (link health) |
| `raw/gps` | `Speed over ground cal`, `GPS to map` and `Store (InfluxDB)` |
| `raw/vane` | `Store (InfluxDB)`, `Fleet feed (Azure)` and `Map sensor data` (wind for the boat screen). All use `angle_deg`, which has the north calibration applied by the gateway |
| `gw/ack` | `Gateway reply to screen` (the gateway's answer to **Set North**, shown on the display) |
| `GPSSimData` | `GPS to map`, `Store (InfluxDB)`, `Fleet feed (Azure)` and `Map sensor data` (simulator; each ignores it while the real GPS has had a fix in the last 10 s) |
| `sailcoach/race/cmd` | `Race control` (race and session commands; also subscribed on the Azure broker) |
| `sailcoach/wind` (Azure, retained) | `Map sensor data`: the wind direction the coach typed in, used by the boat screen while the vane sends nothing |
| `sailcoach/+/request` (Azure) | `Session request`: the coach asking for this boat's sessions (see Azure coach feed) |

`raw/accel` is not used yet.

## Wind vane north calibration

**Set North (0°)** in the boat display's settings sends
`{"cmd":"vane_set_north"}` over `/ws/boat`. The `Gateway commands` function
forwards it to the gateway on `gw/cmd`. The gateway saves its current vane
reading as 0° in flash and replies on `gw/ack`, which `Gateway reply to screen`
passes back to the display. Leave `WIND_OFFSET` in `Map sensor data` at 0; see
the gateway README for the details.

## Boat screen: simulator GPS and typed-in wind

For a demo without a working GPS or wind vane, `Map sensor data` fills in:

- **Speed from the GPS simulator** (`GPSSimData`, `tools/gps-sim`) when the
  real GPS has had no fix for 10 s. The screen's GPS pill then reads
  **GPS SIM** with an amber dot. As soon as the real GPS has a fix again, its
  speed is used and the pill goes back to **GPS**.
- **The wind direction the coach typed in** on the Fleet page (`Wind from`,
  sent retained on `sailcoach/wind` on Azure as `{"dir_deg":225}`, degrees the
  wind comes FROM) when the vane has sent nothing for 5 s. The pill reads
  **WIND SET** with an amber dot, and the wind angle on the screen is worked
  out from it and the boat's compass heading. A working vane always wins.
  **Clear** on the Fleet page removes it.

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

A session and a race are the same thing. START begins the race timer and a
new session with a new session ID, and STOP ends both. Data is only logged to
InfluxDB while a session is running.

- **Boat screen:** the START and HOLD STOP buttons (there is no reset button).
- **Shore / coach:** publish to `sailcoach/race/cmd`
  `{"cmd":"session_start","boat":"all"}` or `{"cmd":"session_stop","boat":"all"}`.
  `boat` can be `all` or one kit's `DEVICE_ID`. An optional `coach_session`
  (for example `"training_20261124"`) is stored with the session so one coach
  session can link several boats. `start` / `stop` work too.
- **Countdown start:** `{"cmd":"countdown","seconds":10,"start_at":<epoch ms>,"boat":"all"}`.
  The race state goes to `countdown`, and at the gun the race and a new
  session start as with START, with `started_at` set to the gun time. The gun
  is checked by `Race control` on the 1 s `fleet tick`. `start_at` is the
  coach's gun time, so all boats start together; it is used only if it is no
  more than `seconds` + 5 s ahead of this Pi's clock, otherwise the Pi counts
  `seconds` from now (up to 600). STOP during a countdown cancels it and no
  session starts. The coach's Fleet page sends these (see `azure/README.md`).
- Pressing START while a session is running is ignored, so the screen and the
  coach can't start two at once.
- **A sailor must be picked first.** START and COUNTDOWN (from the screen or
  the coach) are refused until a sailor is picked on the boat screen; the Pi
  then sends a `start_refused` event (`reason: "no sailor picked"`) to the
  coach instead. See "Sailor" below.
- The session ID is made on the Pi: `<DEVICE_ID>_<YYYYMMDD>_<HHMMSS>` in UTC,
  for example `unit01_20261124_201530`.
- The state is published retained on `sailcoach/<DEVICE_ID>/session`
  (`{state, session_id, device_id, boat_id, started_at, ended_at, by}`), and
  the race state on `sailcoach/<DEVICE_ID>/race/state` now carries `session_id`.
- `Race control` keeps the session in global context (`global.get("session")`)
  so it survives a deploy, and a Node-RED restart when `contextStorage` is set
  to `localfilesystem` in `settings.js`.
- `Race control` output 3 sends a `session_start` / `session_stop` event for
  the InfluxDB Store node (and `countdown` / `countdown_cancel`, which carry no
  session, so they are not written to InfluxDB but do reach the coach).

### Sailor

The **SAILOR** button on the boat screen opens a list of the sailors in the
Pi's Postgres (`users` with role `sailor`; add them on the coach's Sailors
page, which copies them here, see "Sailors from the coach"). The `Sailor`
node answers the screen's `{"cmd":"sailors"}` from Postgres (`Read sailors
(Postgres)`) and keeps the pick (`{"cmd":"set_sailor","user_id","name"}`) in
global `sailor`. It stays picked for the next session until it is changed, and
cannot change during a countdown or race. The screen remembers it too and hands
it back after a Node-RED restart.

`Race control` copies it into the session (`sailor`, `user_id`), so it is saved
with the session in Postgres (`sessions.user_id`), tags the InfluxDB data
(`sailor`), and is sent to the coach in `live` (`sailor`, `sailor_id`; missing
when none is picked).

Set the kit ID once per Pi with the `DEVICE_ID` environment variable on the
Node-RED container (for example `DEVICE_ID=unit01` in
`~/IOTstack/docker-compose.override.yml`). `BOAT_ID` is optional and falls back
to `DEVICE_ID`.

## InfluxDB logging

`Store (InfluxDB)` writes to two buckets, and **only while a session is
running** (see Sessions). A `store tick 0.2 s` inject flushes the averages.

| Bucket | Retention | Written by |
| --- | --- | --- |
| `dinghy_raw` | 14 days | `Store (InfluxDB)` output 1, via the `dinghy_raw` batch node |
| `dinghy_summary` | forever | `Store (InfluxDB)` output 2 (`session_summary`) and the InfluxDB task in `influx/summary_10s.flux` (`summary_10s`) |

Every point is tagged `device_id`, `session_id`, `boat_id` and `sailor` (the
name picked on the boat screen), plus `coach_session` when the coach sent one.

| Measurement | Fields | Rate | Written when |
| --- | --- | --- | --- |
| `attitude` | `heading_deg`, `heel_deg`, `pitch_deg`, `cal_acc` (int) | 5 Hz (mean of each 0.2 s; heading as a circular mean) | hull data is live |
| `boom` | `boom_deg`, `tared` (bool) | 5 Hz | `boomOk` |
| `wind` | `vane_deg` (-180..180, vane angle after the north calibration, circular mean) | 5 Hz | vane `valid` |
| `gps` | `lat`, `lon`, `sog_kn`, `cog_deg`, `sats` (int), `hdop`; tag `source` = `gps` or `sim` | 1 Hz | fix is valid (the simulator only while the real GPS has had no fix for 10 s) |
| `performance` | `speed_kn`, `avg_speed_kn`, `max_speed_kn`, `distance_nm`; tag `source` | 1 Hz | with each `gps` point that has a speed |
| `health` | `wifi_rssi_dbm`, `hull_rssi_dbm`, `boom_rssi_dbm`, `hull_bad`, `boom_bad`, `hull_drops`, `boom_drops` (int), `hull_hz`, `boom_hz` | every 10 s | `gw/status` seen in the last 30 s |
| `event` | `n` (int), `duration_s` (int, on stop); tags `type` = `session_start` / `session_stop`, `by` | when it happens | |
| `session_summary` (summary bucket) | `duration_s`, `distance_nm`, `avg_speed_kn`, `max_speed_kn`, `avg_heel_deg`, `max_heel_deg` | once, at session stop | |
| `summary_10s` (summary bucket) | `speed_kn`, `max_speed_kn`, `heel_deg`, `pitch_deg`, `boom_deg`, `heading_deg` | every 10 s of data | InfluxDB task |

A missing or invalid sensor means no point, never a 0. Integers are sent as
`"12i"` strings so InfluxDB keeps them as integers.

Setup on each Pi (once):

1. In the `Smart_Boat_Influx` config node, set the token to the
   `nodered-dinghy` API token (write on both buckets). Tokens are never
   committed.
2. Add the task: InfluxDB page > Tasks > Create Task > New Task, paste
   `influx/summary_10s.flux`, save.

The old `Nical_01` measurement in `Smart_Boat_Bucket` is no longer written.

## Azure coach feed

`Fleet feed (Azure)` sends a reduced copy of this boat's data to the Azure
Mosquitto, for the coach's Node-RED. Every topic starts with
`sailcoach/<DEVICE_ID>/`, so several boats can share the broker. The raw
10 to 20 Hz topics never leave the boat. The old `Smart_Boat/Data` feed and
its `azure clean up` node are gone.

| Topic | Retained | Rate | Contents |
| --- | --- | --- | --- |
| `sailcoach/<DEVICE_ID>/live` | no | 1 s | `ts`, `device_id`, `boat_id`, `sailor`, `sailor_id` (both missing when no sailor is picked), `session_id` (while running), `session_state`, `lat`, `lon`, `sog_kn`, `cog_deg`, `sats`, `source` (`gps`/`sim`), `heading_deg`, `heel_deg`, `pitch_deg`, `boom_deg`, `vane_deg` (-180..180, mean of the last second) |
| `sailcoach/<DEVICE_ID>/status` | yes | 10 s, and at once when a sensor comes or goes | `online`, `ts`, `gateway_online`, `hull_ok`, `boom_ok`, `vane_ok`, `gps_fix`, `gps_source`, `wifi_rssi_dbm`, `hull_hz`, `boom_hz`, `boom_battery_v`, `session_state` |
| `sailcoach/<DEVICE_ID>/session` | yes | on change, re-sent every 60 s | same as on the Pi broker (see Sessions) |
| `sailcoach/<DEVICE_ID>/race/state` | yes | on change, re-sent every 60 s | same as on the Pi broker |
| `sailcoach/<DEVICE_ID>/users/synced` | yes | when the coach's sailor list arrives | `version`, `count`, `copied`, `clashes`, `max_user_id`, `error` (see "Sailors from the coach") |
| `sailcoach/<DEVICE_ID>/event` | no | when it happens | `type` (`session_start`/`session_stop`/`countdown`/`countdown_cancel`), `by`, `ts`, `session_id`, `duration_s`, `seconds` (countdown) |

A sensor whose data is more than 3 s old is left out of `live` (never sent as
0) and shows as `false` in `status`. `status` is the broker node's Last Will:
if the Pi drops off the network, the broker sets it to `{"online":false}`
within about 45 s.

The coach's commands come in on `sailcoach/race/cmd` on Azure
(`Coach commands (Azure)`) as well as on the Pi broker, with the same JSON as
in Sessions.

Setup on each Pi (once, after importing):

1. Open the `Azure broker` config node, Security tab, and enter the broker's
   username and password. They are not in the flow file, and importing the
   flow can clear them.
2. Make sure `DEVICE_ID` is set on the Node-RED container (see Sessions). The
   broker node uses it for its client ID (`sailcoach-<DEVICE_ID>`) and its
   Last Will topic, so two Pis never knock each other off the broker.

### Sessions in Postgres

`Store (InfluxDB)` output 3 goes to `Sessions to Postgres`: at START it calls
`start_session()` (adds the session, and the device if it is new), and at STOP
`end_session()` (sets `ended_at` and saves the summary: duration, distance,
avg/top speed, avg/max heel, avg pitch, avg heading (circular mean), avg boom
angle and avg wind angle off the bow, both either side). The functions are in
`postgres/schema.sql`, so load that schema first. If Postgres is down the
session still logs to InfluxDB; `Postgres save failed` shows a warning in the
debug panel and that session is missing from the coach's list.

The Postgres config node (`smart_sailing_coach`, host `postgres`) is shared
with `postgres/sailing_coach_db_flow.json`. Enter the database user and
password in it after importing; they are not in the flow file.

### Session requests from the coach (Azure phase 4)

The coach's **Sessions** page asks one boat for its past sessions; the data
stays on the Pi until asked. `Coach requests (Azure)` takes
`sailcoach/<DEVICE_ID>/request`. For the list of sessions, `Session request`
reads Postgres (`Read sessions (Postgres)`, tables `sessions` and
`session_summaries`, see `postgres/README.md`). For one session's charts it
builds a Flux query on `dinghy_summary` that `Read summaries` (an `influxdb in`
node on `Smart_Boat_Influx`) runs. `Session response` answers on
`sailcoach/<DEVICE_ID>/response/<req_id>` (not retained). Set `LIST_FROM =
"influx"` at the top of `Session request` to read the list from InfluxDB's
`session_summary` instead, on a Pi without Postgres.

| Request | Answer |
| --- | --- |
| `{"req_id":"k3x9","type":"sessions","days":365}` | `sessions`: up to 100 finished sessions from Postgres, newest first (`session_id`, `started_at`, `ended_at`, `duration_s`, `distance_nm`, avg/max speed, avg/max heel, avg pitch, avg heading, avg boom, avg wind angle, `boat_id` (the boat's name), `sailor`, `label`), plus `running` if a session is on now |
| `{"req_id":"k3x9","type":"session","session_id":"...","from":<ms>,"to":<ms>}` | `fields` and `points`: that session's `summary_10s` rows (speed, top speed, heel, pitch, boom, heading every 10 s), up to 2000 |
| `{"req_id":"k3x9","type":"users"}` | `users`: every row of Postgres `users` (`user_id`, `full_name`, `email`, `role`, `created_at` in ms), for the coach's **Copy from boat** |

A failed query answers `{"ok":false,"error":"Postgres: ..."}` or
`{"ok":false,"error":"InfluxDB: ..."}`, which the coach page shows. **The InfluxDB token in `Smart_Boat_Influx` needs read access to
`dinghy_summary`**, not only write: in InfluxDB, Load Data > API Tokens, edit
the `nodered-dinghy` token (or make a new one with read and write on both
buckets, and paste it into the config node).

### Sailors from the coach

The coach adds sailors on the Azure **Sailors** page (full name, email, role;
the user ID and date added are made there). The VM sends the whole list,
retained, on `sailcoach/users`. `Sailor list (Azure)` receives it every time
Node-RED connects to Azure, and `Sailors from coach` copies it into Postgres
`users` with one query (`Copy sailors (Postgres)`):

- a new `user_id` is added, with the coach's name, email, role and date added
- a `user_id` already here (same email) gets the coach's name and role
- a sailor whose `user_id` or email is already **someone else** here is not
  copied, and is listed to the coach as a clash (fix it in pgAdmin)
- nothing is deleted, so old sessions keep their sailor
- `users_user_id_seq` is moved past the highest ID, so a sailor still added
  here in pgAdmin does not take a number the coach has given out

The screen's sailor picker reads Postgres each time it opens, so a new sailor
shows the next time SAILOR is pressed. `Sailor copy result` answers on
`sailcoach/<DEVICE_ID>/users/synced` (retained), which the Sailors page shows
per boat. If Postgres was down, `retry every 10 min` copies the last list
again.

To check it: open MQTT Explorer (or `mosquitto_sub -h <azure host> -u <user>
-P <password> -t 'sailcoach/#' -v`) on the Azure broker. `sailcoach/unit01/live`
should arrive every second.

## Calibration

1. Start both Nicla sensors and confirm they are online.
2. Hold the boom on the centreline and select **Tare boom**.
3. Place the boat level and select **Level boat**.
4. Use **Reset** to clear both calibrations.

**Level boat** and **Tare boom** are also in the boat display's settings
sheet (tap twice, like Set North). The screen sends `{"cmd":"level_boat"}` or
`{"cmd":"tare_boom"}` over `/ws/boat`; `Screen calibration` passes it to
`True boom angle` as the same `level_boat` / `tare_boom` topic the dashboard
buttons use. `True boom angle` answers the screen on its second output with
`{"type":"ack","cmd":...,"ok":true|false,"reason":...}`. Both are refused while
a session (race or countdown) is running, and need live sensor data (hull for
Level, hull and boom for Tare).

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

## Boat display kiosk

The boat display (`dashboard/boat/`) runs full-screen in Chromium on the Pi
Touch Display and talks to this flow over `/ws/boat`. `kiosk/install.sh` adds
one line to `~/.config/labwc/autostart` that starts it when the desktop loads:

```text
sleep 5 && /usr/bin/lwrespawn <boat-display folder>/kiosk/start-boat-display.sh &
```

`lwrespawn` reopens Chromium straight away if it closes, so closing the window
on its own does not stop the display. Run these commands on the Pi, in a
terminal or over SSH. They assume the display is in `~/Boat_Display/boat-display`;
change that to where it is on your Pi. If the display does not come up after a
boot, run `bash ~/Boat_Display/boat-display/kiosk/check.sh` and fix anything it
marks PROBLEM.

**Stop it for now** (it comes back at the next reboot). Stop `lwrespawn`
first, or it reopens Chromium:

```bash
pkill -f lwrespawn; pkill -f chromium
```

**Start it again without rebooting** (run the stop command first, so only one
copy runs). From a terminal on the Pi's own desktop:

```bash
nohup /usr/bin/lwrespawn ~/Boat_Display/boat-display/kiosk/start-boat-display.sh >/dev/null 2>&1 &
```

Over SSH, add the screen settings at the start so the window opens on the Pi's
screen:

```bash
WAYLAND_DISPLAY=wayland-0 XDG_RUNTIME_DIR=/run/user/$(id -u) nohup /usr/bin/lwrespawn ~/Boat_Display/boat-display/kiosk/start-boat-display.sh >/dev/null 2>&1 &
```

**Turn off auto start completely** (comments out the line in the autostart
file):

```bash
sed -i '/start-boat-display.sh/s/^/#/' ~/.config/labwc/autostart
```

**Turn auto start back on:**

```bash
sed -i '/start-boat-display.sh/s/^#*//' ~/.config/labwc/autostart
```

**Check whether auto start is on:**

```bash
grep start-boat-display.sh ~/.config/labwc/autostart
```

If the line starts with `#`, auto start is off. If nothing is printed, the
kiosk was never set up.

**Set it up from scratch** (from inside the boat-display folder):

```bash
bash kiosk/install.sh
```

After you turn auto start on or off, or run `install.sh`, reboot for the
change to take effect:

```bash
sudo reboot
```
