// ================================================================
// SAILORS - the master list of sailors, kept on the coach's VM
// ================================================================
// The coach adds sailors on the Sailors page (full name, email, role).
// The user_id and the date added are made here. The whole list is sent
// retained on sailcoach/users, so every boat (also one that comes online
// later) copies it into its own Postgres users table with the same user_id,
// and its screen's sailor picker shows it. Each boat answers on
// sailcoach/<unit>/users/synced (retained).
//
// "Copy from boat" asks a boat for the users already in its Postgres
// (added in pgAdmin before this page existed) and adds them here, keeping
// their user_id.
//
// The list is kept in the "file" context store (see settings.js), so it
// survives a restart. If that store is missing, the retained sailcoach/users
// message on the broker brings it back.
//
// Inputs (all wired into this node):
//   from the Sailors page:
//     topic "sailors/sync"     page opened: send the list and the boats
//     topic "sailors/add"      {full_name, email, role}
//     topic "sailors/import"   {unit}                  copy the users from that boat
//   sailcoach/users            the retained list (own echo, or the backup after a restart)
//   sailcoach/+/users/synced   a boat's copy result
//   sailcoach/+/response/+     a boat's answer to "users" (others are ignored)
//   {type:"fleet"} from "Fleet state": which boats exist and are live
//   topic "fleet/tick"         1 s: give up on requests after REPLY_WAIT_S
//
// Output 1: to the Sailors page, one {type:"bundle", items:[...]} per event, items:
//   {type:"users", version, users:[{user_id, full_name, email, role, created_at}]}
//   {type:"boats", boats:[{unit, link, sync:{version, count, copied, clashes, max_user_id, error, at}}]}
//   {type:"added", user} / {type:"imported", unit, added, clashes}
//   {type:"pending", unit, what} / {type:"failed", unit, what, error}
// Output 2: MQTT: sailcoach/users (retained) and sailcoach/<unit>/request

const REPLY_WAIT_S = 20;
const ROLES = ["sailor", "coach", "admin"];
const STORE = "file";

const now = Date.now();
const topic = String(msg.topic || "");
let p = msg.payload;
if (typeof p === "string") { try { p = JSON.parse(p); } catch (e) { p = null; } }

const db = context.get("db", STORE) || { version: 0, users: [] };
const st = context.get("st") || { boats: [], sync: {}, pending: {} };

const toPage = [];
const toMqtt = [];
const page = o => toPage.push(o);
let dbChanged = false;

function done() {
    if (dbChanged) context.set("db", db, STORE);
    context.set("st", st);
    node.status({ fill: "green", shape: "dot", text: db.users.length + " users, " +
                  Object.keys(st.pending).length + " waiting" });
    if (!toPage.length && !toMqtt.length) return null;
    // One message per event: the page's msg watcher can miss messages sent together
    return [toPage.length ? { payload: { type: "bundle", items: toPage } } : null,
            toMqtt.length ? toMqtt : null];
}
const usersItem = () => ({ type: "users", version: db.version, users: db.users });
function boatsItem() {
    const units = new Set(st.boats.map(b => b.unit).concat(Object.keys(st.sync)));
    const link = u => (st.boats.find(b => b.unit === u) || {}).link || "offline";
    return { type: "boats", boats: [...units].sort().map(u => ({ unit: u, link: link(u), sync: st.sync[u] || null })) };
}
function publish() {
    db.version = Math.max(now, db.version + 1);
    dbChanged = true;
    toMqtt.push({ topic: "sailcoach/users", qos: 1, retain: true,
                  payload: { version: db.version, t: now, users: db.users } });
    page(usersItem());
}
// The next user_id: above every id in the list and every id any boat has in its
// own Postgres (a sailor added there in pgAdmin), so a new sailor never takes
// the number of someone already on a boat.
function nextId() {
    let max = 0;
    for (const u of db.users) max = Math.max(max, u.user_id);
    for (const s of Object.values(st.sync)) if (Number.isInteger(s.max_user_id)) max = Math.max(max, s.max_user_id);
    return max + 1;
}
const clean = s => String(s == null ? "" : s).replace(/\s+/g, " ").trim();
const emailOk = e => /^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(e);
const sameEmail = (a, b) => a.toLowerCase() === b.toLowerCase();
const validUnit = u => typeof u === "string" && /^[A-Za-z0-9_-]{1,40}$/.test(u);
function toUser(r) {
    const u = {
        user_id: Number(r.user_id), full_name: clean(r.full_name).slice(0, 100),
        email: clean(r.email).slice(0, 150), role: ROLES.includes(r.role) ? r.role : "sailor",
        created_at: Number.isFinite(Number(r.created_at)) ? Math.round(Number(r.created_at)) : now
    };
    return Number.isInteger(u.user_id) && u.user_id > 0 && u.full_name && emailOk(u.email) ? u : null;
}

// ── The fleet snapshot from Fleet state (1 s) ────────────────────
if (p && p.type === "fleet" && Array.isArray(p.boats)) {
    const boats = p.boats.map(b => ({ unit: b.unit, link: b.link }));
    if (JSON.stringify(boats) !== JSON.stringify(st.boats)) { st.boats = boats; page(boatsItem()); }
    return done();
}

// ── The retained list: restore it if this server lost its own ───
if (topic === "sailcoach/users") {
    if (p && Array.isArray(p.users) && Number(p.version) > db.version) {
        db.users = p.users.map(toUser).filter(Boolean);
        db.version = Number(p.version);
        dbChanged = true;
        node.log("sailor list restored from the broker (" + db.users.length + " users)");
        page(usersItem());
    }
    return done();
}

const parts = topic.split("/");

// ── A boat copied the list (or failed to) ────────────────────────
if (parts[0] === "sailcoach" && parts[2] === "users" && parts[3] === "synced" && validUnit(parts[1])) {
    if (p && typeof p === "object") {
        st.sync[parts[1]] = {
            version: Number(p.version) || 0, count: Number(p.count) || 0, copied: Number(p.copied) || 0,
            clashes: Array.isArray(p.clashes) ? p.clashes.slice(0, 20) : [],
            max_user_id: Number.isInteger(Number(p.max_user_id)) ? Number(p.max_user_id) : null,
            error: p.error ? String(p.error).slice(0, 200) : null, at: now
        };
    } else {
        delete st.sync[parts[1]];                     // retained message cleared
    }
    page(boatsItem());
    return done();
}

// ── A boat's answer to "users" (Copy from boat) ──────────────────
if (parts[0] === "sailcoach" && parts[2] === "response" && p && typeof p === "object") {
    const pend = st.pending[parts[3]];
    if (!pend) return done();                         // a Sessions answer, or late
    delete st.pending[parts[3]];
    if (!p.ok) {
        page({ type: "failed", unit: pend.unit, what: "import", error: String(p.error || "the boat could not answer") });
        return done();
    }
    const added = [], clashes = [];
    for (const r of Array.isArray(p.users) ? p.users : []) {
        const u = toUser(r);
        if (!u) continue;
        const byId = db.users.find(x => x.user_id === u.user_id);
        const byEmail = db.users.find(x => sameEmail(x.email, u.email));
        if (byId && byEmail === byId) continue;       // already here
        if (byId || byEmail) {
            const other = byId || byEmail;
            clashes.push(u.full_name + " <" + u.email + "> is user " + u.user_id + " on " + pend.unit +
                         ", but here user " + other.user_id + " is " + other.full_name + " <" + other.email + ">");
            continue;
        }
        db.users.push(u);
        added.push(u);
    }
    db.users.sort((a, b) => a.user_id - b.user_id);
    if (added.length) publish();
    page({ type: "imported", unit: pend.unit, added: added.length, clashes });
    return done();
}

// ── Buttons on the Sailors page ──────────────────────────────────
if (topic === "sailors/sync") {
    page(usersItem());
    page(boatsItem());
    return done();
}
if (topic === "sailors/add" && p && typeof p === "object") {
    const full_name = clean(p.full_name), email = clean(p.email);
    const role = ROLES.includes(p.role) ? p.role : "sailor";
    let error = "";
    if (!full_name) error = "Type the sailor's full name.";
    else if (full_name.length > 100) error = "The name is too long (100 characters at most).";
    else if (!emailOk(email)) error = "That email address does not look right.";
    else if (email.length > 150) error = "The email is too long (150 characters at most).";
    else {
        const taken = db.users.find(x => sameEmail(x.email, email));
        if (taken) error = email + " is already used by " + taken.full_name + " (user " + taken.user_id + ").";
    }
    if (error) { page({ type: "failed", what: "add", error }); return done(); }
    const user = { user_id: nextId(), full_name, email, role, created_at: now };
    db.users.push(user);
    publish();
    page({ type: "added", user });
    return done();
}
if (topic === "sailors/import" && p && validUnit(p.unit)) {
    const reqId = now.toString(36) + Math.random().toString(36).slice(2, 6);
    st.pending[reqId] = { unit: p.unit, at: now };
    toMqtt.push({ topic: "sailcoach/" + p.unit + "/request", qos: 1, retain: false,
                  payload: { req_id: reqId, type: "users" } });
    page({ type: "pending", unit: p.unit, what: "import" });
    return done();
}

// ── Tick: requests that got no answer ────────────────────────────
if (topic === "fleet/tick") {
    for (const id of Object.keys(st.pending)) {
        const pend = st.pending[id];
        if (now - pend.at > REPLY_WAIT_S * 1000) {
            delete st.pending[id];
            page({ type: "failed", unit: pend.unit, what: "import",
                   error: "no answer from " + pend.unit + " after " + REPLY_WAIT_S + " s (is it online, with the new flow?)" });
        }
    }
}
return done();
