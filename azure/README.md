# Coach Node-RED on Azure

The coach's dashboard. It runs Node-RED on a small Azure VM, reads every boat
from the Azure Mosquitto (`sailcoach/+/...`), and shows the fleet live. It
stores nothing of its own: each boat's Pi stays the master copy of its data.

This is Azure phase 2 (live fleet view). Race control, session requests and
sailor lists come in later phases.

```
Pi (unit01..04) ──MQTT──► Azure Mosquitto (container) ◄──MQTT── Coach Node-RED (this VM) ──► coach's laptop
                 sailcoach/<unit>/live|status|session|event         /dashboard/fleet
```

## What is here

| Path | What it is |
| --- | --- |
| `node-red/coach-flow.json` | The flow to import. **Generated**: edit `node-red/src/`, then run `node azure/tools/build-coach-flow.js` |
| `node-red/src/fleet-state.js` | `Fleet state` function: keeps the latest live, status, session and trail per boat |
| `node-red/src/fleet-page.vue` | `Fleet page` template: the map, the boat cards and the event list |
| `node-red/settings.js` | Node-RED settings: logins from environment variables, refuses to start without one |
| `Dockerfile`, `docker-compose.yml`, `.env.example` | Runs it on the VM |
| `../tools/fleet-sim/` | Fake boats `unit02` to `unit04`, for testing with one real Pi |

## The Fleet page

`http://<vm>:1880/dashboard/fleet`

- **Map**: every boat as a boat-shaped marker pointing along its compass
  heading, with its unit name and a 10-minute trail in its own colour.
  Lost or offline boats turn grey. **Fit all boats** zooms to the fleet,
  **Clear trails** clears every trail.
- **A card per boat** (same colour as its marker): sailor and boat, speed,
  heading, heel, boom, wind vane, the session (running with its timer, or
  stopped), sensor health (gateway, hull, boom, vane, GPS), boom battery and
  data age.
- **Link pill**: **Live** (data under 3 s old), **Late** (3 to 10 s), **Lost**
  (over 10 s), **Offline** (the Pi's Last Will fired, or nothing yet). A Lost
  or Offline card fades and shows its last values.
- **Recent events**: session starts and stops from every boat.

A boat appears on its first message, so nothing is set up per boat. Data age
is measured from when the VM received the message, so a Pi with a wrong clock
still shows the right age.

## Set up the VM (once)

1. **Create the VM.** Azure portal > Virtual machines > Create. Ubuntu Server
   24.04 LTS, size B1s or B1ms, same region as the broker (North Europe).
   Allow SSH (22). After it is created: Networking > Add inbound port rule
   for TCP 1880. Until phase 6 adds TLS, set **Source** to your own IP
   address rather than Any, because the login travels over plain HTTP.
2. **Install Docker** (SSH into the VM):
   ```bash
   curl -fsSL https://get.docker.com | sudo sh
   sudo usermod -aG docker $USER && newgrp docker
   ```
3. **Get the code**:
   ```bash
   git clone https://github.com/Gerardgillen/Smart-sailcoach.git
   cd Smart-sailcoach/azure
   ```
4. **Make the login.** Pick a password and hash it:
   ```bash
   docker run --rm --entrypoint node -w /usr/src/node-red nodered/node-red:4.0.9 \
     -e "console.log(require('bcryptjs').hashSync(process.argv[1], 8))" 'your-password'
   ```
   Then `cp .env.example .env`, and in `.env` set `COACH_PASS_HASH` to that
   hash (keep the single quotes) and `NODE_RED_CREDENTIAL_SECRET` to any long
   random string (`openssl rand -hex 24`).
5. **Start it**:
   ```bash
   docker compose up -d --build
   docker compose logs -f      # Ctrl+C to stop watching
   ```
   If the log says `COACH_PASS_HASH is not set`, step 4 is not done.
6. **Import the flow.** Open `http://<vm>:1880`, log in, menu > Import >
   select `azure/node-red/coach-flow.json` (or paste it) > Import > Deploy.
7. **Broker login.** Double-click any MQTT node > the pencil next to
   `Azure Mosquitto` > Security > enter the broker's username and password >
   Update > Done > Deploy. The MQTT nodes should show "connected".
8. Open `http://<vm>:1880/dashboard/fleet`. The browser asks for the same
   login. Your real Pi appears as soon as it sends `live`.

To update later: `git pull`, then import `coach-flow.json` again and choose
**Replace** when asked. The broker login is kept.

## Test with four boats

With only one real Pi, run the fleet simulator on your laptop (or the VM) to
add `unit02` to `unit04`:

```powershell
python -m pip install -r tools/fleet-sim/requirements.txt
$env:MQTT_USERNAME = "..."
$env:MQTT_PASSWORD = "..."
python tools/fleet-sim/fleet_sim.py
```

Expected:

- Four markers on the map, each sailing an oval near Dublin Bay with a trail
  (the fake boats only; the real Pi is wherever it is).
- `unit04` drops out for 25 s every 2 minutes: its card goes Late, then
  Lost, then back to Live.
- Unplug the real Pi's network: its card goes Late, then Lost, and within
  about 45 s Offline, while the others stay Live.
- Ctrl+C on the simulator: its three boats go Offline at once.

To remove a fake boat that stays on the page, clear its retained topics:
`mosquitto_pub -h <broker> -u <user> -P <password> -t sailcoach/unit02/status -r -n`
(and the same for `session`), then restart the coach Node-RED.
