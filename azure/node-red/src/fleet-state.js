// ================================================================
// FLEET STATE - everything the coach page knows about every boat
// ================================================================
// Inputs (all wired into this node):
//   sailcoach/+/live        1 Hz reduced data from each boat's Pi
//   sailcoach/+/status      retained health (Last Will = {"online":false})
//   sailcoach/+/session     retained session state
//   sailcoach/+/event       session_start / session_stop / countdown as they happen
//   sailcoach/+/race/state  retained race state (idle / countdown / racing / finished)
//   topic "fleet/tick"      the 1 s inject: send the fleet to the page
//   sailcoach/wind          retained: the wind direction the coach typed in
//   topic "fleet/wind"      the page's wind box: { dir_deg: 0..359 } or { dir_deg: null } to clear
//   topic "fleet/cmd"       a start / stop button on the page:
//                           { cmd: "countdown" | "start" | "stop", boat: "all" | <unit>, seconds }
//   topic "fleet/sync"      the page asks for everything (page load)
//   topic "fleet/clear"     the page's "Clear trails" button
//
// Output 1: msg.payload to the "Fleet page" template:
//   { type: "fleet",  now, boats: [...], events: [...] }   every second
//   { type: "trails", trails: { unit01: [[lat, lon], ...], ... } }   on sync / clear
// Output 2: the command for every boat, to MQTT sailcoach/race/cmd (not retained,
//   so a boat that is offline when it is sent never gets it later):
//   { cmd, boat, seconds, start_at, source: "coach", t }
//   start_at is this server's gun time, so all boats fire together.
//   And sailcoach/wind (retained) {dir_deg, t, by:"coach"}: each boat's screen
//   uses it when its wind vane is not working.
//
// A start or countdown is only sent when every boat it is for that is online
// and not already racing has a sailor picked on its screen (live.sailor_id).
// Otherwise nothing is sent and a "start_blocked" event names the boats.
// Each Pi also refuses a start without a sailor ("start_refused" event).
//
// A boat appears on its first message, so nothing is hard-coded for 4 boats.
// Data age is measured from when THIS server received the message, so a
// boat whose clock is wrong still shows the right age.

const TRAIL_MS = 10 * 60 * 1000;  // track kept and drawn per boat
const MAX_POINTS = 1200;          // hard cap per boat
const MIN_MOVE_M = 1.0;           // ignore GPS jitter smaller than this
const LIVE_OK_S = 3;              // green below this data age
const LIVE_LATE_S = 10;           // amber below this, red above
const STATUS_STALE_S = 30;        // status older than this is not trusted
const MAX_EVENTS = 20;
const COUNTDOWN_S = [10, 30, 60, 180, 300];   // choices the page offers
const REPLY_WAIT_S = 10;          // "no reply" shown after this
const PENDING_DROP_S = 60;        // and cleared after this

const now = Date.now();
const topic = String(msg.topic || "");
const st = context.get("st") || { boats: {}, events: [] };

let p = msg.payload;
if (typeof p === "string") { try { p = JSON.parse(p); } catch (e) { p = null; } }

function distanceM(a, b) {
    const rad = Math.PI / 180;
    const dLat = (b[0] - a[0]) * rad, dLon = (b[1] - a[1]) * rad;
    const h = Math.sin(dLat / 2) ** 2 + Math.cos(a[0] * rad) * Math.cos(b[0] * rad) * Math.sin(dLon / 2) ** 2;
    return 2 * 6371000 * Math.asin(Math.sqrt(Math.min(1, h)));
}
function boat(unit) {
    if (!st.boats[unit]) st.boats[unit] = { unit, live: null, liveRx: 0, status: null, statusRx: 0,
                                            session: null, race: null, pending: null, trail: [] };
    return st.boats[unit];
}
function prune(b) {
    const cutoff = now - TRAIL_MS;
    b.trail = b.trail.filter(pt => pt[2] >= cutoff).slice(-MAX_POINTS);
}
function trailsOut() {
    const trails = {};
    for (const u of Object.keys(st.boats)) {
        prune(st.boats[u]);
        trails[u] = st.boats[u].trail.map(pt => [pt[0], pt[1]]);
    }
    return { payload: { type: "trails", trails } };
}

// sailcoach/<unit>/<kind>
const parts = topic.split("/");
if (topic === "sailcoach/wind") {
    st.wind = p && typeof p === "object" && Number.isFinite(p.dir_deg) ? { dir_deg: p.dir_deg, t: p.t || null } : null;
    context.set("st", st);
    return null;
}
if (topic === "fleet/wind") {
    const d = p ? Number(p.dir_deg) : NaN;
    const clear = !p || p.dir_deg === null || p.dir_deg === "";
    if (!clear && !Number.isFinite(d)) return null;
    const out = clear ? { dir_deg: null, t: now, by: "coach" }
                      : { dir_deg: Math.round(((d % 360) + 360) % 360), t: now, by: "coach" };
    st.wind = clear ? null : { dir_deg: out.dir_deg, t: now };
    st.events.unshift({ unit: "coach", type: "coach_wind", dir_deg: out.dir_deg, ts: new Date(now).toISOString() });
    st.events = st.events.slice(0, MAX_EVENTS);
    context.set("st", st);
    return [null, { topic: "sailcoach/wind", payload: out, qos: 1, retain: true }];
}
if (parts[0] === "sailcoach" && parts.length >= 3 && p && typeof p === "object") {
    const unit = parts[1];
    const kind = parts.slice(2).join("/");
    if (unit === "race" || unit === "fleet" || unit === "server") { context.set("st", st); return null; }

    if (kind === "live") {
        const b = boat(unit);
        b.live = p; b.liveRx = now;
        if (Number.isFinite(p.lat) && Number.isFinite(p.lon)) {
            const pt = [p.lat, p.lon, now];
            const prev = b.trail[b.trail.length - 1];
            if (!prev || distanceM(prev, pt) >= MIN_MOVE_M) b.trail.push(pt);
            prune(b);
        }
    } else if (kind === "status") {
        const b = boat(unit);
        b.status = p; b.statusRx = now;
    } else if (kind === "session") {
        boat(unit).session = p;
    } else if (kind === "race/state") {
        const b = boat(unit);
        b.race = p;
        if (b.pending && b.pending.expect.indexOf(p.state) >= 0) b.pending = null;   // the boat answered
    } else if (kind === "event") {
        st.events.unshift({ unit, type: p.type, by: p.by, ts: p.ts || new Date(now).toISOString(),
                            session_id: p.session_id, duration_s: p.duration_s, seconds: p.seconds, reason: p.reason });
        if (p.type === "start_refused") boat(unit).pending = null;   // the boat answered: no
        st.events = st.events.slice(0, MAX_EVENTS);
    }
    context.set("st", st);
    return null;
}

if (topic === "fleet/cmd") {
    const c = p || {};
    const cmd = String(c.cmd || "");
    const target = String(c.boat || "");
    if (["countdown", "start", "stop"].indexOf(cmd) < 0) return null;
    if (target !== "all" && !st.boats[target]) return null;
    const out = { cmd, boat: target, source: "coach", t: now };
    // Every boat this start is for needs a sailor picked first
    if (cmd !== "stop") {
        const missing = Object.keys(st.boats).filter(u => {
            if (target !== "all" && u !== target) return false;
            const b = st.boats[u];
            const ageS = b.liveRx ? (now - b.liveRx) / 1000 : null;
            if (ageS === null || ageS >= LIVE_LATE_S || (b.status && b.status.online === false)) return false;
            if (((b.race && b.race.state) || "idle") === "racing") return false;
            return !(b.live && b.live.sailor_id);
        });
        if (missing.length) {
            st.events.unshift({ unit: "coach", type: "start_blocked", boat: target, missing,
                                ts: new Date(now).toISOString() });
            st.events = st.events.slice(0, MAX_EVENTS);
            context.set("st", st);
            node.warn("start not sent: no sailor on " + missing.join(", "));
            return null;
        }
    }
    if (cmd === "countdown") {
        out.seconds = COUNTDOWN_S.indexOf(Number(c.seconds)) >= 0 ? Number(c.seconds) : 10;
        out.start_at = now + out.seconds * 1000;
    }
    // Remember what we asked each boat that can hear it, to show "no reply"
    const expect = cmd === "stop" ? ["idle", "finished"] : (cmd === "start" ? ["racing"] : ["countdown", "racing"]);
    for (const u of Object.keys(st.boats)) {
        if (target !== "all" && u !== target) continue;
        const b = st.boats[u];
        const ageS = b.liveRx ? (now - b.liveRx) / 1000 : null;
        if (ageS === null || ageS >= LIVE_LATE_S || (b.status && b.status.online === false)) continue;
        const rs = (b.race && b.race.state) || "idle";
        const active = rs === "countdown" || rs === "racing";
        if (cmd === "stop" ? !active : rs === "racing") continue;   // the boat will ignore it
        b.pending = { cmd, at: now, expect };
    }
    st.events.unshift({ unit: "coach", type: "coach_" + cmd, boat: target, seconds: out.seconds,
                        ts: new Date(now).toISOString() });
    st.events = st.events.slice(0, MAX_EVENTS);
    context.set("st", st);
    node.log("coach sent " + JSON.stringify(out));
    return [null, { topic: "sailcoach/race/cmd", payload: out, qos: 1, retain: false }];
}
if (topic === "fleet/clear") {
    for (const u of Object.keys(st.boats)) st.boats[u].trail = [];
    context.set("st", st);
    return trailsOut();
}
if (topic === "fleet/sync") {
    context.set("st", st);
    return trailsOut();
}
if (topic !== "fleet/tick") return null;

// ── Tick: one snapshot of the whole fleet ───────────────────────
const boats = Object.keys(st.boats).sort().map(u => {
    const b = st.boats[u];
    const live = b.live || {};
    const ageS = b.liveRx ? Math.round((now - b.liveRx) / 1000) : null;
    const statusFresh = b.status && now - b.statusRx < STATUS_STALE_S * 1000;
    const s = statusFresh ? b.status : {};
    const offline = (b.status && b.status.online === false) || ageS === null;
    let link = "ok";
    if (offline) link = "offline";
    else if (ageS >= LIVE_LATE_S) link = "lost";
    else if (ageS >= LIVE_OK_S) link = "late";
    const sensorsKnown = !offline && link !== "lost" && statusFresh;
    const sess = b.session || {};
    const race = b.race || {};
    let pending = null;
    if (b.pending) {
        const waited = (now - b.pending.at) / 1000;
        if (waited > PENDING_DROP_S) b.pending = null;
        else pending = { cmd: b.pending.cmd, no_reply: waited > REPLY_WAIT_S };
    }
    return {
        unit: u,
        boat_id: live.boat_id || sess.boat_id || u,
        sailor: live.sailor_id ? (live.sailor || "unknown") : null,   // null = no sailor picked
        link,
        age_s: ageS,
        lat: live.lat, lon: live.lon,
        sog_kn: live.sog_kn, cog_deg: live.cog_deg,
        heading_deg: live.heading_deg, heel_deg: live.heel_deg, pitch_deg: live.pitch_deg,
        boom_deg: live.boom_deg, vane_deg: live.vane_deg,
        source: live.source,
        session_state: sess.state || live.session_state || "stopped",
        session_id: sess.session_id || live.session_id,
        started_at: sess.state === "running" ? sess.started_at : null,
        race_state: race.state || "idle",
        gun_at: race.state === "countdown" ? race.startAt : null,
        pending,
        health: sensorsKnown ? {
            gateway: !!s.gateway_online, hull: !!s.hull_ok, boom: !!s.boom_ok,
            vane: !!s.vane_ok, gps: !!s.gps_fix, gps_source: s.gps_source || null,
            battery_v: Number.isFinite(s.boom_battery_v) ? s.boom_battery_v : null,
            wifi_rssi_dbm: Number.isFinite(s.wifi_rssi_dbm) ? s.wifi_rssi_dbm : null
        } : null
    };
});

context.set("st", st);
const online = boats.filter(b => b.link === "ok" || b.link === "late").length;
node.status({ fill: online ? "green" : "grey", shape: "dot", text: online + " of " + boats.length + " boats live" });
return [{ payload: { type: "fleet", now, boats, events: st.events, countdowns: COUNTDOWN_S, wind: st.wind || null } }, null];
