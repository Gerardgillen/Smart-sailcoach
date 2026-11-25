# Grafana on the Pi

`dinghy-session.json` is a Grafana dashboard for one sailing session, read
from the Pi's InfluxDB (`dinghy_raw`, written by the Node-RED `Store (InfluxDB)`
node). Tested on Grafana 13.2.1 with InfluxDB 2.


## What is on it

- **Sessions (last 14 days)**: every session with its start time, length and
  whether it is still running. Click a session ID to open it: the dashboard
  jumps to that session's time range (plus 10 s either side).
- **Session dropdown** at the top: the same list, for switching quickly.
- **Track**: the GPS (or simulator) track on OpenStreetMap, coloured by speed.
  The map tiles load from the internet.
- **Session totals**: distance, average speed and max speed.
- **Speed, heading, heel and pitch, boom angle, wind vane** on one shared time
  axis. Hover any graph and the others show the same moment.
- **Session start / stop** shown as red dashed lines on every graph.
- **Sensor health** (collapsed row): Wi-Fi and BLE signal, sample rates, drops.

## Set up (once per Pi)

1. **Add the data source.** Grafana (`http://<pi>:3000`) > Connections > Data
   sources > Add data source > InfluxDB:
   - Name: `InfluxDB (Flux)`
   - Query language: **Flux**
   - URL: `http://influxdb2:8086` (the container name; Grafana and InfluxDB are
     on the same IOTstack Docker network)
   - Organization: `sailcoach`
   - Token: the read-only `grafana-read` token from InfluxDB. Never commit it.
   - Default bucket: `dinghy_raw`
   - Save & test: it should say the data source is working.
2. **Import the dashboard.** Dashboards > New > Import > Upload dashboard JSON
   file > `grafana/dinghy-session.json`. When it asks for **InfluxDB (Flux)**,
   pick the data source from step 1, then Import.

To update it later, import the new JSON again and choose **Overwrite**.

## If a panel is empty

- No session in the dropdown: no session has been logged in the last 14 days,
  or the token can't read `dinghy_raw`.
- Track empty: no GPS fix and no simulator during that session.
- Wind vane empty: the vane sent no `valid` readings.
