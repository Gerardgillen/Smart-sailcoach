# Fleet simulator

Fake boats for testing the coach dashboard (`azure/`). Each fake boat
publishes `sailcoach/<unit>/live`, `status` (retained, with a Last Will) and
`session` (retained), exactly like a Pi running the main flow.

```powershell
python -m pip install -r tools/fleet-sim/requirements.txt
$env:MQTT_HOST = "gerard-mqtt-11377.northeurope.azurecontainer.io"   # the default
$env:MQTT_USERNAME = "..."
$env:MQTT_PASSWORD = "..."
python tools/fleet-sim/fleet_sim.py
```

Optional settings: `UNITS` (default `unit02,unit03,unit04`), `MQTT_PORT`
(1883), `CENTER_LAT` / `CENTER_LON` (Dublin Bay), `FLAKY_UNIT` (the boat that
goes quiet for 25 s every 2 minutes; default the last unit, `""` turns it
off). Ctrl+C marks the fake boats offline. Credentials are only read from the
environment, never from a file in the repo.
