# Boat Display: Raspberry Pi Touch Display v1 (portrait, 480 × 800)

A live race screen for the dinghy. It shows the race timer, heading, wind direction, wind angle, speed, average speed and max speed. Data comes from Node-RED over a WebSocket. The race can be started and stopped from the touchscreen or by the instructor on shore.

```
ESP32 ──MQTT──► Node-RED ("Boat Display" tab) ──WebSocket /ws/boat──► Chromium kiosk ► 7" screen
                   ▲   │                                    ◄── START / STOP buttons
Instructor ──MQTT──┘   └──MQTT sailcoach/<boat>/race/state ──► shore + InfluxDB
(sailcoach/race/cmd)
```

## What's in the folder

| Path | What it is |
|---|---|
| `display/index.html`, `styles.css`, `app.js` | The screen itself (plain HTML/CSS/JS, no build step, works offline) |
| `display/config.js` | Settings: boat name, theme, demo mode, stale timeout, no-go angle |
| `display/fonts/` | Barlow Semi Condensed, stored locally so it works with no internet |
| `node-red/boat-display-flow.json` | Import on the boat Pi: maps sensors, handles race commands, sends screen frames |
| `node-red/shore-race-control-flow.json` | Import on the instructor's Node-RED: Start session / Stop session buttons |
| `kiosk/install.sh` | Sets autostart to run the display from wherever this folder is, turns on desktop auto-login, turns off screen blanking |
| `kiosk/check.sh` | Shows why the display did not come up after a boot |
| `kiosk/start-boat-display.sh` | Opens Chromium full-screen on the display page |
| `tools/` | Used for testing only (flow generator, fake ESP32, test broker) |

## Setup on the boat Pi

### 1. Import the Node-RED flow

1. Node-RED → menu → Import → select `node-red/boat-display-flow.json` → Import → Deploy.
2. Open the **Boat sensors** MQTT node and set the topic to the one your ESP32 publishes, for example `sailcoach/boat1/#`. Choose your existing Mosquitto broker. If Node-RED runs in Docker (IOTstack), the broker address is usually `mosquitto`, not `localhost`.
3. Open the **Map sensor data** function and check the settings at the top:
   - `NAMES`: add the field names your ESP32 uses, if they aren't already listed.
   - `SPEED_UNIT`: `"kn"`, `"ms"` or `"kmh"`.
   - `WIND_MODE`: `"relative"` if your vane gives the angle from the bow (0 = head to wind). Use `"compass"` if it already gives degrees from north.
   - `WIND_OFFSET`: correction if the vane's 0 isn't lined up with the bow.
   - `HEEL_SIGN`: set to `-1` if heel shows the wrong side.
4. Double-click the **Boat Display** tab and set `BOAT_ID` (Environment Variables) to `boat1`, `boat2` and so on.
5. Wire the **Race state** output into your existing InfluxDB out node too, so race starts and finishes are saved for the instructor dashboard.

It accepts both JSON messages like `{"heading":245,"roll":12,"gps":{"sog":4.8,"fix":true},"wind":-40}` and one-number-per-topic messages like `sailcoach/boat1/heading → 245`.

### 2. Install the display

Copy this folder to the Pi (for example with `git clone`, `scp -r` or a USB stick). It can live anywhere; the commands below use `~/Boat_Display/boat-display`, so change that to where it is on your Pi. Then run:

```bash
bash ~/Boat_Display/boat-display/kiosk/install.sh
sudo reboot
```

The installer writes the folder's real path into `~/.config/labwc/autostart`, makes the scripts runnable, removes Windows line endings (files copied from a PC can have them, and they stop the script running), and turns on desktop auto-login. The autostart file only runs when the desktop logs itself in after boot.

After the reboot, the screen opens full-screen on the display. It keeps retrying the connection every 2 seconds, so it doesn't matter if Node-RED (or Docker) finishes starting after the browser.

The page is opened as a local file (`file://`), so it still loads if Node-RED is down. In that case it shows "NO DATA FROM NODE-RED" instead of an error page.

The kiosk runs the files in this folder directly, so edits to `display/` show up the next time Chromium starts. If you move the folder, run `install.sh` again from the new place.

### If the screen does not come up after a boot

Run this on the Pi (over SSH is fine) and fix anything marked PROBLEM:

```bash
bash ~/Boat_Display/boat-display/kiosk/check.sh
```

It checks that labwc is the desktop, that auto-login is on, that the autostart line points at a script that exists, line endings, the execute bit, Chromium, and shows the end of `~/.cache/boat-display.log`, which the launcher writes on every start.

To start the display from SSH without rebooting, tell it which screen to use (otherwise Chromium has no display to open on):

```bash
pkill -f lwrespawn; pkill -f chromium
WAYLAND_DISPLAY=wayland-0 XDG_RUNTIME_DIR=/run/user/$(id -u) nohup /usr/bin/lwrespawn ~/Boat_Display/boat-display/kiosk/start-boat-display.sh >/dev/null 2>&1 &
```

### Testing on a laptop first

- Open `display/index.html` in Chrome and resize the window to 480 × 800 (DevTools → device toolbar).
- Without Node-RED: tap the gear icon, then "Turn demo data on".
- To connect to the Pi's Node-RED from your laptop, add the address to the page URL: `index.html?ws=ws://<pi-ip>:1880/ws/boat`

### Optional: serve the page from Node-RED too

To let a phone or the instructor open the boat screen at `http://<pi-ip>:1880/boat/`, add this to Node-RED's `settings.js` and restart Node-RED:

```js
httpStatic: '/home/pi/boat-display/display',   // IOTstack/Docker: copy display/ into the data volume and use '/data/boat-display'
httpStaticRoot: '/boat/',
```

The page finds the WebSocket address by itself when it's served this way.

## Starting races

| From | How | Message |
|---|---|---|
| Touchscreen | Pick the sailor (SAILOR button), then tap START. Hold STOP for 1 second (avoids accidental taps from spray) | `{"cmd":"start","source":"screen"}` over the WebSocket |
| Instructor on shore | Import `shore-race-control-flow.json` and click the inject buttons | MQTT `sailcoach/race/cmd` |

Shore command examples:

```json
{"cmd":"session_start", "boat":"all"}
{"cmd":"session_stop", "boat":"unit01"}
```

- START stays greyed out until a sailor is picked. The SAILOR button lists the sailors in the Pi's Postgres (`{"cmd":"sailors"}` → `{"type":"sailors","ok":true,"list":[{"user_id":2,"name":"Alana"}]}`) and sends the pick as `{"cmd":"set_sailor","user_id":2,"name":"Alana"}`. The pick stays for the next race and can't change during one. The frame carries it as `sailor: {user_id, name}` (or `null`).
- Node-RED holds the race state, so the screen and the shore always agree. If both press START, the second one is ignored.
- A race and a session are the same thing: START begins the timer and a new session ID, STOP ends both (see `node-red/README.md`, Sessions). There is no countdown or reset in the main Pi flow.
- Every change is published retained on `sailcoach/<DEVICE_ID>/race/state`, for example `{"event":"start","by":"shore","state":"racing","startAt":...}`, so the shore and InfluxDB can see it.
- The shore commands reach the boat over whatever connects the two brokers. If the boat and shore each have their own Mosquitto, add a bridge for `sailcoach/race/cmd` (shore → boat) and `sailcoach/+/race/state` (boat → shore). On the LoRa link, the shore T3 board would forward the command into MQTT on the boat side.

## What each value means

| Screen | Where it comes from |
|---|---|
| Race timer | Node-RED start time. The screen counts smoothly between updates |
| DIST | Speed × time added up while racing (nautical miles) |
| AVG SPEED | Distance ÷ race time (only counts time when speed data is fresh) |
| MAX SPEED | Highest speed since the start |
| HDG | IMU heading. The compass card turns so the bow is always at the top |
| WIND DIR | Heading + vane angle (degrees from north) |
| WIND ANGLE + tack | Vane angle from the bow. Wind from the right = STBD TACK |
| POINT OF SAIL | Under 30° IN IRONS (red), 30–50 close-hauled, 50–75 close reach, 75–110 beam reach, 110–150 broad reach, over 150 running |
| Orange wedge | No-go zone around the wind (change with `noGoHalfAngle` in `config.js`) |
| Pills (top bar) | LINK = Node-RED frames arriving, GPS = fresh speed with a fix (**GPS SIM**, amber dot, when the speed comes from the GPS simulator), WIND = fresh vane data (**WIND SET**, amber dot, when it is the wind direction the coach typed in) |

A value goes faded if it hasn't been updated for 5 seconds (`staleAfter`). The whole screen dims if Node-RED stops sending.

Your vane measures apparent wind, which is affected by the boat's own speed. That's why the angle limits are a bit tighter than the usual true-wind figures. Adjust them after a few sessions on the water.

## Frame format (Node-RED → screen, twice a second)

```json
{"type":"frame","t":1794847051106,"boat":"boat1",
 "heading":245.1,"heel":12.4,"sog":4.82,
 "wind":{"dir":200,"angle":-45},
 "race":{"state":"racing","startAt":1794847000000,"endAt":null,"source":"shore","avg":4.6,"max":6.1,"dist":0.93},
 "status":{"gps":true,"headingAge":0.2,"speedAge":0.3,"windAge":0.2}}
```

## Tested

- The flow ran in Node-RED 4 with a fake ESP32 sending data 4 times a second.
- Start from the screen worked, a duplicate start from shore was ignored, and a shore stop worked.
- Commands for a different boat were ignored, and a countdown switched to racing at zero.
- The screen was checked at 480 × 800 in racing, countdown, ready, no-connection and day-mode states.

Not yet tested: on the real Pi, the Touch Display, and labwc autostart.
