// ─────────────────────────────────────────────────────────────────
//  Node-RED function: "True boom angle"
//
//  Inputs (wire all of these into this node):
//    topic nicla/01/orientation  payload {qw,qx,qy,qz,...}  ← boat Nicla
//    topic nicla/01/boom         payload {qw,qx,qy,qz,...}  ← boom Nicla
//    topic nicla/01/status       payload {...}               ← link health
//    topic "tare_boom"   → boom is on the centreline NOW (store zero)
//    topic "level_boat"  → boat is sitting level NOW (store heel/pitch zero)
//    topic "reset"       → clear both calibrations
//
//  Output: msg.payload = { heading, roll, pitch, boom, ... } for the widget
// ─────────────────────────────────────────────────────────────────

// ── Settings you may need to change after the bench test ─────────
const FORWARD_AXIS   = 'x';  // which NiclaMain axis points to the bow: 'x','-x','y','-y'
const HEADING_OFFSET = 0;    // deg added to heading (mounting error / declination; Kinsale ≈ -3)
const BOOM_SIGN      = 1;    // set to -1 if boom-to-starboard shows as negative
const HEEL_SIGN      = 1;    // set to -1 if heeling to starboard shows as negative
const PITCH_SIGN     = 1;    // set to -1 if bow-up shows as negative
const STALE_MS       = 3000; // sensor counts as offline after this long

// ── Quaternion maths (w,x,y,z) ───────────────────────────────────
const mul = (a, b) => ({
    w: a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z,
    x: a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
    y: a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
    z: a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w });
const conj = q => ({ w: q.w, x: -q.x, y: -q.y, z: -q.z });
const norm = q => { const n = Math.hypot(q.w, q.x, q.y, q.z) || 1;
                    return { w: q.w/n, x: q.x/n, y: q.y/n, z: q.z/n }; };
const rotate = (q, v) => { const r = mul(mul(q, { w: 0, ...v }), conj(q));
                           return { x: r.x, y: r.y, z: r.z }; };
const wrap180 = a => ((a % 360) + 540) % 360 - 180;
const wrap360 = a => ((a % 360) + 360) % 360;
const DEG = 180 / Math.PI;
const AXES = { x: {x:1,y:0,z:0}, '-x': {x:-1,y:0,z:0}, y: {x:0,y:1,z:0}, '-y': {x:0,y:-1,z:0} };
const UP = { x: 0, y: 0, z: 1 };
const cross = (a, b) => ({ x: a.y*b.z - a.z*b.y, y: a.z*b.x - a.x*b.z, z: a.x*b.y - a.y*b.x });
const toQ = p => (p && [p.qw, p.qx, p.qy, p.qz].every(Number.isFinite))
                 ? norm({ w: p.qw, x: p.qx, y: p.qy, z: p.qz }) : null;

// ── Store incoming data ──────────────────────────────────────────
const now = Date.now();
const st = context.get('st') || { boat: null, boom: null, tBoat: 0, tBoom: 0, link: null };
const cal = flow.get('boomCal') || { tare: null, heel0: 0, pitch0: 0 };
const topic = msg.topic || '';

if (topic.endsWith('/orientation')) { st.boat = toQ(msg.payload); st.tBoat = now; }
else if (topic.endsWith('/boom'))   { st.boom = toQ(msg.payload); st.tBoom = now; }
else if (topic.endsWith('/status')) { st.link = msg.payload; context.set('st', st); return null; }
context.set('st', st);

// ── Attitude of the boat (heading / heel / pitch) ────────────────
function attitude(qb) {
    const fwdS = AXES[FORWARD_AXIS] || AXES.x;   // bow axis in sensor frame
    const stbdS = cross(fwdS, UP);                // starboard axis in sensor frame
    const f = rotate(qb, fwdS);                   // bow direction in world (ENU)
    const s = rotate(qb, stbdS);
    return {
        heading: wrap360(Math.atan2(f.x, f.y) * DEG + HEADING_OFFSET), // 0=N, 90=E
        pitch:   PITCH_SIGN * Math.asin(Math.max(-1, Math.min(1, f.z))) * DEG, // + = bow up
        heel:    HEEL_SIGN * -Math.asin(Math.max(-1, Math.min(1, s.z))) * DEG  // + = to stbd
    };
}

// ── True boom angle ──────────────────────────────────────────────
// rel = boom orientation expressed in the BOAT's frame (removes heading,
// heel and pitch). After the tare, rel * conj(tare) is a pure rotation
// about the mast; its twist about the boat's "up" axis is the boom angle.
function relBoom(qb, qm) { return mul(conj(qb), qm); }
function boomAngle(qb, qm, tare) {
    let d = relBoom(qb, qm);
    if (tare) d = mul(d, conj(tare));
    return wrap180(2 * Math.atan2(d.z, d.w) * DEG);   // twist about z
}

// ── Calibration commands ─────────────────────────────────────────
if (topic === 'tare_boom') {
    if (!st.boat || !st.boom) { node.warn('Tare needs data from BOTH Niclas'); return null; }
    cal.tare = relBoom(st.boat, st.boom);
    flow.set('boomCal', cal);
    node.status({ fill: 'green', shape: 'dot', text: 'boom tared' });
} else if (topic === 'level_boat') {
    if (!st.boat) { node.warn('Level needs NiclaMain data'); return null; }
    const a = attitude(st.boat);
    cal.heel0 = a.heel; cal.pitch0 = a.pitch;
    flow.set('boomCal', cal);
    node.status({ fill: 'green', shape: 'dot', text: 'boat levelled' });
} else if (topic === 'reset') {
    flow.set('boomCal', { tare: null, heel0: 0, pitch0: 0 });
    node.status({ fill: 'yellow', shape: 'ring', text: 'calibration cleared' });
    return null;
}

// Only send to the widget when the boat sample (or a command) arrives,
// so the UI updates at the boat-sensor rate and not twice as often.
if (!st.boat || topic.endsWith('/boom')) return null;

const a = attitude(st.boat);
const boatOk = now - st.tBoat < STALE_MS;
const boomOk = !!st.boom && now - st.tBoom < STALE_MS;
const boom = st.boom ? BOOM_SIGN * boomAngle(st.boat, st.boom, cal.tare) : null;

msg.payload = {
    heading: +a.heading.toFixed(1),
    heel:    +(a.heel  - cal.heel0).toFixed(1),
    pitch:   +(a.pitch - cal.pitch0).toFixed(1),
    boom:    boom === null ? null : +boom.toFixed(1),
    boomTared: !!cal.tare,
    boatOk, boomOk,
    link: st.link
};
node.status({ fill: boomOk ? 'green' : 'red', shape: 'dot',
              text: `hdg ${msg.payload.heading}  boom ${boom === null ? '-' : msg.payload.boom}${cal.tare ? '' : ' (not tared)'}` });
return msg;
