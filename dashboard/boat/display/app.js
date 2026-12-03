/* =====================================================================
   Boat display - receives "frame" messages from Node-RED over a
   WebSocket and draws them. Sends race commands back the same way.

   Message from Node-RED (about 2 per second):
   {
     "type": "frame", "t": 1731772800000, "boat": "boat1",
     "heading": 245, "heel": 12.5, "sog": 4.8,
     "wind":  { "dir": 200, "angle": -45 },
     "race":  { "state": "racing", "startAt": 1731772000000, "endAt": null,
                "source": "shore", "avg": 4.2, "max": 6.1, "dist": 0.93 },
     "status":{ "gps": true, "headingAge": 0.4, "speedAge": 0.9, "windAge": 0.5 }
   }
   Message to Node-RED when a button is pressed:
     { "cmd": "start" | "stop", "source": "screen" }  (START/STOP is both the race and the session)
     { "cmd": "level_boat" | "tare_boom" | "vane_set_north", "source": "screen" }  (settings sheet)
   ===================================================================== */
(function () {
  "use strict";

  var CFG = Object.assign({
    boatName: "SAILCOACH", wsUrl: null, demo: false, theme: "night",
    staleAfter: 5, noGoHalfAngle: 30, holdToConfirmMs: 1000
  }, window.BOAT_CONFIG || {});

  // Settings changed on the screen are remembered between reboots
  var saved = {};
  try { saved = JSON.parse(localStorage.getItem("boatDisplay") || "{}"); } catch (e) {}
  if (saved.theme) CFG.theme = saved.theme;
  if (typeof saved.demo === "boolean") CFG.demo = saved.demo;
  if (saved.sailor && saved.sailor.user_id) CFG.sailor = saved.sailor;
  function save() {
    try {
      localStorage.setItem("boatDisplay", JSON.stringify({
        theme: CFG.theme, demo: CFG.demo, sailor: CFG.sailor || null
      }));
    } catch (e) {}
  }

  var $ = function (id) { return document.getElementById(id); };
  var el = {
    boatName: $("boatName"), clock: $("clock"),
    pillLink: $("pillLink"), pillGps: $("pillGps"), pillWind: $("pillWind"),
    race: $("race"), raceState: $("raceState"), raceSource: $("raceSource"),
    raceTimer: $("raceTimer"), raceDist: $("raceDist"),
    btnStart: $("btnStart"), btnStop: $("btnStop"),
    card: $("card"), windGroup: $("windGroup"), noGo: $("noGo"),
    headingVal: $("headingVal"), windDir: $("windDir"), windAngle: $("windAngle"),
    windTack: $("windTack"),
    speedVal: $("speedVal"), avgVal: $("avgVal"), maxVal: $("maxVal"),
    tileSpeed: $("tileSpeed"),
    banner: $("banner"), sheet: $("sheet"),
    btnSettings: $("btnSettings"), btnTheme: $("btnTheme"), btnDemo: $("btnDemo"),
    btnReload: $("btnReload"), btnClose: $("btnClose"),
    wsInfo: $("wsInfo"), lastInfo: $("lastInfo"),
    btnSailor: $("btnSailor"), sailorName: $("sailorName"), sailorSheet: $("sailorSheet"),
    sailorList: $("sailorList"), sailorInfo: $("sailorInfo"), btnSailorCancel: $("btnSailorCancel"),
    btnNorth: $("btnNorth"), northInfo: $("northInfo"),
    btnLevel: $("btnLevel"), btnTare: $("btnTare"), calInfo: $("calInfo")
  };

  el.boatName.textContent = CFG.boatName;
  document.documentElement.style.setProperty("--hold-ms", CFG.holdToConfirmMs + "ms");

  /* ---------------- Helpers ---------------- */
  function norm360(a) { return ((a % 360) + 360) % 360; }
  function norm180(a) { a = norm360(a); return a > 180 ? a - 360 : a; }
  function pad(n) { return (n < 10 ? "0" : "") + n; }
  function isNum(v) { return typeof v === "number" && isFinite(v); }
  function fmtDeg(v) { return isNum(v) ? String(Math.round(norm360(v))).padStart(3, "0") : "---"; }
  function fmtKn(v) { return isNum(v) ? v.toFixed(1) : "-.-"; }
  function fmtTime(ms) {
    var neg = ms < 0, s = Math.floor(Math.abs(ms) / 1000);
    if (neg) s = Math.ceil(Math.abs(ms) / 1000);
    var h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
    var t = h > 0 ? h + ":" + pad(m) + ":" + pad(sec) : pad(m) + ":" + pad(sec);
    return (neg ? "-" : "") + t;
  }

  // Keeps rotation continuous so 359 -> 1 turns 2 degrees, not 358 the wrong way
  function makeRotator(node) {
    var current = null;
    return function (target) {
      if (current === null) current = target;
      else current += norm180(target - current);
      node.style.transform = "rotate(" + current + "deg)";
    };
  }

  /* ---------------- Build compass card ---------------- */
  var SVGNS = "http://www.w3.org/2000/svg";
  function svg(tag, attrs, parent) {
    var n = document.createElementNS(SVGNS, tag);
    for (var k in attrs) n.setAttribute(k, attrs[k]);
    if (parent) parent.appendChild(n);
    return n;
  }
  (function buildCard() {
    var cx = 150, cy = 150, R = 144;
    for (var d = 0; d < 360; d += 5) {
      var major = d % 30 === 0, mid = d % 10 === 0;
      var len = major ? 16 : mid ? 10 : 6;
      var a = (d - 90) * Math.PI / 180;
      svg("line", {
        x1: cx + Math.cos(a) * R, y1: cy + Math.sin(a) * R,
        x2: cx + Math.cos(a) * (R - len), y2: cy + Math.sin(a) * (R - len),
        "class": "c-tick" + (major ? " major" : "")
      }, el.card);
    }
    var labels = { 0: "N", 90: "E", 180: "S", 270: "W" };
    for (var d2 = 0; d2 < 360; d2 += 30) {
      var a2 = (d2 - 90) * Math.PI / 180, r2 = R - 30;
      var x = cx + Math.cos(a2) * r2, y = cy + Math.sin(a2) * r2;
      var t = svg("text", {
        x: x, y: y,
        "class": "c-num" + (labels[d2] ? (d2 === 0 ? " c-card-n" : " c-cardinal") : ""),
        transform: "rotate(" + d2 + " " + x + " " + y + ")"
      }, el.card);
      t.textContent = labels[d2] || String(d2 / 10);
    }
  })();

  // No-go zone wedge drawn around the top (bow-relative 0) then rotated to the wind angle
  (function buildNoGo() {
    var h = CFG.noGoHalfAngle, r = 140, cx = 150, cy = 150;
    var a1 = (-h - 90) * Math.PI / 180, a2 = (h - 90) * Math.PI / 180;
    var d = "M" + cx + " " + cy +
      " L" + (cx + Math.cos(a1) * r) + " " + (cy + Math.sin(a1) * r) +
      " A" + r + " " + r + " 0 0 1 " + (cx + Math.cos(a2) * r) + " " + (cy + Math.sin(a2) * r) + " Z";
    el.noGo.setAttribute("d", d);
  })();

  var rotateCard = makeRotator(el.card);
  var rotateWind = makeRotator(el.windGroup);

  /* ---------------- State ---------------- */
  var last = null;          // last frame from Node-RED
  var lastAt = 0;           // when it arrived (local clock)
  var clockOffset = 0;      // Node-RED clock minus this screen's clock
  var connected = false;

  function setPill(node, ok) { node.classList.toggle("ok", !!ok); }
  function setStale(nodes, age) {
    var stale = !isNum(age) || age > CFG.staleAfter;
    nodes.forEach(function (n) { n.classList.toggle("stale", stale); });
  }

  /* ---------------- Render a frame ---------------- */
  function render(f) {
    var st = f.status || {};

    // Heading
    if (isNum(f.heading)) rotateCard(-f.heading);
    el.headingVal.textContent = fmtDeg(f.heading);
    setStale([el.headingVal], st.headingAge);

    // Wind (angle is relative to the bow: + = wind from starboard side)
    var w = f.wind || {};
    el.windDir.textContent = fmtDeg(w.dir) + "°";
    if (isNum(w.angle)) {
      var awa = norm180(w.angle);
      rotateWind(awa);
      el.windGroup.classList.remove("off");
      el.windAngle.textContent = Math.round(Math.abs(awa)) + "°";
      el.windTack.textContent = Math.abs(awa) < 1 || Math.abs(awa) > 179 ? "" : (awa > 0 ? "STBD TACK" : "PORT TACK");
    } else {
      el.windGroup.classList.add("off");
      el.windAngle.textContent = "---°";
      el.windTack.textContent = "";
    }
    setStale([el.windDir, el.windAngle, el.windGroup], st.windAge);

    // Speed
    el.speedVal.textContent = fmtKn(f.sog);
    setStale([el.tileSpeed], st.speedAge);

    // Race stats
    var r = f.race || {};
    var hasStats = r.state === "racing" || r.state === "finished";
    el.avgVal.textContent = hasStats ? fmtKn(r.avg) : "-.-";
    el.maxVal.textContent = hasStats ? fmtKn(r.max) : "-.-";
    el.raceDist.textContent = isNum(r.dist) ? r.dist.toFixed(2) : "0.00";

    var names = { idle: "READY", countdown: "COUNTDOWN", racing: "RACING", finished: "FINISHED" };
    el.race.dataset.state = r.state || "idle";
    el.raceState.textContent = names[r.state] || "READY";
    el.raceSource.textContent = r.source && r.state !== "idle" ? "STARTED BY " + r.source.toUpperCase() : "";

    // Sailor: picked on this screen, kept by Node-RED. No START without one.
    var sailor = f.sailor && f.sailor.user_id ? f.sailor : null;
    var active = r.state === "racing" || r.state === "countdown";
    el.sailorName.textContent = sailor ? sailor.name : "TAP TO PICK";
    el.btnSailor.classList.toggle("missing", !sailor);
    el.btnSailor.disabled = active;
    if (sailor && (!CFG.sailor || CFG.sailor.user_id !== sailor.user_id || CFG.sailor.name !== sailor.name)) {
      CFG.sailor = { user_id: sailor.user_id, name: sailor.name }; save();
    }

    el.btnStart.disabled = active || !sailor;
    // Calibration would move the zero halfway through the recorded session
    setCalDisabled(active);
    el.btnStop.disabled = !(r.state === "racing" || r.state === "countdown");

    // Status pills
    setPill(el.pillGps, st.gps && isNum(st.speedAge) && st.speedAge <= CFG.staleAfter);
    setPill(el.pillWind, isNum(st.windAge) && st.windAge <= CFG.staleAfter);
    // Say when the speed is from the GPS simulator, or the wind was typed in by the coach
    el.pillGps.lastChild.textContent = st.gpsSource === "sim" ? "GPS SIM" : "GPS";
    el.pillGps.classList.toggle("sub", st.gpsSource === "sim");
    el.pillWind.lastChild.textContent = st.windSource === "manual" ? "WIND SET" : "WIND";
    el.pillWind.classList.toggle("sub", st.windSource === "manual");
  }

  // Race clock runs smoothly on the screen between frames
  function tickTimer() {
    var r = last && last.race;
    var now = Date.now() + clockOffset;
    var ms = 0;
    if (r && isNum(r.startAt)) {
      if (r.state === "finished" && isNum(r.endAt)) ms = r.endAt - r.startAt;
      else if (r.state === "racing" || r.state === "countdown") ms = now - r.startAt;
    }
    el.raceTimer.textContent = fmtTime(ms);

    var d = new Date();
    el.clock.textContent = pad(d.getHours()) + ":" + pad(d.getMinutes());

    var linkOk = CFG.demo || (connected && Date.now() - lastAt < CFG.staleAfter * 1000);
    setPill(el.pillLink, linkOk);
    el.banner.hidden = linkOk;
    document.body.classList.toggle("nolink", !linkOk && lastAt > 0);
    el.lastInfo.textContent = lastAt ? ((Date.now() - lastAt) / 1000).toFixed(1) + " s ago" : "never";
  }
  setInterval(tickTimer, 200);

  function onFrame(f) {
    if (f && f.type === "ack") { onAck(f); return; }
    if (f && f.type === "sailors") { onSailors(f); return; }
    if (!f || f.type !== "frame") return;
    last = f; lastAt = Date.now();
    if (isNum(f.t)) clockOffset = f.t - Date.now();
    render(f);
    tickTimer();
  }

  /* ---------------- WebSocket to Node-RED ---------------- */
  var ws = null, retry = null;
  function wsUrl() {
    if (CFG.wsUrl) return CFG.wsUrl;
    var q = new URLSearchParams(location.search).get("ws");
    if (q) return q;
    if (location.protocol === "file:" || !location.host) return "ws://localhost:1880/ws/boat";
    return (location.protocol === "https:" ? "wss://" : "ws://") + location.host + "/ws/boat";
  }
  function connect() {
    if (CFG.demo) return;
    var url = wsUrl();
    el.wsInfo.textContent = url;
    try { ws = new WebSocket(url); } catch (e) { scheduleRetry(); return; }
    // hello also hands back the sailor picked before a Node-RED restart
    ws.onopen = function () { connected = true; send({ cmd: "hello", sailor: CFG.sailor || null }); };
    ws.onmessage = function (ev) {
      try { onFrame(JSON.parse(ev.data)); } catch (e) { /* ignore bad message */ }
    };
    ws.onclose = function () { connected = false; scheduleRetry(); };
    ws.onerror = function () { try { ws.close(); } catch (e) {} };
  }
  function scheduleRetry() {
    clearTimeout(retry);
    retry = setTimeout(connect, 2000);
  }
  function send(obj) {
    obj.source = "screen";
    if (CFG.demo) { demo.command(obj); return; }
    if (ws && ws.readyState === 1) ws.send(JSON.stringify(obj));
  }

  /* ---------------- Buttons ---------------- */
  el.btnStart.addEventListener("click", function () { send({ cmd: "start" }); });

  function holdButton(btn, cmd) {
    var timer = null;
    function begin(e) {
      if (btn.disabled) return;
      e.preventDefault();
      btn.classList.add("holding");
      timer = setTimeout(function () {
        btn.classList.remove("holding");
        timer = null;
        send({ cmd: cmd });
      }, CFG.holdToConfirmMs);
    }
    function cancel() {
      if (timer) { clearTimeout(timer); timer = null; }
      btn.classList.remove("holding");
    }
    btn.addEventListener("pointerdown", begin);
    btn.addEventListener("pointerup", cancel);
    btn.addEventListener("pointerleave", cancel);
    btn.addEventListener("pointercancel", cancel);
    btn.addEventListener("contextmenu", function (e) { e.preventDefault(); });
  }
  holdButton(el.btnStop, "stop");

  /* ---------------- Settings sheet ---------------- */
  function applyTheme() {
    document.body.dataset.theme = CFG.theme;
    el.btnTheme.textContent = CFG.theme === "night" ? "Switch to day mode" : "Switch to night mode";
    el.btnDemo.textContent = CFG.demo ? "Turn demo data off" : "Turn demo data on";
  }
  applyTheme();
  el.btnSettings.addEventListener("click", function () { el.sheet.hidden = false; });
  el.btnClose.addEventListener("click", function () { el.sheet.hidden = true; });
  el.btnTheme.addEventListener("click", function () {
    CFG.theme = CFG.theme === "night" ? "day" : "night"; save(); applyTheme();
  });
  el.btnDemo.addEventListener("click", function () { CFG.demo = !CFG.demo; save(); location.reload(); });
  el.btnReload.addEventListener("click", function () { location.reload(); });
  /* ---------------- Sailor picker ----------------
     Opening it asks Node-RED for the sailors in Postgres (users table, role
     sailor). Tapping a name sends it back; Node-RED keeps it and puts it on
     every session until it is changed. It cannot change during a race. */
  var sailorWait = null;
  function openSailors() {
    if (el.btnSailor.disabled) return;
    el.sailorList.innerHTML = "";
    el.sailorInfo.textContent = "Loading sailors...";
    el.sailorInfo.hidden = false;
    el.sailorSheet.hidden = false;
    if (!CFG.demo && !(ws && ws.readyState === 1)) {
      el.sailorInfo.textContent = "No connection to Node-RED.";
      return;
    }
    send({ cmd: "sailors" });
    clearTimeout(sailorWait);
    sailorWait = setTimeout(function () {
      el.sailorInfo.textContent = "No answer from Node-RED. Try again.";
    }, 6000);
  }
  function closeSailors() { clearTimeout(sailorWait); el.sailorSheet.hidden = true; }
  function onSailors(m) {
    clearTimeout(sailorWait);
    if (el.sailorSheet.hidden) return;
    el.sailorList.innerHTML = "";
    if (!m.ok) { el.sailorInfo.textContent = "Could not read the sailors: " + (m.error || "database error"); return; }
    var list = m.list || [];
    if (!list.length) { el.sailorInfo.textContent = "No sailors yet. Add them in pgAdmin (users table, role sailor)."; return; }
    el.sailorInfo.hidden = true;
    list.forEach(function (s) {
      var b = document.createElement("button");
      b.className = "btn" + (CFG.sailor && CFG.sailor.user_id === s.user_id ? " picked" : "");
      b.textContent = s.name;
      b.addEventListener("click", function () {
        CFG.sailor = { user_id: s.user_id, name: s.name }; save();
        send({ cmd: "set_sailor", user_id: s.user_id, name: s.name });
        el.sailorName.textContent = s.name;
        el.btnSailor.classList.remove("missing");
        closeSailors();
      });
      el.sailorList.appendChild(b);
    });
  }
  el.btnSailor.addEventListener("click", openSailors);
  el.btnSailorCancel.addEventListener("click", closeSailors);

  /* ---------------- Set North (wind vane calibration) ----------------
     First tap arms the button, a second tap within 4 s sends it, so a
     stray touch cannot wipe the calibration. The ESP32 saves the vane's
     current angle as 0° in flash and answers through Node-RED (onAck). */
  var NORTH_LABEL = "Set North (0°)";
  var northArmed = null, northWait = null;
  function northReset() {
    clearTimeout(northArmed); northArmed = null;
    el.btnNorth.textContent = NORTH_LABEL;
    el.btnNorth.classList.remove("armed");
  }
  el.btnNorth.addEventListener("click", function () {
    if (!northArmed) {
      el.btnNorth.textContent = "Tap again to save north";
      el.btnNorth.classList.add("armed");
      northArmed = setTimeout(northReset, 4000);
      return;
    }
    northReset();
    if (!CFG.demo && !(ws && ws.readyState === 1)) {
      el.northInfo.textContent = "Not sent: no connection to Node-RED.";
      return;
    }
    send({ cmd: "vane_set_north" });
    el.northInfo.textContent = "Sent. Waiting for the gateway...";
    clearTimeout(northWait);
    northWait = setTimeout(function () {
      el.northInfo.textContent = "No reply from the gateway. Check it is online and try again.";
    }, 5000);
  });
  /* ---------------- Level boat / Tare boom (IMU calibration) ----------------
     The same as the Level boat / Tare boom buttons on the Pi's Node-RED
     dashboard. Two taps, like Set North. Node-RED ("Screen calibration" ->
     "True boom angle") answers with an ack. Not allowed during a race. */
  var CAL = {
    level_boat: { btn: el.btnLevel, label: "Level boat", armedLabel: "Tap again to level",
                  done: "Boat levelled: heel and pitch are now 0°." },
    tare_boom:  { btn: el.btnTare, label: "Tare boom", armedLabel: "Tap again to tare",
                  done: "Boom tared: centreline is now 0°." }
  };
  var calArmed = null, calArmedCmd = null, calWait = null, calRaceOn = false;
  function calMsg(text, cls) {
    el.calInfo.textContent = text;
    el.calInfo.classList.toggle("ok", cls === "ok");
    el.calInfo.classList.toggle("bad", cls === "bad");
  }
  function calReset() {
    clearTimeout(calArmed); calArmed = null; calArmedCmd = null;
    Object.keys(CAL).forEach(function (k) {
      CAL[k].btn.textContent = CAL[k].label;
      CAL[k].btn.classList.remove("armed");
    });
  }
  function setCalDisabled(on) {
    if (on === calRaceOn) return;
    calRaceOn = on;
    calReset();
    Object.keys(CAL).forEach(function (k) { CAL[k].btn.disabled = on; });
    if (on) calMsg("Not during a race. Stop the session to calibrate.");
    else calMsg("Boat sitting level, or boom on the centreline, then tap twice.");
  }
  Object.keys(CAL).forEach(function (cmd) {
    var c = CAL[cmd];
    c.btn.addEventListener("click", function () {
      if (c.btn.disabled) return;
      if (calArmedCmd !== cmd) {
        calReset();
        calArmedCmd = cmd;
        c.btn.textContent = c.armedLabel;
        c.btn.classList.add("armed");
        calArmed = setTimeout(calReset, 4000);
        return;
      }
      calReset();
      if (!CFG.demo && !(ws && ws.readyState === 1)) {
        calMsg("Not sent: no connection to Node-RED.", "bad");
        return;
      }
      send({ cmd: cmd });
      calMsg("Sent. Waiting for Node-RED...");
      clearTimeout(calWait);
      calWait = setTimeout(function () {
        calMsg("No reply from Node-RED. Check it is running and try again.", "bad");
      }, 5000);
    });
  });
  function onCalAck(a) {
    clearTimeout(calWait);
    if (a.ok) calMsg(CAL[a.cmd].done, "ok");
    else calMsg("Not done: " + (a.reason || "Node-RED error") + ".", "bad");
  }

  function onAck(a) {
    if (CAL[a.cmd]) { onCalAck(a); return; }
    if (a.cmd !== "vane_set_north") return;
    clearTimeout(northWait);
    el.northInfo.textContent = a.ok
      ? "North saved on the gateway (vane raw " + a.north_raw + ")."
      : "Not saved: " + (a.reason || "gateway error") + ".";
  }

  document.addEventListener("contextmenu", function (e) { e.preventDefault(); });

  /* ---------------- Demo data (no Node-RED needed) ---------------- */
  var demo = {
    race: { state: "idle", startAt: null, endAt: null, source: null, avg: null, max: null, dist: 0, sumT: 0 },
    sailor: { user_id: 1, name: "Alana" }, hdg: 40, sog: 4.5, windDir: 0, lastT: Date.now(),
    command: function (c) {
      var r = demo.race, now = Date.now();
      if (c.cmd === "sailors") {
        setTimeout(function () { onFrame({ type: "sailors", ok: true, list: [{ user_id: 1, name: "Alana" }, { user_id: 2, name: "Ger" }] }); }, 200);
        return;
      }
      if (c.cmd === "set_sailor") { demo.sailor = { user_id: c.user_id, name: c.name }; demo.tick(); return; }
      if (c.cmd === "level_boat" || c.cmd === "tare_boom") {
        var raceOn = demo.race.state === "racing" || demo.race.state === "countdown";
        setTimeout(function () { onAck({ type: "ack", cmd: c.cmd, ok: !raceOn, reason: raceOn ? "a race is on" : null }); }, 300);
        return;
      }
      if (c.cmd === "vane_set_north") {
        setTimeout(function () { onAck({ type: "ack", cmd: "vane_set_north", ok: true, north_raw: 0 }); }, 300);
        return;
      }
      if (c.cmd === "start" && r.state !== "racing") {
        Object.assign(r, { state: "racing", startAt: now, endAt: null, source: c.source, avg: 0, max: 0, dist: 0, sumT: 0 });
      } else if (c.cmd === "countdown") {
        Object.assign(r, { state: "countdown", startAt: now + (c.seconds || 300) * 1000, endAt: null, source: c.source, avg: 0, max: 0, dist: 0, sumT: 0 });
      } else if (c.cmd === "stop" && (r.state === "racing" || r.state === "countdown")) {
        r.state = r.state === "racing" ? "finished" : "idle"; r.endAt = now;
      } else if (c.cmd === "reset") {
        Object.assign(r, { state: "idle", startAt: null, endAt: null, source: null, avg: null, max: null, dist: 0, sumT: 0 });
      }
      demo.tick();
    },
    tick: function () {
      var now = Date.now(), dt = (now - demo.lastT) / 1000; demo.lastT = now;
      var t = now / 1000, r = demo.race;
      demo.hdg = norm360(40 + 8 * Math.sin(t / 9) + 3 * Math.sin(t / 2.3));
      demo.sog = Math.max(0, 4.6 + 0.9 * Math.sin(t / 7) + 0.25 * Math.sin(t / 1.7));
      var windDir = norm360(355 + 6 * Math.sin(t / 15));
      if (r.state === "countdown" && now >= r.startAt) r.state = "racing";
      if (r.state === "racing") {
        r.sumT += dt; r.dist += demo.sog * dt / 3600;
        r.avg = r.dist / (r.sumT / 3600); r.max = Math.max(r.max || 0, demo.sog);
      }
      onFrame({
        type: "frame", t: now, boat: "demo",
        heading: demo.hdg, heel: 14 + 5 * Math.sin(t / 3), sog: demo.sog,
        wind: { dir: windDir, angle: norm180(windDir - demo.hdg) },
        race: r, sailor: demo.sailor,
        status: { gps: true, headingAge: 0.2, speedAge: 0.5, windAge: 0.3 }
      });
    }
  };
  // Demo starts a race on its own so the screen shows real numbers straight away
  if (CFG.demo) {
    el.wsInfo.textContent = "demo mode (not connected)";
    demo.command({ cmd: "start", source: "shore" });
    demo.race.startAt = Date.now() - 754000; demo.race.sumT = 754; demo.race.dist = 0.96; demo.race.max = 6.2;
    setInterval(demo.tick, 500);
  } else {
    connect();
  }

  // For testing from the browser console: BoatDisplay.frame({...})
  window.BoatDisplay = { frame: onFrame, send: send };
})();
