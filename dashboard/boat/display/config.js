// =====================================================================
//  Boat display settings - edit these to match your setup
// =====================================================================
window.BOAT_CONFIG = {
  // Name shown in the top bar
  boatName: "SAILCOACH 1",

  // Node-RED WebSocket address.
  // Leave as null to work it out automatically:
  //   - opened as a file (file://...)  -> ws://localhost:1880/ws/boat
  //   - served by Node-RED (http://pi:1880/boat/) -> ws://<same host>/ws/boat
  wsUrl: null,

  // Show fake moving data instead of connecting to Node-RED (for testing)
  demo: false,

  // "night" = dark background, "day" = white background (better in sun)
  theme: "night",

  // Seconds with no new reading before a value is greyed out as stale
  staleAfter: 5,

  // Half-width of the no-go zone either side of the wind (degrees).
  // Your vane measures apparent wind, so this is smaller than the usual
  // 45 degree "true wind" no-go zone. Below this angle the screen shows IN IRONS.
  noGoHalfAngle: 30,

  // How long STOP and RESET must be held down (milliseconds)
  holdToConfirmMs: 1000
};
