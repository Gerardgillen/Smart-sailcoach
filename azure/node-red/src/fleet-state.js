// ================================================================
// FLEET STATE - everything the coach page knows about every boat
// ================================================================
// Inputs (all wired into this node):
//   sailcoach/+/live        1 Hz reduced data from each boat's Pi
//   sailcoach/+/status      retained health (Last Will = {"online":false})
//   sailcoach/+/session     retained session state
//   sailcoach/+/event       session_start / session_stop as they happen
//   topic "fleet/tick"      the 1 s inject: send the fleet to the page
//   topic "fleet/sync"      the page asks for everything (page load)
//   topic "fleet/clear"     the page's "Clear trails" button
//
// Output: msg.payload to the "Fleet page" template:
//   { type: "fleet",  now, boats: [...], events: [...] }   every second
//   { type: "trails", trails: { unit01: [[lat, lon], ...], ... } }   on sync / clear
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
                                            session: null, trail: [] };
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
    } else if (kind === "event") {
        st.events.unshift({ unit, type: p.type, by: p.by, ts: p.ts || new Date(now).toISOString(),
                            session_id: p.session_id, duration_s: p.duration_s });
        st.events = st.events.slice(0, MAX_EVENTS);
    }
    context.set("st", st);
    return null;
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
    return {
        unit: u,
        boat_id: live.boat_id || sess.boat_id || u,
        sailor: live.sailor || "unknown",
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
return { payload: { type: "fleet", now, boats, events: st.events } };
