# Pi Node-RED roadmap

Four phases, done and tested one at a time. Each phase is a PR you pull,
import into Node-RED on the Pi, and test on the boat before the next one starts.
Naming follows `docs/Dinghy Telemetry Data Organisation Plan.pdf`.

## What the Pi flow looks like today (review of `node-red/Smart_Boat_mainFlow.json`)

Works well and stays as is:

- **True boom angle**: quaternion maths, timestamp pairing of hull and boom,
  tare / level / reset calibration. Solid.
- **Race control + Build screen frame + `/ws/boat`**: the boat screen. You are
  happy with it, so no changes planned.
- **Boat widget** on the `/boat` page (compass, heel, pitch, boom).

Problems found (1 to 4 are fixed in the same PR as phase 1, see below):

1. **The flow in the repo still listens to the old topics.** It subscribes to
   `nicla/01/orientation`, `nicla/01/boom`, `nicla/01/status`, `GPS/01/loc` and
   `Encoder/01/data`. The new gateway firmware publishes `raw/hull`, `raw/boom`,
   `raw/accel`, `raw/vane`, `raw/gps` and `gw/status`. Nothing in this flow
   subscribes to any `raw/*` topic, so either the Pi has a newer flow that was
   never exported, or the dashboard is not getting live data. (Question 1 below.)
2. `True boom angle` checks `topic.endsWith('/orientation')`; `raw/hull` ends in
   `/hull`, and the status object moved from `link.NiclaMain` to `gw/status`
   `hull` / `boom`. `azure clean up` reads `p.link.NiclaMain.*` and will throw
   when `link` is null.
3. `Speed over ground cal` works out speed from positions even though `raw/gps`
   now sends `sog_kn` and `cog_deg` directly.
4. `data clean up` is a broken stub (`angle_deg:"W-angle"`), and `Map sensor data`
   (which feeds the boat screen) looks for wind under names like `wind`/`vane`,
   while `raw/vane` sends `sensor_deg`, so wind would not reach the screen even
   once the topic is rewired.
5. Two Mosquitto config nodes (`mosquitto` and `localhost`) for the same broker.
6. InfluxDB gets every hull sample (10–20 Hz) with the tag `boat=dinghy1` and
   health fields mixed in with attitude; Azure gets the same full-rate stream on
   `Smart_Boat/Data` over plain port 1883.
7. The map lived on its own page (`/Boat Dashboard`, with a space in the URL),
   fed only by the simulator topic `GPSSimData`.

## Phase 1: GPS map (this PR)

- New `GPS to map` function: takes `raw/gps` (real GPS) and `GPSSimData`
  (simulator), drops messages with no fix, keeps a 10-minute trail in context,
  and prefers the real GPS whenever it has had a fix in the last 10 s.
- Hull heading from `True boom angle` is passed in so the boat icon points the
  way the bow points (falls back to GPS course when there is no compass).
- Rebuilt Leaflet widget on the `/boat` page below the boat widget:
  boat-shaped marker, trail, follow / centre / clear-trail buttons, an info line
  (SOG, COG, satellites, HDOP, fix age), a SIM badge, and a grey marker plus
  "No GPS fix" when the fix is lost. The trail comes back after a page reload.
- The old `/Boat Dashboard` page is removed (it only held the map).

Also in this PR (Gerard confirmed the repo flow is the newest):

- Inputs moved to `raw/hull`, `raw/boom`, `gw/status`, `raw/gps`, `raw/vane`.
- `True boom angle` pairs hull and boom on `uptime_ms` and passes `cal_acc`
  to the widget.
- `azure clean up` reads the new `gw/status` fields, no longer crashes before
  the first status message, and leaves out empty fields.
- `Speed over ground cal` uses the GPS `utc` time and `sog_kn`, and now returns
  every fix (before, it only ever sent the first one, so the gauges froze).
- `Map sensor data` takes wind from `raw/vane` `sensor_deg` when valid.
- The broken `data clean up` stub is removed.

## Phase 2: InfluxDB + Grafana on the Pi (done, PRs #2 to #4)

- **Sessions** (`Race control`): a race and a session are the same thing.
  START on the screen or `session_start` from the coach opens a session with a
  new ID `<DEVICE_ID>_<YYYYMMDD>_<HHMMSS>` (UTC); STOP / `session_stop` ends it.
  State is retained on `sailcoach/<DEVICE_ID>/session`. The screen has only
  START and HOLD STOP (no reset, no countdown).
- **`DEVICE_ID`** is set once per Pi as an env var on the Node-RED container
  (`~/IOTstack/docker-compose.override.yml`), e.g. `unit01`.
- **`Store (InfluxDB)`** writes only while a session runs: `attitude`, `boom`,
  `wind` at 5 Hz, `gps` + `performance` at 1 Hz (simulator tagged
  `source=sim`), `health` every 10 s, `event` on start/stop, and one
  `session_summary` at stop. Tags: `device_id`, `session_id`, `boat_id`,
  `sailor` (`unknown` until phase 3). One write request per second.
- **Buckets**: `dinghy_raw` (14 days) and `dinghy_summary` (forever:
  `session_summary` plus `summary_10s` from the task in
  `influx/summary_10s.flux`). The old `Nical_01` writer is gone.
- **Grafana**: `grafana/dinghy-session.json` (on each Pi only), set up as in
  `grafana/README.md`.
- Also fixed on the way: the race/session MQTT nodes used a `localhost`
  broker (never connected inside Docker); the dashboard widget and Azure feed
  are rate-limited to 5 Hz and 1 Hz; `sample_data` no longer sends fake data
  to Azure every 3 s; the GPS simulator no longer floods Mosquitto after the
  Pi's clock jumps (it pinned Node-RED at 100% CPU and dropped the screen).

## Phase 3: data contract with the Postgres side

The goal is that everything Gerard's side writes can be joined to the
teammate's tables by a shared key, without either side depending on the
other's internals.

Proposed contract (to confirm with the teammate):

| Key | Owned by | Format | Where it appears |
| --- | --- | --- | --- |
| `device_id` | Postgres `devices` table (set once per Pi kit) | `unit01` | Influx tag, MQTT cloud topic, Postgres FK |
| `user_id` / `sailor` | Postgres `users` | int id + lowercase username | Influx tag `sailor` (username), session record |
| `boat_id` | Postgres `boats` (hull number, `boat_type`) | `laser_12` | Influx tag, session record |
| `session_id` | Node-RED creates at Start session | `unit01_20261124_1015` | Influx tag, Postgres `sessions` row |

- Node-RED writes a `sessions` row to Postgres on start / end
  (`session_id, device_id, user_id, boat_id, started_at, ended_at, summary`)
  using `node-red-contrib-postgresql`.
- The boat screen login lists users and boats read from Postgres, so names are
  picked, not typed.
- Times are UTC `timestamptz` everywhere.

## Phase 4: the Azure coach side

Planned in six phases in the "Azure coach Node-RED plan" doc (25 Nov 2026).
Topics stay under `sailcoach/` (not the PDF's `fleet/`).

- **Azure phase 1 (done, PR #5): connect the Pi to Azure.** `Fleet feed
  (Azure)` publishes `sailcoach/<DEVICE_ID>/live` (1 Hz), `status` (retained,
  Last Will), `session`, `race/state` and `event` to the Azure broker, and the
  Pi takes `sailcoach/race/cmd` from Azure. `Smart_Boat/Data` is gone. The
  NiclaBoom now sends its battery voltage, which reaches the coach as
  `boom_battery_v`. Details in `node-red/README.md` (Azure coach feed).
- **Azure phase 2 (done, PR #6): live fleet view.** `azure/`: the coach
  Node-RED (npm install on a small VM, login required) with the Fleet page (map
  with every boat and trail, a card per boat, health, events), and
  `tools/fleet-sim` for fake boats 2 to 4. Setup in `azure/README.md`.
- **Azure phase 3 (done, PR #7): start / stop from the coach.** Start
  all / Stop all and per-boat buttons on the Fleet page, with a countdown
  (10 s default, up to 5 min). The Pi's `Race control` handles `countdown`
  and fires the gun itself; the coach sends the gun time so boats start
  together. The fleet simulator obeys the same commands.
- **Azure phase 4 (done in this PR): past sessions on request.** The coach's
  Sessions page asks a boat (`sailcoach/<DEVICE_ID>/request`, answer on
  `.../response/<req_id>`); the Pi reads `session_summary` and `summary_10s`
  from its InfluxDB. Postgres is not used yet. Also added for the prototype
  demo: the coach can type in the wind direction (`sailcoach/wind`, used when
  the vane is down), and the boat screen uses the GPS simulator when the real
  GPS has no fix.
- Azure phase 5 (done): sailors are added in pgAdmin on each Pi and picked on
  the boat screen; no start (screen or coach) until every boat has one; the
  sailor is saved with the session in Postgres and shown on the Fleet and
  Sessions pages.
- Sailors page (done): the coach adds sailors (name, email, role) on the Azure
  Sailors page; the VM keeps the master list and sends it retained on
  `sailcoach/users`; each Pi copies it into its Postgres `users` with the same
  user ID, so the boat's picker shows them.
- Azure phase 6: one broker login per unit, access rules, TLS on 8883.

## Decisions (Gerard, 24 Nov 2026)

1. The repo flow is the newest Pi flow; its topics are now moved to `raw/*`.
2. The Pi (and anything viewing its dashboard) has Wi-Fi with internet at all
   times, so Leaflet and OpenStreetMap tiles load online; no offline tiles.
3. Each Pi reaches Azure over that Wi-Fi and is assumed always connected.
4. `device_id` is fixed per kit and set on the Pi, not on the boat screen.
5. The teammate's Postgres is a rough prototype with basic tables (users,
   device id, boat, session id). There is one Postgres on each Pi.

## Still open

- Exact Postgres table and column names (needed for phase 3).
