// Node-RED settings for the coach's Azure VM (Node-RED installed with npm).
// Start Node-RED with:  node-red --userDir ~/.node-red --settings <this file>
// Logins and secrets come from environment variables, kept in
// ~/.node-red/coach.env on the VM (never committed), so this file holds
// nothing secret. See azure/README.md.
//
//   COACH_USER                login name for the editor and the dashboard (default "coach")
//   COACH_PASS_HASH           bcrypt hash of the password (see azure/README.md)
//   NODE_RED_CREDENTIAL_SECRET  any long random string; encrypts the broker password on disk

const user = process.env.COACH_USER || "coach";
const hash = process.env.COACH_PASS_HASH;
if (!hash || !hash.startsWith("$2")) {
    // Refuse to start without a login rather than run an open dashboard on the internet.
    throw new Error("COACH_PASS_HASH is not set to a bcrypt hash: see azure/README.md");
}

module.exports = {
    uiPort: 1880,
    flowFile: "flows.json",
    flowFilePretty: true,
    credentialSecret: process.env.NODE_RED_CREDENTIAL_SECRET || false,

    // Editor login (the flow editor at http://<vm>:1880/)
    adminAuth: {
        type: "credentials",
        users: [{ username: user, password: hash, permissions: "*" }]
    },
    // Dashboard login (http://<vm>:1880/dashboard/fleet): browser user/password box
    httpNodeAuth: { user, pass: hash },

    // "file" keeps the Sailors list on disk (~/.node-red/context), so it survives a restart
    contextStorage: { default: { module: "memory" }, file: { module: "localfilesystem" } },
    functionExternalModules: false,
    exportGlobalContextKeys: false,
    logging: { console: { level: "info", metrics: false, audit: false } },
    editorTheme: { projects: { enabled: false }, tours: false }
};
