<template>
    <div class="cs">
        <div class="cs-bar">
            <label class="cs-label" for="cs-boat">Boat</label>
            <select id="cs-boat" v-model="unit" @change="pick">
                <option v-if="!boats.length" value="">No boats seen yet</option>
                <option v-for="b in boats" :key="b.unit" :value="b.unit">
                    {{ b.unit }}{{ b.link === 'ok' || b.link === 'late' ? '' : ' (' + b.link + ')' }}
                </option>
            </select>
            <button type="button" class="cs-go" @click="getList" :disabled="!unit || busy(unit, 'list')">
                {{ busy(unit, 'list') ? 'Asking…' : 'Get sessions' }}
            </button>
            <template v-if="list && sailors.length">
                <label class="cs-label" for="cs-sailor">Sailor</label>
                <select id="cs-sailor" v-model="sailorFilter">
                    <option value="">All sailors</option>
                    <option v-for="n in sailors" :key="n" :value="n">{{ n }}</option>
                </select>
            </template>
            <span v-if="list && !busy(unit, 'list')" class="cs-quiet">Fetched {{ ago(list.fetched_at) }}</span>
            <span v-if="busy(unit, 'list')" class="cs-quiet">Asking {{ unit }} for its sessions…</span>
        </div>
        <div v-if="error" class="cs-error">{{ error }}</div>
        <div v-if="unit && !online(unit)" class="cs-warn">{{ unit }} is not online, so it cannot answer. Cached answers are still shown.</div>

        <div v-if="list" class="cs-list">
            <div v-if="list.running" class="cs-running">
                Session running now: <b>{{ list.running.session_id }}</b>, started {{ when(list.running.started_at) }}.
                It is listed here once it stops.
            </div>
            <div v-if="!list.sessions.length" class="cs-quiet">No finished sessions on {{ list.unit }} in the last year.</div>
            <div v-else-if="!shown.length" class="cs-quiet">No sessions by {{ sailorFilter }} on {{ list.unit }}.</div>
            <table v-if="shown.length" class="cs-table">
                <thead>
                    <tr>
                        <th>Started</th><th>Length</th><th>Distance</th><th>Avg speed</th><th>Top speed</th>
                        <th>Avg heel</th><th>Max heel</th><th>Sailor</th><th></th>
                    </tr>
                </thead>
                <tbody>
                    <tr v-for="s in shown" :key="s.session_id"
                        :class="{ sel: detail && detail.session_id === s.session_id }">
                        <td>{{ when(s.started_at || s.ended_at) }}</td>
                        <td>{{ length(s.duration_s) }}</td>
                        <td>{{ fmt(s.distance_nm, 2) }} nm</td>
                        <td>{{ fmt(s.avg_speed_kn, 1) }} kn</td>
                        <td>{{ fmt(s.max_speed_kn, 1) }} kn</td>
                        <td>{{ fmt(s.avg_heel_deg, 0) }}°</td>
                        <td>{{ fmt(s.max_heel_deg, 0) }}°</td>
                        <td>{{ s.sailor || 'unknown' }}</td>
                        <td>
                            <button type="button" class="cs-small" @click="view(s)" :disabled="busy(list.unit, 'detail', s.session_id)">
                                {{ busy(list.unit, 'detail', s.session_id) ? 'Asking…' : 'View' }}
                            </button>
                        </td>
                    </tr>
                </tbody>
            </table>
        </div>
        <div v-else-if="unit && !busy(unit, 'list')" class="cs-quiet cs-hint">
            Press <b>Get sessions</b> to ask {{ unit }} for its sessions. The data stays on the boat until you ask.
        </div>

        <div v-if="detail" class="cs-detail">
            <div class="cs-detail-head">
                <div>
                    <div class="cs-title">{{ detail.unit }} · {{ detail.session_id }}</div>
                    <div v-if="summary" class="cs-quiet">
                        {{ when(summary.started_at) }}, {{ length(summary.duration_s) }}, {{ summary.sailor || 'unknown' }}
                    </div>
                </div>
                <div class="cs-buttons">
                    <button type="button" class="cs-small cs-plain" @click="downloadCsv" :disabled="!detail.points.length">Download CSV</button>
                    <button type="button" class="cs-small cs-plain" @click="detail = null">Close</button>
                </div>
            </div>
            <div v-if="summary" class="cs-figures">
                <div><label>Distance</label><span>{{ fmt(summary.distance_nm, 2) }} nm</span></div>
                <div><label>Avg speed</label><span>{{ fmt(summary.avg_speed_kn, 1) }} kn</span></div>
                <div><label>Top speed</label><span>{{ fmt(summary.max_speed_kn, 1) }} kn</span></div>
                <div><label>Avg heel</label><span>{{ fmt(summary.avg_heel_deg, 0) }}°</span></div>
                <div><label>Max heel</label><span>{{ fmt(summary.max_heel_deg, 0) }}°</span></div>
            </div>
            <div v-if="!detail.points.length" class="cs-quiet">
                No 10-second data for this session. The InfluxDB task <code>dinghy_summary_10s</code> on the boat writes it; check it is set up.
            </div>
            <template v-else>
                <div v-for="c in charts" :key="c.title" class="cs-chart">
                    <div class="cs-chart-title">
                        {{ c.title }}
                        <span v-for="l in c.lines" :key="l.name" class="cs-key"><i :style="{ background: l.colour }"></i>{{ l.name }}</span>
                    </div>
                    <div class="cs-plot">
                        <span v-for="g in c.grid" :key="'t' + g.v" class="cs-axis" :style="{ top: (100 * g.y / H) + '%' }">{{ g.v }}</span>
                        <svg :width="W" :height="H" class="cs-svg">
                            <line v-for="g in c.grid" :key="'g' + g.v" x1="0" :x2="W" :y1="g.y" :y2="g.y" class="cs-grid" />
                            <polyline v-for="l in c.lines" :key="l.name" :points="l.points" fill="none" :stroke="l.colour" stroke-width="2" />
                        </svg>
                    </div>
                    <div class="cs-time"><span>{{ clock(c.t0) }}</span><span>{{ clock(c.t1) }}</span></div>
                </div>
            </template>
        </div>
    </div>
</template>

<script>
export default {
    data() {
        return { boats: [], lists: {}, detail: null, pending: [], error: "", unit: "", nowMs: Date.now(), W: 1000, H: 180, sailorFilter: "" };
    },
    computed: {
        list() { return this.lists[this.unit] || null; },
        sailors() {
            const l = this.list;
            return l ? [...new Set(l.sessions.map(s => s.sailor || "unknown"))].sort() : [];
        },
        shown() {
            const l = this.list;
            if (!l) return [];
            return this.sailorFilter ? l.sessions.filter(s => (s.sailor || "unknown") === this.sailorFilter) : l.sessions;
        },
        summary() {
            if (!this.detail) return null;
            const l = this.lists[this.detail.unit];
            return l ? l.sessions.find(s => s.session_id === this.detail.session_id) || null : null;
        },
        charts() {
            const d = this.detail;
            if (!d || !d.points.length) return [];
            const col = name => d.fields.indexOf(name);
            const make = (title, lines) => {
                const pts = d.points;
                const t0 = pts[0][0], t1 = pts[pts.length - 1][0] || t0 + 1;
                let lo = Infinity, hi = -Infinity;
                for (const l of lines) for (const p of pts) {
                    const v = p[col(l.field)];
                    if (typeof v === "number") { lo = Math.min(lo, v); hi = Math.max(hi, v); }
                }
                if (!Number.isFinite(lo)) return null;
                if (l0(lines)) lo = Math.min(lo, 0);
                if (hi - lo < 1) hi = lo + 1;
                const step = niceStep((hi - lo) / 4);
                lo = Math.floor(lo / step) * step; hi = Math.ceil(hi / step) * step;
                const x = t => this.W * (t - t0) / Math.max(1, t1 - t0);
                const y = v => this.H - 6 - (this.H - 12) * (v - lo) / (hi - lo);
                const grid = [];
                for (let v = lo; v <= hi + step / 2; v += step) grid.push({ v: Math.round(v * 10) / 10, y: y(v) });
                return {
                    title, t0, t1, grid,
                    lines: lines.map(l => ({
                        name: l.name, colour: l.colour,
                        points: pts.filter(p => typeof p[col(l.field)] === "number")
                                   .map(p => x(p[0]).toFixed(1) + "," + y(p[col(l.field)]).toFixed(1)).join(" ")
                    }))
                };
            };
            function l0(lines) { return lines.some(l => l.zero); }
            function niceStep(raw) {
                const m = Math.pow(10, Math.floor(Math.log10(raw || 1)));
                const n = raw / m;
                return (n <= 1 ? 1 : n <= 2 ? 2 : n <= 5 ? 5 : 10) * m;
            }
            return [
                make("Speed (kn)", [{ field: "speed_kn", name: "10 s average", colour: "#1f6feb", zero: true },
                                     { field: "max_speed_kn", name: "10 s top", colour: "#9ec5fe", zero: true }]),
                make("Heel (°, + = starboard)", [{ field: "heel_deg", name: "heel", colour: "#d1495b" }]),
                make("Boom (°)", [{ field: "boom_deg", name: "boom", colour: "#2e9e44" }])
            ].filter(Boolean);
        }
    },
    watch: {
        msg(message) { this.handle(message); }
    },
    mounted() {
        // The chart is drawn in real pixels (attributes such as viewBox do not survive
        // this template's HTML parsing), so follow the width of the page.
        this.resizer = new ResizeObserver(() => this.measure());
        this.resizer.observe(this.$el);
        this.clockId = setInterval(() => { this.nowMs = Date.now(); }, 5000);
        if (this.msg) this.handle(this.msg);
        this.send({ topic: "sessions/sync" });
    },
    unmounted() { clearInterval(this.clockId); if (this.resizer) this.resizer.disconnect(); },
    methods: {
        measure() {
            const plot = this.$el && this.$el.querySelector(".cs-plot");
            const w = plot ? plot.clientWidth - 40 : 0;
            if (w > 100 && Math.abs(w - this.W) > 2) this.W = w;
        },
        fmt(v, d) { return typeof v === "number" && Number.isFinite(v) ? v.toFixed(d) : "–"; },
        length(s) {
            if (typeof s !== "number") return "–";
            const h = Math.floor(s / 3600), m = Math.round((s % 3600) / 60);
            return h ? h + " h " + m + " min" : m + " min";
        },
        when(ms) {
            if (!Number.isFinite(ms)) return "–";
            return new Date(ms).toLocaleString([], { weekday: "short", day: "numeric", month: "short", hour: "2-digit", minute: "2-digit" });
        },
        clock(ms) { return new Date(ms).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" }); },
        ago(ms) {
            const s = Math.max(0, Math.round((this.nowMs - ms) / 1000));
            return s < 60 ? "just now" : s < 3600 ? Math.round(s / 60) + " min ago" : this.when(ms);
        },
        online(unit) { const b = this.boats.find(x => x.unit === unit); return !!b && (b.link === "ok" || b.link === "late"); },
        busy(unit, what, sid) {
            return this.pending.some(p => p.unit === unit && p.what === what && (!sid || p.session_id === sid));
        },
        unpend(item) {
            this.pending = this.pending.filter(p => !(p.unit === item.unit && p.what === item.what &&
                                                     (item.what !== "detail" || p.session_id === item.session_id)));
        },
        pick() { this.error = ""; this.sailorFilter = ""; },
        getList() {
            this.error = "";
            this.send({ topic: "sessions/list", payload: { unit: this.unit } });
        },
        view(s) {
            this.error = "";
            this.send({ topic: "sessions/detail", payload: { unit: this.list.unit, session_id: s.session_id,
                                                              from: s.started_at, to: s.ended_at } });
        },
        handle(message) {
            const p = message && message.payload;
            if (!p || p.type !== "bundle" || !Array.isArray(p.items)) return;
            for (const it of p.items) this.item(it);
        },
        item(it) {
            if (it.type === "boats") {
                this.boats = it.boats || [];
                if (!this.unit && this.boats.length) this.unit = this.boats[0].unit;
            } else if (it.type === "list") {
                this.lists = Object.assign({}, this.lists, { [it.unit]: it });
                this.unpend({ unit: it.unit, what: "list" });
            } else if (it.type === "detail") {
                this.detail = it;
                this.$nextTick(() => this.measure());
                this.unpend({ unit: it.unit, what: "detail", session_id: it.session_id });
            } else if (it.type === "pending") {
                this.unpend(it);
                this.pending.push({ unit: it.unit, what: it.what, session_id: it.session_id });
            } else if (it.type === "failed") {
                this.unpend(it);
                this.error = it.unit + ": " + it.error;
            }
        },
        downloadCsv() {
            const d = this.detail;
            const rows = [d.fields.map(f => f === "t" ? "time_utc" : f).join(",")]
                .concat(d.points.map(p => p.map((v, i) => i === 0 ? new Date(v).toISOString() : (v === null ? "" : v)).join(",")));
            const blob = new Blob([rows.join("\n") + "\n"], { type: "text/csv" });
            const a = document.createElement("a");
            a.href = URL.createObjectURL(blob);
            a.download = d.session_id + "_10s.csv";
            document.body.appendChild(a); a.click(); a.remove();
            setTimeout(() => URL.revokeObjectURL(a.href), 1000);
        }
    }
};
</script>

<style>
.cs { font: 14px/1.35 system-ui, sans-serif; color: #102a43; }
.cs-bar { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; padding: 8px 10px; background: #fff; border: 1px solid #d0d7de; border-radius: 8px; }
.cs-label { font-weight: 700; }
.cs-bar select { font: 600 13px/1 system-ui, sans-serif; padding: 7px 8px; border-radius: 6px; border: 1px solid #9aa5b1; background: #fff; color: #102a43; min-width: 150px; }
.cs-go, .cs-small { font: 700 13px/1 system-ui, sans-serif; padding: 8px 14px; border-radius: 6px; border: none; color: #fff; background: #1f6feb; cursor: pointer; }
.cs-small { padding: 5px 10px; font-size: 12px; }
.cs-plain { background: #fff; color: #102a43; border: 1px solid #9aa5b1; }
.cs-go:disabled, .cs-small:disabled { opacity: 0.5; cursor: default; }
.cs-quiet { color: #829ab1; }
.cs-hint { margin-top: 12px; }
.cs-error { margin-top: 8px; padding: 6px 10px; border-radius: 6px; background: #fde8e8; color: #c62828; font-weight: 600; }
.cs-warn { margin-top: 8px; padding: 6px 10px; border-radius: 6px; background: #fff4d6; color: #8a5a00; }
.cs-list { margin-top: 12px; overflow-x: auto; }
.cs-running { margin-bottom: 8px; padding: 6px 10px; border-radius: 6px; background: #e3f4e6; color: #1b6e2e; }
.cs-table { width: 100%; border-collapse: collapse; background: #fff; border: 1px solid #d0d7de; border-radius: 8px; }
.cs-table th { text-align: left; font-size: 11px; color: #829ab1; text-transform: uppercase; letter-spacing: 0.3px; padding: 8px; border-bottom: 1px solid #d0d7de; white-space: nowrap; }
.cs-table td { padding: 7px 8px; border-bottom: 1px solid #eef2f6; font-variant-numeric: tabular-nums; white-space: nowrap; }
.cs-table tr.sel td { background: #eaf2ff; }
.cs-detail { margin-top: 14px; padding: 12px; background: #fff; border: 1px solid #d0d7de; border-radius: 8px; }
.cs-detail-head { display: flex; justify-content: space-between; align-items: flex-start; gap: 8px; flex-wrap: wrap; }
.cs-title { font-weight: 800; font-size: 16px; }
.cs-buttons { display: flex; gap: 6px; }
.cs-figures { display: grid; grid-template-columns: repeat(auto-fill, minmax(120px, 1fr)); gap: 6px; margin: 10px 0; }
.cs-figures div { display: flex; flex-direction: column; }
.cs-figures label { font-size: 11px; color: #829ab1; text-transform: uppercase; letter-spacing: 0.3px; }
.cs-figures span { font-size: 20px; font-weight: 800; }
.cs-chart { margin-top: 10px; }
.cs-chart-title { font-weight: 700; font-size: 13px; display: flex; gap: 12px; align-items: center; flex-wrap: wrap; }
.cs-key { font-weight: 500; color: #486581; display: inline-flex; align-items: center; gap: 4px; }
.cs-key i { display: inline-block; width: 14px; height: 3px; border-radius: 2px; }
.cs-plot { position: relative; padding-left: 40px; }
.cs-svg { display: block; overflow: visible; }
.cs-grid { stroke: #e4e9ef; stroke-width: 1; }
.cs-axis { position: absolute; left: 0; width: 34px; text-align: right; transform: translateY(-50%); font-size: 11px; color: #829ab1; }
.cs-time { display: flex; justify-content: space-between; font-size: 12px; color: #829ab1; padding-left: 40px; }
</style>
