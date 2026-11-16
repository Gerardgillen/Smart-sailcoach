// Generates the Node-RED flow files from readable function source.
// Run: node tools/build-flows.js
const fs = require("fs");
const path = require("path");

const MAP_FN = `// ================================================================
// MAP SENSOR DATA  - edit the settings below to match your ESP32
// ================================================================
// Accepts either:
//  a) one JSON message with several values, e.g.
//     {"heading":245,"roll":12,"sog":4.8,"wind":-40,"fix":true}
//     (nested objects such as {"gps":{"sog":4.8}} also work)
//  b) one number per topic, e.g. sailcoach/boat1/heading -> 245
//     (the last part of the topic is used as the name)

// Names your ESP32 might use for each value (first match wins)
const NAMES = {
    heading: ["heading", "hdg", "yaw", "bowHeading"],
    heel:    ["heel", "roll"],
    sog:     ["sog", "speed", "speedKn", "knots", "speed_kn"],
    wind:    ["wind", "windDir", "windAngle", "awa", "vane", "wind_dir"],
    fix:     ["fix", "gpsFix", "gps_fix", "valid"]
};

const SPEED_UNIT = "kn";        // what your ESP32 sends: "kn", "ms" (m/s) or "kmh"
const WIND_MODE  = "relative";  // "relative" = vane angle from the bow (0 = wind on the nose)
                                // "compass"  = wind direction already in degrees from north
const WIND_OFFSET = 0;          // add this to the vane reading if it is not lined up with the bow
const HEEL_SIGN  = 1;           // set to -1 if the screen shows PORT when heeling to starboard

// ----------------------------------------------------------------
function flatten(obj, out) {
    out = out || {};
    for (const k in obj) {
        const v = obj[k];
        if (v !== null && typeof v === "object" && !Array.isArray(v)) flatten(v, out);
        else out[k] = v;
    }
    return out;
}
function pick(data, names) {
    for (const n of names) {
        if (data[n] !== undefined && data[n] !== null && data[n] !== "") return data[n];
    }
    return undefined;
}

let data = {};
if (msg.payload !== null && typeof msg.payload === "object") {
    data = flatten(msg.payload);
} else {
    const key = String(msg.topic || "").split("/").pop();
    data[key] = msg.payload;
}

const boat = flow.get("boat") || {};
const now = Date.now();

const heading = Number(pick(data, NAMES.heading));
if (isFinite(heading)) { boat.heading = ((heading % 360) + 360) % 360; boat.headingTs = now; }

const heel = Number(pick(data, NAMES.heel));
if (isFinite(heel)) { boat.heel = heel * HEEL_SIGN; boat.heelTs = now; }

let sog = Number(pick(data, NAMES.sog));
if (isFinite(sog)) {
    if (SPEED_UNIT === "ms") sog = sog * 1.943844;
    if (SPEED_UNIT === "kmh") sog = sog * 0.539957;
    boat.sog = Math.max(0, sog); boat.speedTs = now;
}

const wind = Number(pick(data, NAMES.wind));
if (isFinite(wind)) { boat.windRaw = wind + WIND_OFFSET; boat.windTs = now; }
boat.windMode = WIND_MODE;

const fix = pick(data, NAMES.fix);
if (fix !== undefined) boat.gpsFix = (fix === true || fix === 1 || fix === "1" || fix === "true");
else if (isFinite(sog)) boat.gpsFix = true;

flow.set("boat", boat);
return null;
`;

const RACE_FN = `// ================================================================
// RACE CONTROL - commands from the touchscreen AND the instructor
// ================================================================
// Screen sends (WebSocket):    {"cmd":"start","source":"screen"}
// Shore sends (MQTT):          {"cmd":"start","boat":"all"}
//                              {"cmd":"countdown","seconds":300,"boat":"boat1"}
// Commands: start, countdown, stop, reset, hello (screen just connected)
// The race state lives here in Node-RED, so the screen and the shore
// always agree. Pressing START twice (screen + shore) is ignored.

const BOAT_ID = env.get("BOAT_ID") || "boat1";

let c = msg.payload;
if (typeof c === "string") {
    try { c = JSON.parse(c); } catch (e) { c = { cmd: c }; }
}
if (!c || !c.cmd) return null;

const cmd = String(c.cmd).toLowerCase();
const source = c.source || (msg.topic && msg.topic.indexOf("race/cmd") >= 0 ? "shore" : "screen");

// Shore commands can be for one boat or every boat
if (c.boat && c.boat !== "all" && c.boat !== BOAT_ID) return null;

const now = Date.now();
const blank = () => ({ state: "idle", startAt: null, endAt: null, source: null,
                       dist: 0, timeS: 0, max: 0, lastTick: null });
let race = flow.get("race") || blank();
let changed = false;

if (cmd === "start" && race.state !== "racing") {
    race = blank();
    Object.assign(race, { state: "racing", startAt: now, source: source, lastTick: now });
    changed = true;
} else if (cmd === "countdown" && race.state !== "racing") {
    const secs = Math.max(1, Number(c.seconds) || 300);
    race = blank();
    Object.assign(race, { state: "countdown", startAt: now + secs * 1000, source: source });
    changed = true;
} else if (cmd === "stop" && (race.state === "racing" || race.state === "countdown")) {
    if (race.state === "countdown") race = blank();
    else { race.state = "finished"; race.endAt = now; }
    changed = true;
} else if (cmd === "reset" && race.state !== "idle") {
    race = blank();
    changed = true;
}

flow.set("race", race);

// Output 1: refresh the screen now.  Output 2: race event (MQTT / InfluxDB)
const event = changed ? {
    topic: "sailcoach/" + BOAT_ID + "/race/state",
    retain: true,
    payload: { boat: BOAT_ID, event: cmd, by: source, state: race.state,
               startAt: race.startAt, endAt: race.endAt, t: now }
} : null;
if (changed) node.status({ fill: "green", shape: "dot", text: race.state + " (" + source + ")" });
return [{ payload: "refresh" }, event];
`;

const FRAME_FN = `// ================================================================
// BUILD SCREEN FRAME - runs every 0.5 s and after any race command
// ================================================================
// Works out wind angle, race time, distance, average + max speed and
// sends one JSON message to every connected screen.

const BOAT_ID = env.get("BOAT_ID") || "boat1";
const STALE_S = 5;

const now = Date.now();
const b = flow.get("boat") || {};
let race = flow.get("race") || { state: "idle", dist: 0, timeS: 0, max: 0 };
const age = ts => ts ? (now - ts) / 1000 : null;
const n360 = a => ((a % 360) + 360) % 360;
const n180 = a => { a = n360(a); return a > 180 ? a - 360 : a; };

const speedAge = age(b.speedTs);
const sogFresh = speedAge !== null && speedAge <= STALE_S;
let event = null;

// Countdown finished -> race starts
if (race.state === "countdown" && now >= race.startAt) {
    race.state = "racing";
    race.lastTick = race.startAt;
    event = { topic: "sailcoach/" + BOAT_ID + "/race/state", retain: true,
              payload: { boat: BOAT_ID, event: "gun", by: race.source, state: "racing",
                         startAt: race.startAt, endAt: null, t: now } };
}

// Add up distance and time while racing (only when speed is fresh)
if (race.state === "racing") {
    const dt = Math.min(5, Math.max(0, (now - (race.lastTick || now)) / 1000));
    if (sogFresh) {
        race.dist += b.sog * dt / 3600;      // nautical miles
        race.timeS += dt;
        race.max = Math.max(race.max || 0, b.sog);
    }
    race.lastTick = now;
}
flow.set("race", race);

// Wind: angle relative to the bow (+ = from starboard) and compass direction
let windDir = null, windAngle = null;
if (typeof b.windRaw === "number") {
    if (b.windMode === "compass") {
        windDir = n360(b.windRaw);
        if (typeof b.heading === "number") windAngle = n180(windDir - b.heading);
    } else {
        windAngle = n180(b.windRaw);
        if (typeof b.heading === "number") windDir = n360(b.heading + b.windRaw);
    }
}

const avg = race.timeS > 0 ? race.dist / (race.timeS / 3600) : null;
const round = (v, d) => typeof v === "number" ? Math.round(v * Math.pow(10, d)) / Math.pow(10, d) : null;

msg = { payload: JSON.stringify({
    type: "frame", t: now, boat: BOAT_ID,
    heading: round(b.heading, 1),
    heel: round(b.heel, 1),
    sog: round(b.sog, 2),
    wind: { dir: round(windDir, 0), angle: round(windAngle, 0) },
    race: { state: race.state, startAt: race.startAt || null, endAt: race.endAt || null,
            source: race.source || null, avg: round(avg, 2),
            max: (race.state === "racing" || race.state === "finished") ? round(race.max, 2) : null, dist: round(race.dist, 3) },
    status: { gps: !!b.gpsFix, headingAge: round(age(b.headingTs), 1),
              speedAge: round(speedAge, 1), windAge: round(age(b.windTs), 1) }
}) };
return [msg, event];
`;

let id = 0;
const nid = (p) => p + (++id).toString(16).padStart(6, "0");

// ---------------------------------------------------------------- boat flow
const tab = "bd_tab_boat";
const broker = "bd_broker";
const wsl = "bd_wslisten";
const boatFlow = [
  { id: tab, type: "tab", label: "Boat Display", disabled: false,
    info: "Live data for the 7\" boat touchscreen.\nSet BOAT_ID in this tab's properties (Environment Variables).",
    env: [{ name: "BOAT_ID", value: "boat1", type: "str" }] },
  { id: broker, type: "mqtt-broker", name: "Local Mosquitto", broker: "localhost", port: "1883",
    clientid: "", autoConnect: true, usetls: false, protocolVersion: "4", keepalive: "60",
    cleansession: true, autoUnsubscribe: true, birthTopic: "", closeTopic: "", willTopic: "" },
  { id: wsl, type: "websocket-listener", path: "/ws/boat", wholemsg: "false" },

  { id: "bd_c1", type: "comment", z: tab, name: "1. Sensor data in - change the MQTT topic to your ESP32 topic",
    info: "", x: 260, y: 40, wires: [] },
  { id: "bd_mqtt_sensors", type: "mqtt in", z: tab, name: "Boat sensors", topic: "sailcoach/boat1/#", qos: "0",
    datatype: "auto-detect", broker: broker, nl: false, rap: true, rh: 0, inputs: 0,
    x: 130, y: 90, wires: [["bd_fn_map"]] },
  { id: "bd_fn_map", type: "function", z: tab, name: "Map sensor data", func: MAP_FN, outputs: 0,
    timeout: 0, noerr: 0, initialize: "", finalize: "", libs: [], x: 360, y: 90, wires: [] },

  { id: "bd_c2", type: "comment", z: tab, name: "2. Race commands from the touchscreen and the instructor on shore",
    info: "", x: 290, y: 160, wires: [] },
  { id: "bd_ws_in", type: "websocket in", z: tab, name: "Screen buttons", server: wsl, client: "",
    x: 140, y: 210, wires: [["bd_fn_race"]] },
  { id: "bd_mqtt_cmd", type: "mqtt in", z: tab, name: "Instructor commands", topic: "sailcoach/race/cmd", qos: "1",
    datatype: "auto-detect", broker: broker, nl: false, rap: true, rh: 0, inputs: 0,
    x: 150, y: 260, wires: [["bd_fn_race"]] },
  { id: "bd_fn_race", type: "function", z: tab, name: "Race control", func: RACE_FN, outputs: 2,
    timeout: 0, noerr: 0, initialize: "", finalize: "", libs: [], x: 380, y: 230,
    wires: [["bd_fn_frame"], ["bd_mqtt_state"]] },

  { id: "bd_c3", type: "comment", z: tab, name: "3. Build the screen frame twice a second and send it to the display",
    info: "", x: 300, y: 330, wires: [] },
  { id: "bd_tick", type: "inject", z: tab, name: "every 0.5 s", props: [{ p: "payload" }], repeat: "0.5",
    crontab: "", once: true, onceDelay: "1", topic: "", payload: "tick", payloadType: "str",
    x: 140, y: 380, wires: [["bd_fn_frame"]] },
  { id: "bd_fn_frame", type: "function", z: tab, name: "Build screen frame", func: FRAME_FN, outputs: 2,
    timeout: 0, noerr: 0, initialize: "", finalize: "", libs: [], x: 400, y: 380,
    wires: [["bd_ws_out"], ["bd_mqtt_state"]] },
  { id: "bd_ws_out", type: "websocket out", z: tab, name: "To display", server: wsl, client: "",
    x: 640, y: 360, wires: [] },
  { id: "bd_mqtt_state", type: "mqtt out", z: tab, name: "Race state (to shore + InfluxDB)", topic: "",
    qos: "1", retain: "", respTopic: "", contentType: "", userProps: "", correl: "", expiry: "",
    broker: broker, x: 700, y: 260, wires: [] },
  { id: "bd_c4", type: "comment", z: tab, name: "Tip: wire 'Race state' into your InfluxDB out node too, so race starts/stops are saved",
    info: "", x: 340, y: 450, wires: [] }
];

// ---------------------------------------------------------------- shore flow
const stab = "sc_tab_shore";
const sbroker = "sc_broker";
const cmds = [
  ["Start now (all boats)", { cmd: "start", boat: "all", source: "shore" }],
  ["5 min countdown (all)", { cmd: "countdown", seconds: 300, boat: "all", source: "shore" }],
  ["3 min countdown (all)", { cmd: "countdown", seconds: 180, boat: "all", source: "shore" }],
  ["1 min countdown (all)", { cmd: "countdown", seconds: 60, boat: "all", source: "shore" }],
  ["Stop (all boats)", { cmd: "stop", boat: "all", source: "shore" }],
  ["Reset (all boats)", { cmd: "reset", boat: "all", source: "shore" }]
];
const shoreFlow = [
  { id: stab, type: "tab", label: "Instructor Race Control", disabled: false,
    info: "Press the inject buttons to start/stop races on every boat display.\nChange boat to e.g. \"boat1\" to control one boat." },
  { id: sbroker, type: "mqtt-broker", name: "Mosquitto", broker: "localhost", port: "1883",
    clientid: "", autoConnect: true, usetls: false, protocolVersion: "4", keepalive: "60",
    cleansession: true, autoUnsubscribe: true, birthTopic: "", closeTopic: "", willTopic: "" },
  { id: "sc_c1", type: "comment", z: stab, name: "Click the button on the left of each node to send it to the boats",
    info: "", x: 280, y: 40, wires: [] },
  ...cmds.map(([name, payload], i) => ({
    id: "sc_inj" + i, type: "inject", z: stab, name: name, props: [{ p: "payload" }], repeat: "",
    crontab: "", once: false, onceDelay: 0.1, topic: "", payload: JSON.stringify(payload), payloadType: "json",
    x: 170, y: 90 + i * 50, wires: [["sc_mqtt_out"]]
  })),
  { id: "sc_mqtt_out", type: "mqtt out", z: stab, name: "sailcoach/race/cmd", topic: "sailcoach/race/cmd",
    qos: "1", retain: "false", respTopic: "", contentType: "", userProps: "", correl: "", expiry: "",
    broker: sbroker, x: 470, y: 200, wires: [] },
  { id: "sc_mqtt_state", type: "mqtt in", z: stab, name: "Race state from boats", topic: "sailcoach/+/race/state",
    qos: "1", datatype: "auto-detect", broker: sbroker, nl: false, rap: true, rh: 0, inputs: 0,
    x: 170, y: 430, wires: [["sc_debug"]] },
  { id: "sc_debug", type: "debug", z: stab, name: "Race state", active: true, tosidebar: true, console: false,
    tostatus: true, complete: "payload.state", targetType: "msg", statusVal: "payload.state", statusType: "auto",
    x: 420, y: 430, wires: [] }
];

const out = path.join(__dirname, "..", "node-red");
fs.writeFileSync(path.join(out, "boat-display-flow.json"), JSON.stringify(boatFlow, null, 2));
fs.writeFileSync(path.join(out, "shore-race-control-flow.json"), JSON.stringify(shoreFlow, null, 2));
console.log("written", boatFlow.length, shoreFlow.length);
