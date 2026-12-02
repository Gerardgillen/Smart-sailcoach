# Coach Node-RED on Azure

The coach's dashboard. It runs Node-RED on a small Azure VM, reads every boat
from the Azure Mosquitto (`sailcoach/+/...`), and shows the fleet live. It
stores nothing of its own: each boat's Pi stays the master copy of its data.

This is Azure phase 2 (live fleet view). Race control, session requests and
sailor lists come in later phases.

```
Pi (unit01..04) ──MQTT──► Azure Mosquitto (container) ◄──MQTT── Coach Node-RED (npm, on the VM) ──► coach's laptop
                 sailcoach/<unit>/live|status|session|event         /dashboard/fleet
```

## What is here

| Path | What it is |
| --- | --- |
| `node-red/coach-flow.json` | The flow to import. **Generated**: edit `node-red/src/`, then run `node azure/tools/build-coach-flow.js` |
| `node-red/src/fleet-state.js` | `Fleet state` function: keeps the latest live, status, session and trail per boat |
| `node-red/src/fleet-page.vue` | `Fleet page` template: the map, the boat cards and the event list |
| `node-red/src/sessions.js` | `Sessions` function: sends a boat's session requests and keeps its answers |
| `node-red/src/sessions-page.vue` | `Sessions page` template: the session list and charts |
| `node-red/settings.js` | Node-RED settings: logins from environment variables, refuses to start without one |
| `node-red/coach.env.example` | The login and secret, copied to `~/.node-red/coach.env` on the VM |
| `node-red/coach-nodered.service` | systemd service, so Node-RED runs all the time and starts on boot |
| `../tools/fleet-sim/` | Fake boats `unit02` to `unit04`, for testing with one real Pi |

## The Fleet page

`http://<vm>:1880/dashboard/fleet`

- **Map**: every boat as a boat-shaped marker pointing along its compass
  heading, with its unit name and a 10-minute trail in its own colour.
  Lost or offline boats turn grey. **Fit all boats** zooms to the fleet,
  **Clear trails** clears every trail.
- **A card per boat** (same colour as its marker): sailor (or "No sailor
  picked") and boat, speed,
  heading, heel, boom, wind vane, the session (running with its timer, or
  stopped), sensor health (gateway, hull, boom, vane, GPS), boom battery and
  data age.
- **Link pill**: **Live** (data under 3 s old), **Late** (3 to 10 s), **Lost**
  (over 10 s), **Offline** (the Pi's Last Will fired, or nothing yet). A Lost
  or Offline card fades and shows its last values.
- **Recent events**: session starts and stops, countdowns, and every button
  the coach pressed.
- **Sailors first**: a boat's Start button, and **Start all**, stay greyed out
  until every online boat that would start has a sailor picked on its screen
  (the page names the boats it is waiting for). The VM also checks before
  sending, and each Pi refuses a start without a sailor ("did not start: no
  sailor picked" in Recent events). Offline boats don't hold up Start all.
  `tools/fleet-sim` with `NO_SAILOR_UNIT=unit03` makes a boat with no sailor.
- **Start and stop** (phase 3):
  - The **All boats** bar at the top: pick **Start now** or a countdown
    (10 s, 30 s, 1 min, 3 min, 5 min), then **Start all** or **Stop all**.
    Both ask you to confirm.
  - Each card has its own **Start** (with the chosen countdown), **Stop**
    (asks to confirm), or **Cancel** during a countdown.
  - During a countdown the card shows **Gun in 0:07** in amber. At the gun
    each boat starts its race timer and a new session, timed from the gun.
  - The coach sends the gun time with the command, so every boat starts
    together (the Pis keep their clocks right over the internet). A Pi whose
    clock is far out counts the seconds from when it got the command instead.
  - Under the session line the card shows "Sent start, waiting for the
    boat…" until the boat answers, and **No reply from the boat** in red if
    it has not answered after 10 s.
  - Commands are not retained: a boat that is offline when you press a
    button never gets it, and its buttons are greyed out.
  - Stop is the same as the boat's own HOLD STOP: it ends the session.
- **Wind from** (top bar): type the direction the wind comes from (0 to 359°)
  and press **Set**. Every boat's screen uses it while its wind vane is not
  working, and shows **WIND SET**; a working vane always wins. It is sent
  retained on `sailcoach/wind`, so a boat that comes online later gets it.
  **Clear** removes it.

## The Sessions page

`http://<vm>:1880/dashboard/sessions` (or the menu, top left). The data stays
on each boat; this page asks for it.

- Pick a boat and press **Get sessions**. The boat answers with its finished
  sessions (newest first): start time, length, distance, average and top
  speed, average and largest heel, and sailor. A session that is running now
  is mentioned above the table. **Sailor** filters the list by sailor.
- **View** asks the boat for that session's 10-second data and draws speed,
  heel and boom against time. **Download CSV** saves those points.
- Answers are kept on the VM until Node-RED restarts, so switching boats or
  reloading shows the last answer at once; **Get sessions** asks again.
- A boat that is offline cannot answer: after 20 s the page says so.
- On the Pi this needs the new flow, the Postgres database (the session list
  comes from there, see `postgres/README.md`) and an InfluxDB token that can
  read `dinghy_summary` (for the charts; see "Session requests from the coach"
  in `node-red/README.md`).

A boat appears on its first message, so nothing is set up per boat. Data age
is measured from when the VM received the message, so a Pi with a wrong clock
still shows the right age.

## Set up the VM (once)

This uses the Node-RED you already installed with npm (`sudo npm install -g
node-red`, Node.js from NodeSource). No Docker. Commands run on the VM over SSH.

1. **Port 1880** is already open if you can reach the editor at
   `http://<vm-ip>:1880`. Until phase 6 adds TLS, the login travels over plain
   HTTP, so in the Azure portal (VM > Networking) set the 1880 rule's
   **Source** to your own IP address rather than Any.
2. **Get the code**:
   ```bash
   cd ~ && git clone https://github.com/Gerardgillen/Smart-sailcoach.git
   ```
   (Already cloned: `cd ~/Smart-sailcoach && git pull`.)

   **Without the repo on the VM:** you can skip the clone. Paste
   `coach-flow.json` into the editor's Import box (step 6), and instead of
   steps 4, 5 and 9, add the logins to your own `~/.node-red/settings.js`:
   `adminAuth` for the editor, plus
   `httpNodeAuth: {user:"coach", pass:"<same $2b$... hash>"}` for the
   dashboard. Then restart Node-RED.
3. **Install Dashboard 2** into your Node-RED folder:
   ```bash
   cd ~/.node-red && npm install @flowfuse/node-red-dashboard@1.33.0
   ```
4. **Make the login.** Pick a password and hash it:
   ```bash
   node-red admin hash-pw
   ```
   Then create the settings file for the secrets:
   ```bash
   cp ~/Smart-sailcoach/azure/node-red/coach.env.example ~/.node-red/coach.env
   chmod 600 ~/.node-red/coach.env
   nano ~/.node-red/coach.env
   ```
   Set `COACH_PASS_HASH` to the hash (keep the single quotes) and
   `NODE_RED_CREDENTIAL_SECRET` to any long random string (`openssl rand -hex 24`).
5. **Try it in the terminal first.** Stop any Node-RED that is already
   running (Ctrl+C), then:
   ```bash
   set -a; . ~/.node-red/coach.env; set +a
   node-red --userDir ~/.node-red --settings ~/Smart-sailcoach/azure/node-red/settings.js
   ```
   The log should say `Settings file : .../azure/node-red/settings.js`. If it
   says `COACH_PASS_HASH is not set`, step 4 is not done. Your existing flows
   in `~/.node-red/flows.json` are kept.
6. **Import the flow.** Open `http://<vm-ip>:1880`, log in, menu > Import >
   select `azure/node-red/coach-flow.json` (or paste it) > Import > Deploy.
7. **Broker login.** Double-click any MQTT node > the pencil next to
   `Azure Mosquitto` > Security > enter the broker's username and password >
   Update > Done > Deploy. The MQTT nodes should show "connected".
8. Open `http://<vm-ip>:1880/dashboard/fleet`. The browser asks for the same
   login. Your real Pi appears as soon as it sends `live`.
9. **Keep it running** after you close SSH, and start it on boot. Ctrl+C the
   terminal Node-RED, then:
   ```bash
   cd ~/Smart-sailcoach/azure/node-red
   sed "s/YOURUSER/$(whoami)/g" coach-nodered.service | sudo tee /etc/systemd/system/coach-nodered.service
   sudo systemctl daemon-reload
   sudo systemctl enable --now coach-nodered
   ```
   Check it with `systemctl status coach-nodered` and the log with
   `journalctl -u coach-nodered -f`. Restart after a change with
   `sudo systemctl restart coach-nodered`.

To update later: `cd ~/Smart-sailcoach && git pull`, then import
`coach-flow.json` again and choose **Replace** when asked. The broker login
is kept.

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
- On the Sessions page, each fake boat answers with three made-up past
  sessions and their charts, plus any session you stop with the buttons.
- The fake boats obey the start and stop buttons like a real Pi. Press
  **Stop all**, then **Start all** with a 10 s countdown: every card shows
  **Gun in**, then they all go to Session running at the same moment, with
  the real Pi.

To remove a fake boat that stays on the page, clear its retained topics:
`mosquitto_pub -h <broker> -u <user> -P <password> -t sailcoach/unit02/status -r -n`
(and the same for `session` and `race/state`), then restart the coach Node-RED (`sudo systemctl restart coach-nodered`).
