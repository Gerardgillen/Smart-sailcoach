<template>
    <div class="su">
        <form class="su-add" @submit.prevent="add">
            <div class="su-title">Add a sailor</div>
            <label>Full name
                <input v-model="name" maxlength="100" autocomplete="off" placeholder="e.g. Aoife Byrne" />
            </label>
            <label>Email
                <input v-model="email" type="email" maxlength="150" autocomplete="off" placeholder="name@example.com" />
            </label>
            <label>Role
                <select v-model="role">
                    <option value="sailor">Sailor</option>
                    <option value="coach">Coach</option>
                    <option value="admin">Admin</option>
                </select>
            </label>
            <button type="submit" class="su-go" :disabled="!canAdd">Add</button>
            <span class="su-quiet">The user ID and the date added are filled in for you. Only sailors show on the boat screens.</span>
        </form>
        <div v-if="error" class="su-error">{{ error }}</div>
        <div v-if="notice" class="su-ok">{{ notice }}</div>

        <div class="su-boats">
            <div class="su-title">Boats</div>
            <div v-if="!boats.length" class="su-quiet">No boats seen yet. A boat gets the list as soon as it connects.</div>
            <div v-for="b in boats" :key="b.unit" class="su-boat">
                <b>{{ b.unit }}</b>
                <span :class="'su-pill su-' + boatState(b).cls">{{ boatState(b).text }}</span>
                <span v-if="b.sync && b.sync.clashes && b.sync.clashes.length" class="su-warn-text">
                    Not copied (that user ID or email is someone else on the boat):
                    {{ b.sync.clashes.map(c => c.full_name + ' <' + c.email + '> (' + c.user_id + ')').join(', ') }}
                </span>
            </div>
            <div class="su-import">
                <span>Copy the sailors already in a boat's database to this list:</span>
                <select v-model="importUnit">
                    <option v-if="!boats.length" value="">No boats</option>
                    <option v-for="b in boats" :key="b.unit" :value="b.unit">{{ b.unit }}</option>
                </select>
                <button type="button" class="su-small" @click="importFrom" :disabled="!importUnit || importing">
                    {{ importing ? 'Asking…' : 'Copy from boat' }}
                </button>
            </div>
        </div>

        <div class="su-list">
            <div v-if="!users.length" class="su-quiet su-hint">
                No sailors yet. Add one above, or use <b>Copy from boat</b> to bring in the sailors already on a boat.
            </div>
            <table v-else class="su-table">
                <thead><tr><th>ID</th><th>Full name</th><th>Email</th><th>Role</th><th>Added</th></tr></thead>
                <tbody>
                    <tr v-for="u in sorted" :key="u.user_id" :class="{ fresh: u.user_id === lastAdded }">
                        <td>{{ u.user_id }}</td><td>{{ u.full_name }}</td><td>{{ u.email }}</td>
                        <td>{{ u.role }}</td><td>{{ when(u.created_at) }}</td>
                    </tr>
                </tbody>
            </table>
        </div>
    </div>
</template>

<script>
export default {
    data() {
        return { users: [], version: 0, boats: [], name: "", email: "", role: "sailor",
                 error: "", notice: "", importUnit: "", importing: false, lastAdded: null };
    },
    computed: {
        canAdd() { return this.name.trim().length > 0 && /^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(this.email.trim()); },
        sorted() { return this.users.slice().sort((a, b) => a.full_name.localeCompare(b.full_name)); }
    },
    watch: {
        msg(message) { this.handle(message); }
    },
    mounted() {
        if (this.msg) this.handle(this.msg);
        this.send({ topic: "sailors/sync" });
    },
    methods: {
        when(ms) {
            if (!Number.isFinite(ms)) return "–";
            return new Date(ms).toLocaleString([], { day: "numeric", month: "short", year: "numeric", hour: "2-digit", minute: "2-digit" });
        },
        boatState(b) {
            const s = b.sync;
            const online = b.link === "ok" || b.link === "late";
            if (s && s.error) return { cls: "bad", text: "Could not save the list: " + s.error };
            if (s && s.version >= this.version && this.version) return { cls: "good", text: "Up to date (" + s.count + " users)" };
            if (!online) return { cls: "grey", text: "Offline: gets the list when it comes online" };
            if (!s) return { cls: "grey", text: "No answer yet (does it have the new flow?)" };
            return { cls: "amber", text: "Copying the new list…" };
        },
        add() {
            this.error = ""; this.notice = "";
            this.send({ topic: "sailors/add", payload: { full_name: this.name, email: this.email, role: this.role } });
        },
        importFrom() {
            this.error = ""; this.notice = "";
            this.send({ topic: "sailors/import", payload: { unit: this.importUnit } });
        },
        handle(message) {
            const p = message && message.payload;
            if (!p || p.type !== "bundle" || !Array.isArray(p.items)) return;
            for (const it of p.items) this.item(it);
        },
        item(it) {
            if (it.type === "users") {
                this.users = it.users || [];
                this.version = it.version || 0;
            } else if (it.type === "boats") {
                this.boats = it.boats || [];
                if (!this.importUnit && this.boats.length) this.importUnit = this.boats[0].unit;
            } else if (it.type === "added") {
                this.lastAdded = it.user.user_id;
                this.notice = it.user.full_name + " added as user " + it.user.user_id + ". The boats copy it now.";
                this.name = ""; this.email = ""; this.role = "sailor";
            } else if (it.type === "pending") {
                this.importing = true;
            } else if (it.type === "imported") {
                this.importing = false;
                this.notice = it.added ? "Copied " + it.added + " user" + (it.added === 1 ? "" : "s") + " from " + it.unit + "."
                                       : "Nothing new on " + it.unit + ": its users are already in the list.";
                if (it.clashes && it.clashes.length) this.error = "Not copied: " + it.clashes.join("; ");
            } else if (it.type === "failed") {
                if (it.what === "import") this.importing = false;
                this.error = (it.unit ? it.unit + ": " : "") + it.error;
            }
        }
    }
};
</script>

<style>
.su { font: 14px/1.35 system-ui, sans-serif; color: #102a43; }
.su-title { font-weight: 800; font-size: 15px; width: 100%; }
.su-add, .su-boats { display: flex; align-items: flex-end; gap: 10px; flex-wrap: wrap; padding: 10px 12px; background: #fff; border: 1px solid #d0d7de; border-radius: 8px; }
.su-boats { flex-direction: column; align-items: stretch; gap: 6px; margin-top: 12px; }
.su-add label { display: flex; flex-direction: column; gap: 3px; font-size: 12px; font-weight: 700; color: #486581; }
.su-add input, .su-add select, .su-import select { font: 14px/1 system-ui, sans-serif; padding: 7px 8px; border-radius: 6px; border: 1px solid #9aa5b1; background: #fff; color: #102a43; }
.su-add input { min-width: 220px; }
.su-go, .su-small { font: 700 13px/1 system-ui, sans-serif; padding: 9px 16px; border-radius: 6px; border: none; color: #fff; background: #1f6feb; cursor: pointer; }
.su-small { padding: 6px 10px; font-size: 12px; }
.su-go:disabled, .su-small:disabled { opacity: 0.5; cursor: default; }
.su-quiet { color: #829ab1; }
.su-hint { margin-top: 12px; }
.su-error { margin-top: 8px; padding: 6px 10px; border-radius: 6px; background: #fde8e8; color: #c62828; font-weight: 600; }
.su-ok { margin-top: 8px; padding: 6px 10px; border-radius: 6px; background: #e3f4e6; color: #1b6e2e; }
.su-boat { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; }
.su-pill { font-size: 12px; font-weight: 700; padding: 2px 8px; border-radius: 10px; }
.su-good { background: #e3f4e6; color: #1b6e2e; }
.su-amber { background: #fff4d6; color: #8a5a00; }
.su-bad { background: #fde8e8; color: #c62828; }
.su-grey { background: #eef2f6; color: #627d98; }
.su-warn-text { color: #8a5a00; font-size: 12px; }
.su-import { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-top: 6px; padding-top: 8px; border-top: 1px solid #eef2f6; }
.su-list { margin-top: 12px; overflow-x: auto; }
.su-table { width: 100%; border-collapse: collapse; background: #fff; border: 1px solid #d0d7de; border-radius: 8px; }
.su-table th { text-align: left; font-size: 11px; color: #829ab1; text-transform: uppercase; letter-spacing: 0.3px; padding: 8px; border-bottom: 1px solid #d0d7de; }
.su-table td { padding: 7px 8px; border-bottom: 1px solid #eef2f6; }
.su-table tr.fresh td { background: #eaf2ff; }
</style>
