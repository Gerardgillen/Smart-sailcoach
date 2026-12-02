# Postgres: sailors, boats, sessions and summaries

The Smart Sailing Coach database that runs on each Pi, next to InfluxDB.
InfluxDB keeps the sensor data; Postgres keeps who sailed which boat with
which kit, when, and the summary of each session. The coach's Sessions page
gets its list of sessions from here.

| File | What it is |
| --- | --- |
| `schema.sql` | **The database (version 3).** Tables, keys, trigger, view and the two functions the main flow calls. Run it in an empty `smart_sailing_coach` database |
| `seed.sql` | Test rows (two sailors, one boat, device `unit01`, one finished session). Sample data only |
| `sailing_coach_db_flow.json` | Node-RED flow (tab `Sailing_Coach_DB`) that answers the MQTT requests below |
| `smart_sailing_coach_DB_V2.backup` | The first version, made in pgAdmin (numbered IDs). Kept for reference: do not restore it, use `schema.sql` |

## Tables

| Table | Key | Columns | Notes |
| --- | --- | --- | --- |
| `users` | `user_id` (serial) | `full_name`, `email` (unique, required), `role` (`sailor` / `coach` / `admin`), `created_at` | Users with role `sailor` are listed on the boat screen's sailor picker. Add sailors on the coach's Sailors page (Azure): the main flow copies them in with the same `user_id` (see "Sailors from the coach" in `node-red/README.md`) |
| `boats` | `boat_id` (serial) | `boat_name`, `boat_class`, `owner_user_id` → users | |
| `devices` | `device_id` (text, e.g. `unit01`) | `device_name`, `boat_id` → boats, `status` (default `active`), `last_seen` | One sensor kit (Pi + gateway). The ID is the kit's `DEVICE_ID`. Added automatically the first time the kit starts a session; set its `boat_id` in pgAdmin |
| `sessions` | `session_id` (text, e.g. `unit01_20261201_101500`) | `user_id` → users (the sailor picked on the boat screen), `boat_id` → boats, `device_id` → devices, `started_at`, `ended_at`, `session_label`, `target_twa_deg`, `twa_tolerance_deg`, `trim_tolerance_deg` | The same ID tags the session's data in InfluxDB. Only one running session (`ended_at` empty) per device. `boat_id` cannot be changed once set (trigger) |
| `session_summaries` | `summary_id` (serial) | `session_id` → sessions (delete cascades), `user_id`, `recorded_at`, `duration_s`, `distance_nm`, `avg_speed_knots`, `top_speed_knots`, `avg_heel_deg`, `max_heel_deg`, `avg_pitch_deg`, `avg_heading_deg`, `avg_boom_angle_deg`, `avg_wind_angle_deg` | One summary per session |

View `searchable_sessions`: every session with its sailor, boat, device and
summary figures, for searching by name, label or date.

All times are UTC (`timestamp without time zone`).

### How sessions get in

The main flow (`node-red/Smart_Boat_mainFlow.json`, node `Store (InfluxDB)`
→ `Sessions to Postgres`) calls two functions from `schema.sql`:

- **START**: `start_session(session_id, device_id, user_id, started_ms)` adds
  the device if it is new, closes any session the device left open (power
  cut), and adds the session with the device's boat.
- **STOP**: `end_session(...)` sets `ended_at` and saves the summary the flow
  worked out over the session: duration, distance, average and top speed,
  average and max heel, average pitch, average heading (circular mean, so 350°
  and 10° average to 0°), and average boom angle and wind angle off the bow
  (either side, so tacks don't cancel out).

Both are safe to call twice, and STOP still saves the session if START never
reached the database. If Postgres is down, the session still logs to
InfluxDB and Node-RED shows a warning.

### Changes from V2

- `devices.device_id` and `sessions.session_id` are text (`unit01`,
  `unit01_20261201_101500`) instead of numbers, so they match the kit's
  `DEVICE_ID` and the main flow's session ID.
- `sessions.user_id` and `session_summaries.user_id` may be empty until there
  is a way to pick the sailor.
- `session_summaries` has `duration_s`, `distance_nm` and `max_heel_deg`, the
  figures the coach page shows.
- `searchable_sessions` uses LEFT JOINs, so sessions with no sailor still show.
- `start_session()` and `end_session()` are new.

## Setup on the Pi (pgAdmin)

1. Postgres runs in IOTstack as the `postgres` service. Its user and password
   are in `~/IOTstack/docker-compose.yml` (or `.env`).
2. In pgAdmin, register the server (host `postgres` if pgAdmin runs in
   IOTstack, otherwise the Pi's IP; port 5432) and create the database
   `smart_sailing_coach`. If the V2 database is already there, delete it
   (right-click > Delete) and create it again, empty.
3. Open the Query Tool on `smart_sailing_coach`, open `schema.sql`, run it
   (F5). Then `seed.sql` if you want the test rows.
4. In Node-RED install `node-red-contrib-postgresql` (0.16.2) from the
   palette, then import `node-red/Smart_Boat_mainFlow.json` and, if you want
   the requests below, `sailing_coach_db_flow.json`. Both use the same
   Postgres config node (`smart_sailing_coach`, host `postgres`, port 5432) and
   the Pi broker node (`Mosquitto (RPi)`); if import says they already exist,
   keep the existing ones.
5. Open the Postgres config node, enter the database user and password (they
   are not in the flow files), Deploy.
6. Press START and STOP on the boat screen, then check pgAdmin: the session
   should be in `sessions` and its summary in `session_summaries`.

## MQTT requests (`sailing_coach_db_flow.json`)

Broker: the Pi's Mosquitto (`mosquitto:1883`). Not retained. Send a `req_id`
to get the answer on its own topic.

| Request topic | Payload | Answer topic | Answer |
| --- | --- | --- | --- |
| `sailcoach/db/users/request` | `{"req_id":"a1"}` | `sailcoach/db/users/response/a1` | `{req_id, ok, type, rows:[{user_id, full_name, role}]}` by name |
| `sailcoach/db/history/request` | `{"req_id":"a1","device_id":"unit01","user_id":2,"days":90}` (filters optional) | `sailcoach/db/history/response/a1` | `{req_id, ok, type, rows:[...]}`: finished sessions with sailor, boat, device, times and summary, newest first, up to 200 |

If the database fails, the answer is `{"ok":false,"error":"..."}`. Sessions
and summaries are not written over MQTT any more: the main flow writes them
at START and STOP.

The coach's session list goes a different way: Azure asks the Pi on
`sailcoach/<DEVICE_ID>/request` and the main flow reads these tables (see
"Session requests from the coach" in `node-red/README.md`).

## Still to do

- Pick the boat for a device from the screen (for now set `devices.boat_id` in pgAdmin).
- Remove the sample data after testing.
