<template>
    <div class="cf">
        <div class="cf-race">
            <span class="cf-race-label">All boats</span>
            <select v-model.number="countdownS" title="Countdown before the gun">
                <option :value="0">Start now</option>
                <option v-for="s in countdowns" :key="s" :value="s">{{ s < 60 ? s + ' s' : (s / 60) + ' min' }} countdown</option>
            </select>
            <button type="button" class="cf-go" @click="startBoat('all')" :disabled="!liveCount || noSailor.length > 0">Start all</button>
            <button type="button" class="cf-stop" @click="stopBoat('all')" :disabled="!anyActive">Stop all</button>
            <span v-if="noSailor.length" class="cf-warn-text">Waiting for a sailor on {{ noSailor.join(', ') }}: pick one on the boat screen.</span>
            <span v-else class="cf-quiet">Boats that are offline when you press a button do not get it.</span>
            <span class="cf-wind">
                <span class="cf-race-label">Wind from</span>
                <input type="number" min="0" max="359" step="1" v-model="windInput" placeholder="°" @keyup.enter="setWind" />°
                <button type="button" class="cf-go" @click="setWind" :disabled="!windValid">Set</button>
                <button type="button" class="cf-plain" @click="clearWind" :disabled="!wind">Clear</button>
                <span class="cf-quiet">{{ wind ? 'Boats use ' + wind.dir_deg + '° when their vane is not working' : 'Not set: boats use their vane' }}</span>
            </span>
        </div>

        <div class="cf-bar">
            <div class="cf-title">
                <span class="cf-count">{{ liveCount }} of {{ boats.length }} boats live</span>
                <span v-if="!boats.length" class="cf-quiet">Waiting for the first boat…</span>
            </div>
            <div class="cf-buttons">
                <button type="button" @click="fitAll" :disabled="!hasPositions">Fit all boats</button>
                <button type="button" @click="clearTrails">Clear trails</button>
            </div>
        </div>

        <div class="cf-map-wrap">
            <div ref="fleetMap" class="cf-map"></div>
            <div v-if="error" class="cf-map-error">{{ error }}</div>
        </div>

        <div class="cf-cards">
            <div v-for="b in boats" :key="b.unit" :class="['cf-card', 'link-' + b.link]"
                 :style="{ borderTopColor: colour(b.unit) }">
                <div class="cf-card-head">
                    <div>
                        <div class="cf-unit"><span class="cf-swatch" :style="{ background: colour(b.unit) }"></span>{{ b.unit.toUpperCase() }}</div>
                        <div class="cf-who"><span v-if="b.sailor">{{ b.sailor }}</span><span v-else class="cf-warn-text">No sailor picked</span> · {{ b.boat_id }}</div>
                    </div>
                    <span :class="['cf-pill', b.link]">{{ linkText(b) }}</span>
                </div>

                <div class="cf-speed">
                    <span class="cf-big">{{ fmt(b.sog_kn, 1) }}</span><span class="cf-unit-label">kn</span>
                    <span v-if="b.source === 'sim'" class="cf-badge">SIM</span>
                </div>

                <div class="cf-grid">
                    <div><label>Heading</label><span>{{ fmt(b.heading_deg, 0) }}°</span></div>
                    <div><label>Heel</label><span>{{ fmt(b.heel_deg, 0) }}°</span></div>
                    <div><label>Boom</label><span>{{ fmt(b.boom_deg, 0) }}°</span></div>
                    <div><label>Wind vane</label><span>{{ fmt(b.vane_deg, 0) }}°</span></div>
                </div>

                <div :class="['cf-session', b.race_state === 'countdown' ? 'count' : (b.session_state === 'running' ? 'on' : '')]">
                    <span>
                        <template v-if="b.race_state === 'countdown'">
                            Gun in <span class="cf-timer">{{ toGun(b.gun_at) }}</span>
                        </template>
                        <template v-else-if="b.session_state === 'running'">
                            Session running <span class="cf-timer">{{ elapsed(b.started_at) }}</span>
                        </template>
                        <template v-else>Session stopped</template>
                    </span>
                    <button v-if="b.race_state === 'countdown'" type="button" class="cf-small cf-stop"
                            @click="stopBoat(b.unit)" :disabled="!reachable(b)">Cancel</button>
                    <button v-else-if="b.session_state === 'running'" type="button" class="cf-small cf-stop"
                            @click="stopBoat(b.unit)" :disabled="!reachable(b)">Stop</button>
                    <button v-else type="button" class="cf-small cf-go"
                            @click="startBoat(b.unit)" :disabled="!reachable(b) || !b.sailor"
                            :title="b.sailor ? '' : 'Pick a sailor on the boat screen first'">Start{{ countdownS ? ' (' + countdownLabel + ')' : '' }}</button>
                </div>
                <div v-if="b.pending" :class="['cf-pending', b.pending.no_reply ? 'bad' : '']">
                    {{ b.pending.no_reply ? 'No reply from the boat to ' + b.pending.cmd : 'Sent ' + b.pending.cmd + ', waiting for the boat…' }}
                </div>

                <div class="cf-health">
                    <template v-if="b.health">
                        <span :class="['cf-dot', b.health.gateway ? 'ok' : 'bad']">Gateway</span>
                        <span :class="['cf-dot', b.health.hull ? 'ok' : 'bad']">Hull</span>
                        <span :class="['cf-dot', b.health.boom ? 'ok' : 'bad']">Boom</span>
                        <span :class="['cf-dot', b.health.vane ? 'ok' : 'bad']">Vane</span>
                        <span :class="['cf-dot', b.health.gps ? (b.health.gps_source === 'sim' ? 'warn' : 'ok') : 'bad']">GPS<span v-if="b.health.gps_source === 'sim'"> (sim)</span></span>
                    </template>
                    <span v-else class="cf-quiet">Sensor health unknown</span>
                </div>
                <div class="cf-foot">
                    <span>Boom battery: <b>{{ b.health && b.health.battery_v !== null ? b.health.battery_v.toFixed(2) + ' V' : 'no data' }}</b></span>
                    <span>Data age: <b>{{ ageText(b.age_s) }}</b></span>
                </div>
            </div>
        </div>

        <div class="cf-events">
            <div class="cf-events-title">Recent events</div>
            <div v-if="!events.length" class="cf-quiet">None yet</div>
            <div v-for="(e, i) in events" :key="i" :class="['cf-event', e.unit === 'coach' ? 'coach' : '']">
                <span class="cf-ev-time">{{ clock(e.ts) }}</span>
                <span class="cf-swatch" :style="{ background: colour(e.unit) }"></span>
                <b>{{ e.unit }}</b> {{ eventText(e) }}
            </div>
        </div>
    </div>
</template>

<script>
export default {
    data() {
        return { boats: [], events: [], error: "", nowMs: Date.now(), countdowns: [10, 30, 60, 180, 300], countdownS: 10, wind: null, windInput: "" };
    },
    computed: {
        liveCount() { return this.boats.filter(b => b.link === "ok" || b.link === "late").length; },
        windValid() { const d = Number(this.windInput); return this.windInput !== "" && Number.isFinite(d) && d >= 0 && d < 360; },
        // online boats that would start but have no sailor picked
        noSailor() {
            return this.boats.filter(b => this.reachable(b) && b.race_state !== "racing" && !b.sailor)
                             .map(b => b.unit.toUpperCase());
        },
        anyActive() { return this.boats.some(b => this.reachable(b) && (b.race_state === "countdown" || b.session_state === "running")); },
        countdownLabel() { const s = this.countdownS; return s < 60 ? s + " s" : (s / 60) + " min"; },
        hasPositions() { return this.boats.some(b => Number.isFinite(b.lat) && Number.isFinite(b.lon)); }
    },
    watch: {
        msg(message) { this.handle(message); }
    },
    async mounted() {
        // Leaflet objects are kept out of Vue's reactive data.
        this.m = { map: null, markers: {}, trails: {}, points: {}, fitted: false, observer: null, disposed: false };
        this.clockId = setInterval(() => { this.nowMs = Date.now(); }, 1000);
        try {
            const L = await this.loadLeaflet();
            const m = this.m;
            if (m.disposed) return;
            m.map = L.map(this.$refs.fleetMap, { zoomControl: true }).setView([53.2950, -6.1300], 14);
            L.tileLayer("https://tile.openstreetmap.org/{z}/{x}/{y}.png", {
                maxZoom: 19,
                attribution: '&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a> contributors'
            }).addTo(m.map);
            m.observer = new ResizeObserver(() => { if (!m.disposed) m.map.invalidateSize({ pan: false }); });
            m.observer.observe(this.$refs.fleetMap);
            if (this.msg) this.handle(this.msg);
            this.send({ topic: "fleet/sync" });   // trails are lost on a page reload
        } catch (err) {
            if (!this.m.disposed) this.error = err.message;
        }
    },
    unmounted() {
        clearInterval(this.clockId);
        const m = this.m;
        if (!m) return;
        m.disposed = true;
        if (m.observer) m.observer.disconnect();
        if (m.map) m.map.remove();
    },
    methods: {
        fmt(v, d) { return typeof v === "number" && Number.isFinite(v) ? v.toFixed(d) : "–"; },
        colour(unit) {
            const palette = ["#1f6feb", "#d1495b", "#2e9e44", "#8e44ad", "#e67e22", "#00838f"];
            const units = this.boats.map(b => b.unit);
            const i = units.indexOf(unit);
            return i < 0 ? "#9aa5b1" : palette[i % palette.length];
        },
        linkText(b) {
            return { ok: "Live", late: "Late", lost: "Lost", offline: "Offline" }[b.link] || b.link;
        },
        ageText(s) {
            if (s === null || s === undefined) return "never";
            if (s < 90) return s + " s";
            if (s < 5400) return Math.round(s / 60) + " min";
            return Math.round(s / 3600) + " h";
        },
        elapsed(startedAt) {
            if (!Number.isFinite(startedAt)) return "";
            const s = Math.max(0, Math.floor((this.nowMs - startedAt) / 1000));
            const h = Math.floor(s / 3600), mm = Math.floor((s % 3600) / 60), ss = s % 60;
            const two = n => String(n).padStart(2, "0");
            return (h ? h + ":" + two(mm) : mm) + ":" + two(ss);
        },
        toGun(gunAt) {
            if (!Number.isFinite(gunAt)) return "";
            const s = Math.max(0, Math.ceil((gunAt - this.nowMs) / 1000));
            return Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0");
        },
        setWind() {
            if (!this.windValid) return;
            this.send({ topic: "fleet/wind", payload: { dir_deg: Number(this.windInput) } });
        },
        clearWind() { this.send({ topic: "fleet/wind", payload: { dir_deg: null } }); this.windInput = ""; },
        reachable(b) { return b.link === "ok" || b.link === "late"; },
        startBoat(boat) {
            const s = this.countdownS;
            const what = boat === "all" ? "every boat" : boat;
            if (boat === "all" && !window.confirm((s ? "Start a " + this.countdownLabel + " countdown for " : "Start ") + what + "?")) return;
            this.send({ topic: "fleet/cmd", payload: s ? { cmd: "countdown", boat, seconds: s } : { cmd: "start", boat } });
        },
        stopBoat(boat) {
            const what = boat === "all" ? "every boat" : boat;
            if (!window.confirm("Stop " + what + "? This ends the session (or cancels the countdown).")) return;
            this.send({ topic: "fleet/cmd", payload: { cmd: "stop", boat } });
        },
        clock(ts) {
            const d = new Date(ts);
            return isNaN(d) ? "" : d.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit", second: "2-digit" });
        },
        eventText(e) {
            if (e.type === "session_start") return "started a session" + (e.by ? " (" + e.by + ")" : "");
            if (e.type === "session_stop") {
                const d = Number.isFinite(e.duration_s) ? " after " + Math.round(e.duration_s / 60) + " min" : "";
                return "stopped its session" + d + (e.by ? " (" + e.by + ")" : "");
            }
            if (e.type === "countdown") return "countdown started" + (Number.isFinite(e.seconds) ? " (" + e.seconds + " s)" : "") + (e.by ? " (" + e.by + ")" : "");
            if (e.type === "countdown_cancel") return "countdown cancelled" + (e.by ? " (" + e.by + ")" : "");
            if (e.type === "start_refused") return "did not start: " + (e.reason || "refused") + (e.by ? " (" + e.by + ")" : "");
            if (e.type === "start_blocked") return "start not sent: no sailor on " + (e.missing || []).join(", ");
            if (e.type.indexOf("coach_") === 0) {
                const to = e.boat === "all" ? "all boats" : e.boat;
                if (e.type === "coach_countdown") return "sent a " + e.seconds + " s countdown to " + to;
                if (e.type === "coach_wind") return e.dir_deg === null ? "cleared the typed-in wind" : "set the wind to " + e.dir_deg + "°";
                return "sent " + e.type.slice(6) + " to " + to;
            }
            return e.type;
        },
        loadLeaflet() {
            if (window.Leaflet && typeof window.Leaflet.map === "function") return Promise.resolve(window.Leaflet);
            if (!window.sailcoachLeafletPromise) {
                const cssReady = new Promise((resolve, reject) => {
                    const css = document.createElement("link");
                    css.rel = "stylesheet";
                    css.href = "https://unpkg.com/leaflet@1.9.4/dist/leaflet.css";
                    css.onload = resolve;
                    css.onerror = () => reject(new Error("Map library failed to load (no internet?)"));
                    document.head.appendChild(css);
                });
                const jsReady = new Promise((resolve, reject) => {
                    const js = document.createElement("script");
                    js.src = "https://unpkg.com/leaflet@1.9.4/dist/leaflet.js";
                    js.onload = () => { window.Leaflet = window.L.noConflict(); resolve(window.Leaflet); };
                    js.onerror = () => reject(new Error("Map library failed to load (no internet?)"));
                    document.head.appendChild(js);
                });
                window.sailcoachLeafletPromise = Promise.all([cssReady, jsReady])
                    .then(r => r[1])
                    .catch(err => { window.sailcoachLeafletPromise = null; throw err; });
            }
            return window.sailcoachLeafletPromise;
        },
        handle(message) {
            const p = message && message.payload;
            if (!p || typeof p !== "object") return;
            if (p.type === "fleet") {
                this.boats = Array.isArray(p.boats) ? p.boats : [];
                this.events = Array.isArray(p.events) ? p.events : [];
                if (Array.isArray(p.countdowns) && p.countdowns.length) this.countdowns = p.countdowns;
                this.wind = p.wind || null;
                this.drawFleet();
            } else if (p.type === "trails") {
                const m = this.m;
                if (!m) return;
                m.points = {};
                for (const u of Object.keys(p.trails || {})) m.points[u] = p.trails[u].slice();
                this.drawFleet();
            }
        },
        drawFleet() {
            const m = this.m, L = window.Leaflet;
            if (!m || !m.map || !L) return;
            const seen = {};
            for (const b of this.boats) {
                seen[b.unit] = true;
                const col = this.colour(b.unit);
                const pts = m.points[b.unit] || (m.points[b.unit] = []);
                const hasPos = Number.isFinite(b.lat) && Number.isFinite(b.lon);
                if (hasPos && (b.link === "ok" || b.link === "late")) {
                    const prev = pts[pts.length - 1];
                    if (!prev || prev[0] !== b.lat || prev[1] !== b.lon) {
                        pts.push([b.lat, b.lon]);
                        if (pts.length > 1200) pts.shift();
                    }
                }
                if (!m.trails[b.unit]) m.trails[b.unit] = L.polyline([], { color: col, weight: 3, opacity: 0.8 }).addTo(m.map);
                m.trails[b.unit].setStyle({ color: col });
                m.trails[b.unit].setLatLngs(pts);

                if (!hasPos) continue;
                const grey = b.link === "lost" || b.link === "offline";
                const rot = Number.isFinite(b.heading_deg) ? b.heading_deg : (Number.isFinite(b.cog_deg) ? b.cog_deg : 0);
                const fill = grey ? "#9aa5b1" : col;
                const html = '<svg viewBox="-12 -16 24 32" width="24" height="32" style="transform: rotate(' + rot + 'deg)">'
                    + '<path d="M0,-15 C8,-6 8,8 6,14 L-6,14 C-8,8 -8,-6 0,-15 Z" fill="' + fill + '" stroke="#102a43" stroke-width="1.5"/>'
                    + '<line x1="0" y1="-12" x2="0" y2="10" stroke="#fff" stroke-width="1.2"/></svg>';
                const icon = L.divIcon({ html, className: "cf-boat-icon", iconSize: [24, 32], iconAnchor: [12, 16] });
                const pos = [b.lat, b.lon];
                if (!m.markers[b.unit]) {
                    m.markers[b.unit] = L.marker(pos, { icon, keyboard: false }).addTo(m.map)
                        .bindTooltip(b.unit, { permanent: true, direction: "right", offset: [12, 0], className: "cf-tip" });
                } else {
                    m.markers[b.unit].setLatLng(pos);
                    m.markers[b.unit].setIcon(icon);
                }
            }
            // a boat that disappeared from the list (Node-RED restarted)
            for (const u of Object.keys(m.markers)) {
                if (!seen[u]) { m.markers[u].remove(); delete m.markers[u]; }
            }
            if (!m.fitted && this.hasPositions) { this.fitAll(); m.fitted = true; }
        },
        fitAll() {
            const m = this.m, L = window.Leaflet;
            if (!m || !m.map || !L) return;
            const pts = this.boats.filter(b => Number.isFinite(b.lat) && Number.isFinite(b.lon)).map(b => [b.lat, b.lon]);
            if (!pts.length) return;
            if (pts.length === 1) m.map.setView(pts[0], 16);
            else m.map.fitBounds(L.latLngBounds(pts).pad(0.3), { maxZoom: 17 });
        },
        clearTrails() { this.send({ topic: "fleet/clear" }); }
    }
};
</script>

<style>
.cf-warn-text { color: #d97706; font-weight: 600; }
.cf { font: 14px/1.35 system-ui, sans-serif; color: #102a43; }
.cf-race { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 10px; padding: 8px 10px; background: #fff; border: 1px solid #d0d7de; border-radius: 8px; }
.cf-race-label { font-weight: 700; }
.cf-wind { display: inline-flex; align-items: center; gap: 6px; flex-wrap: wrap; margin-left: auto; }
.cf-wind input { width: 64px; font: 600 13px/1 system-ui, sans-serif; padding: 7px 6px; border-radius: 6px; border: 1px solid #9aa5b1; }
.cf-race .cf-plain { background: #fff; color: #102a43; border: 1px solid #9aa5b1; }
.cf-race select { font: 600 13px/1 system-ui, sans-serif; padding: 7px 8px; border-radius: 6px; border: 1px solid #9aa5b1; background: #fff; color: #102a43; }
.cf-race button, .cf-small { font: 700 13px/1 system-ui, sans-serif; padding: 8px 14px; border-radius: 6px; border: none; color: #fff; cursor: pointer; }
.cf-small { padding: 5px 10px; font-size: 12px; }
.cf-go { background: #2e9e44; }
.cf-stop { background: #d64545; }
.cf-race button:disabled, .cf-small:disabled { opacity: 0.4; cursor: default; }
.cf-bar { display: flex; justify-content: space-between; align-items: center; gap: 12px; margin-bottom: 10px; flex-wrap: wrap; }
.cf-count { font-weight: 700; font-size: 16px; margin-right: 10px; }
.cf-quiet { color: #829ab1; }
.cf-buttons { display: flex; gap: 6px; }
.cf-buttons button {
    font: 600 13px/1 system-ui, sans-serif; padding: 8px 12px; border-radius: 6px;
    border: 1px solid #9aa5b1; background: #fff; color: #102a43; cursor: pointer;
}
.cf-buttons button:disabled { opacity: 0.5; cursor: default; }
.cf-map-wrap { position: relative; }
.cf-map { height: 480px; width: 100%; border-radius: 8px; isolation: isolate; }
.cf-map-error { position: absolute; top: 10px; left: 50px; z-index: 1000; background: #fff; color: #c62828; padding: 6px 10px; border-radius: 6px; }
.cf-boat-icon { background: none; border: none; }
.cf-boat-icon svg { display: block; transform-origin: 50% 50%; }
.cf-tip { font-weight: 700; padding: 1px 5px; }

.cf-cards { display: grid; grid-template-columns: repeat(auto-fill, minmax(270px, 1fr)); gap: 12px; margin-top: 12px; }
.cf-card { border: 1px solid #d0d7de; border-top: 5px solid #1f6feb; border-radius: 8px; padding: 12px; background: #fff; }
.cf-card.link-lost, .cf-card.link-offline { opacity: 0.6; }
.cf-card-head { display: flex; justify-content: space-between; align-items: flex-start; }
.cf-unit { font-weight: 800; font-size: 16px; letter-spacing: 0.5px; display: flex; align-items: center; }
.cf-who { color: #486581; font-size: 13px; }
.cf-swatch { display: inline-block; width: 10px; height: 10px; border-radius: 50%; margin-right: 6px; }
.cf-pill { font-weight: 700; font-size: 12px; padding: 2px 8px; border-radius: 10px; color: #fff; background: #9aa5b1; }
.cf-pill.ok { background: #2e9e44; }
.cf-pill.late { background: #e6a700; }
.cf-pill.lost { background: #d64545; }
.cf-speed { margin: 8px 0 4px; display: flex; align-items: baseline; gap: 4px; }
.cf-big { font-size: 40px; font-weight: 800; line-height: 1; }
.cf-unit-label { color: #486581; font-weight: 600; }
.cf-badge { margin-left: 6px; padding: 1px 6px; border-radius: 4px; background: #f5a623; color: #fff; font-weight: 700; font-size: 12px; }
.cf-grid { display: grid; grid-template-columns: repeat(4, 1fr); gap: 4px; margin: 6px 0; }
.cf-grid div { display: flex; flex-direction: column; }
.cf-grid label { font-size: 11px; color: #829ab1; text-transform: uppercase; letter-spacing: 0.3px; }
.cf-grid span { font-size: 18px; font-weight: 700; }
.cf-session { display: flex; justify-content: space-between; align-items: center; gap: 6px; margin: 6px 0; padding: 6px 8px; border-radius: 6px; background: #f0f4f8; color: #486581; font-weight: 600; }
.cf-session.on { background: #e3f4e6; color: #1b6e2e; }
.cf-session.count { background: #fff4d6; color: #8a5a00; }
.cf-pending { font-size: 12px; color: #486581; margin: -2px 0 4px; }
.cf-pending.bad { color: #c62828; font-weight: 600; }
.cf-event.coach { color: #486581; }
.cf-timer { font-variant-numeric: tabular-nums; font-weight: 800; margin-left: 4px; }
.cf-health { display: flex; flex-wrap: wrap; gap: 4px 10px; margin-top: 6px; font-size: 13px; }
.cf-dot::before { content: ""; display: inline-block; width: 9px; height: 9px; border-radius: 50%; margin-right: 4px; background: #9aa5b1; }
.cf-dot.ok::before { background: #2e9e44; }
.cf-dot.warn::before { background: #e6a700; }
.cf-dot.bad::before { background: #d64545; }
.cf-foot { display: flex; justify-content: space-between; margin-top: 6px; font-size: 13px; color: #486581; }
.cf-events { margin-top: 14px; }
.cf-events-title { font-weight: 700; margin-bottom: 4px; }
.cf-event { font-size: 13px; padding: 2px 0; display: flex; align-items: center; gap: 4px; }
.cf-ev-time { color: #829ab1; font-variant-numeric: tabular-nums; margin-right: 6px; }
</style>
