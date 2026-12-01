# Postgres: sailors, boats, sessions and summaries

The Smart Sailing Coach database that runs on each Pi, next to InfluxDB.
InfluxDB keeps the sensor data; Postgres keeps who sailed which boat with
which kit, when, and the summary of each session.

| File | What it is |
| --- | --- |
| `smart_sailing_coach_DB_V2.backup` | The database as made in pgAdmin (pg_dump custom format, made with a Postgres newer than 16: `pg_restore` 16 cannot read it). Restore it in pgAdmin, or with `pg_restore -d smart_sailing_coach` |
| `schema.sql` | The same tables, keys, trigger and view as plain SQL, so the schema can be read and diffed on GitHub. Keep it in step with the backup |
| `seed.sql` | The test rows that are in the backup (two sailors, one boat, one device, one session). Sample data only |
| `sailing_coach_db_flow.json` | Node-RED flow (tab `Sailing_Coach_DB`) that answers the MQTT requests below from Postgres |

## Tables

| Table | Key | Columns | Notes |
| --- | --- | --- | --- |
| `users` | `user_id` (serial) | `full_name`, `email` (unique, required), `role` (`sailor` / `coach` / `admin`), `created_at` | |
| `boats` | `boat_id` (serial) | `boat_name`, `boat_class`, `owner_user_id` → users | |
| `devices` | `device_id` (serial) | `device_name`, `boat_id` → boats, `status` (default `active`), `last_seen` | One sensor kit (Pi + gateway) |
| `sessions` | `session_id` (serial) | `user_id` → users, `boat_id` → boats, `device_id` → devices, `started_at`, `ended_at`, `session_label`, `target_twa_deg`, `twa_tolerance_deg`, `trim_tolerance_deg` | Only one running session (`ended_at` null) per device. `boat_id` cannot be changed once set (trigger) |
| `session_summaries` | `summary_id` (serial) | `session_id` → sessions (delete cascades), `user_id` → users, `recorded_at`, `avg_speed_knots`, `top_speed_knots`, `avg_wind_angle_deg`, `avg_boom_angle_deg`, `avg_heading_deg`, `avg_heel_deg`, `avg_pitch_deg` | One summary per session |

View `searchable_sessions`: every session with its sailor, boat, device and
summary figures, for searching by name, label or date.

Times are `timestamp without time zone`, filled with the database server's
clock (UTC in the Docker container).

## Setup on the Pi

1. Postgres runs in IOTstack as the `postgres` service, with a database
   `smart_sailing_coach` (restore the backup, or `CREATE DATABASE` and run
   `schema.sql`).
2. In Node-RED install `node-red-contrib-postgresql` (0.16.2), then import
   `sailing_coach_db_flow.json`.
3. Open the Postgres config node and enter the database user and password
   (they are not in the flow file). Host `postgres`, port 5432.
4. The flow's MQTT broker node is `rpialana` (host `mosquitto`, port 1883),
   the Pi's own broker.

## MQTT requests (from the original integration guide)

Broker: the Pi's Mosquitto (`mosquitto:1883` inside IOTstack). QoS 0, not
retained. Requests and answers are JSON.

| Request topic | Payload | Answer topic | Answer |
| --- | --- | --- | --- |
| `sailing/users/request` | `{}` | `sailing/users/response` | `[{user_id, full_name}, ...]` by name |
| `sailing/session/start` | `{"user_id":2,"boat_id":2,"device_id":2}` | `sailing/session/start/response` | the new session row (keep its `session_id`), or `{"error":"Device already has an active session"}` |
| `sailing/session/end` | `{"session_id":26116}` | `sailing/session/end/response` | the ended session row, or `{"error":"Session not found or already ended"}` |
| `sailing/session/summary` | `{"session_id":26116,"top_speed_knots":8.5,"avg_speed_knots":5.2,"avg_heading_deg":145,"avg_heel_deg":12.4,"avg_pitch_deg":3.1,"avg_boom_angle_deg":35,"avg_wind_angle_deg":42}` | `sailing/session/summary/response` | the saved summary, or an error if the session is still running or already has one |
| `sailing/session/history/request` | `{}` | `sailing/session/history/response` | every finished session with sailor, boat, device, times and summary, newest first |

The example IDs and figures are test data.

## Still to do (from the guide)

- Work out the seven summary figures automatically at the end of a session.
- Connect it to the main flow's START / STOP and the boat screen.
- Check sensor units and timestamps.
- Decide whether history is filtered by sailor.
- Remove the sample data after testing.
