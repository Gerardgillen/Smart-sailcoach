// ================================================================
// SESSIONS - the coach asks a boat for its past sessions
// ================================================================
// The data stays on each boat (InfluxDB on its Pi). This node sends a
// request when the coach presses a button, and passes the answer to the
// Sessions page. Answers are kept here too, so a page reload or switching
// boats shows the last answer at once.
//
// Inputs (all wired into this node):
//   from the Sessions page:
//     topic "sessions/sync"    page opened: send the boats and what is cached
//     topic "sessions/list"    {unit}                         ask for the session list
//     topic "sessions/detail"  {unit, session_id, from, to}   ask for one session's 10 s points
//   sailcoach/+/response/+     the boat's answer (see the Pi's "Session request")
//   {type:"fleet"} from "Fleet state": which boats exist and are live
//   topic "fleet/tick"         1 s: give up on requests after REPLY_WAIT_S
//
// Output 1: to the Sessions page, one {type:"bundle", items:[...]} per event, items:
//   {type:"boats", boats:[{unit, link, sailor}]}
//   {type:"list", unit, fetched_at, sessions, running}
//   {type:"detail", unit, session_id, fetched_at, fields, points}
//   {type:"pending", unit, what} / {type:"failed", unit, what, error}
// Output 2: MQTT to the boat, sailcoach/<unit>/request (not retained)

const REPLY_WAIT_S = 20;
const MAX_DETAILS = 12;            // cached session charts

const now = Date.now();
const topic = String(msg.topic || "");
const st = context.get("st") || { boats: [], lists: {}, details: [], pending: {} };
let p = msg.payload;
if (typeof p === "string") { try { p = JSON.parse(p); } catch (e) { p = null; } }

const toPage = [];
const toBoat = [];
const page = o => toPage.push({ payload: o });
function done() {
    context.set("st", st);
    if (!toPage.length && !toBoat.length) return null;
    // One message per event: the page's msg watcher can miss messages sent together
    return [toPage.length ? { payload: { type: "bundle", items: toPage.map(m => m.payload) } } : null,
            toBoat.length ? toBoat : null];
}
function ask(unit, body, what) {
    const reqId = now.toString(36) + Math.random().toString(36).slice(2, 6);
    st.pending[reqId] = { unit, what, at: now, session_id: body.session_id || null };
    toBoat.push({ topic: "sailcoach/" + unit + "/request", qos: 1, retain: false,
                  payload: Object.assign({ req_id: reqId }, body) });
    page({ type: "pending", unit, what, session_id: body.session_id || null });
}
const validUnit = u => typeof u === "string" && /^[A-Za-z0-9_-]{1,40}$/.test(u);

// ── The fleet snapshot from Fleet state (1 s) ────────────────────
if (p && p.type === "fleet" && Array.isArray(p.boats)) {
    const boats = p.boats.map(b => ({ unit: b.unit, link: b.link, sailor: b.sailor }));
    if (JSON.stringify(boats) !== JSON.stringify(st.boats)) { st.boats = boats; page({ type: "boats", boats }); }
    return done();
}

// ── Answers from the boats ───────────────────────────────────────
const parts = topic.split("/");
if (parts[0] === "sailcoach" && parts[2] === "response" && p && typeof p === "object") {
    const reqId = parts[3];
    const pend = st.pending[reqId];
    if (!pend) return done();                         // late, or asked by another coach server
    delete st.pending[reqId];
    if (!p.ok) {
        page({ type: "failed", unit: pend.unit, what: pend.what, session_id: pend.session_id,
               error: String(p.error || "the boat could not answer") });
    } else if (pend.what === "list") {
        st.lists[pend.unit] = { type: "list", unit: pend.unit, fetched_at: now,
                                sessions: Array.isArray(p.sessions) ? p.sessions : [], running: p.running || null };
        page(st.lists[pend.unit]);
    } else {
        const d = { type: "detail", unit: pend.unit, session_id: p.session_id, fetched_at: now,
                    fields: p.fields || [], points: Array.isArray(p.points) ? p.points : [] };
        st.details = [d].concat(st.details.filter(x => !(x.unit === d.unit && x.session_id === d.session_id)))
                        .slice(0, MAX_DETAILS);
        page(d);
    }
    return done();
}

// ── Buttons on the Sessions page ─────────────────────────────────
if (topic === "sessions/sync") {
    page({ type: "boats", boats: st.boats });
    for (const u of Object.keys(st.lists)) page(st.lists[u]);
    return done();
}
if (topic === "sessions/list" && p && validUnit(p.unit)) {
    const cached = st.lists[p.unit];
    if (cached && !p.refresh) page(cached);
    ask(p.unit, { type: "sessions", days: 365 }, "list");
    return done();
}
if (topic === "sessions/detail" && p && validUnit(p.unit) && typeof p.session_id === "string") {
    const cached = st.details.find(x => x.unit === p.unit && x.session_id === p.session_id);
    if (cached) { page(cached); return done(); }      // a finished session never changes
    ask(p.unit, { type: "session", session_id: p.session_id, from: p.from, to: p.to }, "detail");
    return done();
}

// ── Tick: requests that got no answer ────────────────────────────
if (topic === "fleet/tick") {
    for (const id of Object.keys(st.pending)) {
        const pend = st.pending[id];
        if (now - pend.at > REPLY_WAIT_S * 1000) {
            delete st.pending[id];
            page({ type: "failed", unit: pend.unit, what: pend.what, session_id: pend.session_id,
                   error: "no answer from " + pend.unit + " after " + REPLY_WAIT_S + " s (is it online, with the new flow?)" });
        }
    }
    node.status({ fill: Object.keys(st.pending).length ? "blue" : "grey", shape: "dot",
                  text: Object.keys(st.pending).length + " waiting, " + Object.keys(st.lists).length + " boats cached" });
}
return done();
