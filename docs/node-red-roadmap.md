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
   `hull` / `boom`. `influx clean up` reads `p.link.NiclaMain.*` and will throw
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
- `influx clean up` reads the new `gw/status` fields, no longer crashes before
  the first status message, and leaves out empty fields.
- `Speed over ground cal` uses the GPS `utc` time and `sog_kn`, and now returns
  every fix (before, it only ever sent the first one, so the gauges froze).
- `Map sensor data` takes wind from `raw/vane` `sensor_deg` when valid.
- The broken `data clean up` stub is removed.

## Phase 2: InfluxDB + Grafana on the Pi

- Fix ingest so every `raw/*` topic feeds the processing nodes (if not already
  done on the Pi).
- One `Store` function that writes separate measurements (`attitude`, `boom`,
  `wind`, `gps`, `performance`, `health`, `event`) downsampled to 2–5 Hz,
  never writing 0 for missing data.
- Tags on every point: `device_id`, `boat_id`, `sailor`, `session_id`.
- Bucket `dinghy_raw` (30–90 days) plus an InfluxDB task for `dinghy_summary`.
- A provisioned Grafana dashboard JSON in the repo: session picker, track map,
  speed / heading / heel / boom on one time axis, race events as annotations.
- Docker compose snippet for IOTstack (InfluxDB 2 + Grafana) if not running yet.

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

## Phase 4: what the Azure coach Node-RED needs from each boat

- Each Pi publishes to the cloud broker on `fleet/<device_id>/...`:
  `live` (1 Hz reduced state with boat_id, sailor, lat/lon, sog, heading, heel,
  boom, awa), `status` (retained, Last Will), `session` (retained), `event`.
- Coach sends `fleet/all/cmd` (race start, wind direction, sailor list) and
  `fleet/<device_id>/cmd` / `request`; the Pi answers on
  `fleet/<device_id>/response/<req_id>`.
- One broker login per unit, TLS on 8883, ACL so each unit only sees its own
  `fleet/<device_id>/#`.
- The coach map reuses the phase 1 widget, one marker per `device_id`.

## Open questions

1. Is the flow running on the Pi newer than `node-red/Smart_Boat_mainFlow.json`
   (already listening to `raw/*`)? If so, please export it so we work from it.
2. Will the Pi (or the phone/tablet viewing the dashboard) have internet on the
   water? Without it the map tiles and Leaflet CDN won't load, and we'd cache
   tiles for your sailing area on the Pi.
3. How does each Pi reach Azure: 4G dongle, club Wi-Fi, or phone hotspot?
4. Device ID scheme: one fixed `device_id` per Pi kit (e.g. `unit01`) set as an
   environment variable on the Pi, and `boat_id` chosen on the screen?
5. Postgres: does the teammate have a schema yet (tables, column names)? Is it
   one Postgres per Pi, or one in Azure synced down?
6. Fields to log: is section 5 of the PDF the list you want, at 2–5 Hz?
7. Grafana: on each Pi only, or also in Azure for comparing boats?
