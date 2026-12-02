"""Fake boats for testing the coach dashboard (Azure phase 2).

Each fake boat publishes the same topics a real Pi sends to the Azure broker:
  sailcoach/<unit>/live     every second (position, speed, heading, heel, boom, vane)
  sailcoach/<unit>/status   retained, every 10 s, Last Will {"online":false}
  sailcoach/<unit>/session  retained, one running session per boat
  sailcoach/<unit>/race/state  retained (idle / countdown / racing / finished)
  sailcoach/<unit>/event    session_start / session_stop / countdown / countdown_cancel

The fake boats also obey the coach's start / stop / countdown buttons on
sailcoach/race/cmd, the same way a real Pi's "Race control" does, and answer
the coach's Sessions page (sailcoach/<unit>/request) with made-up past
sessions, the way a real Pi answers from its InfluxDB. They copy the coach's
sailor list (sailcoach/users) like a real Pi and answer on
sailcoach/<unit>/users/synced; "Copy from boat" gets back only that list.

The boats sail laps of an oval around CENTER_LAT / CENTER_LON, each at its
own speed and starting point, so they spread out on the map.

Install once:   python -m pip install paho-mqtt
Configure with environment variables (PowerShell):
    $env:MQTT_HOST = "gerard-mqtt-11377.northeurope.azurecontainer.io"
    $env:MQTT_USERNAME = "..."
    $env:MQTT_PASSWORD = "..."
    python tools/fleet-sim/fleet_sim.py

Optional:
    UNITS        comma list, default "unit02,unit03,unit04" (unit01 is the real Pi)
    MQTT_PORT    default 1883
    CENTER_LAT / CENTER_LON   default 53.2950 / -6.1300 (Dublin Bay)
    FLAKY_UNIT   one unit that goes quiet for 25 s every 2 min, default the
                 last unit; set to "" to turn it off. Lets you see a card go
                 amber, then red, then green again.

Ctrl+C marks every fake boat offline and stops.
"""

from __future__ import annotations

import json
import math
import os
import random
import signal
import sys
import time
from datetime import datetime, timezone

import paho.mqtt.client as mqtt

HOST = os.getenv("MQTT_HOST", "gerard-mqtt-11377.northeurope.azurecontainer.io")
PORT = int(os.getenv("MQTT_PORT", "1883"))
USER = os.getenv("MQTT_USERNAME")
PASSWORD = os.getenv("MQTT_PASSWORD")
UNITS = [u.strip() for u in os.getenv("UNITS", "unit02,unit03,unit04").split(",") if u.strip()]
CENTER_LAT = float(os.getenv("CENTER_LAT", "53.2950"))
CENTER_LON = float(os.getenv("CENTER_LON", "-6.1300"))
FLAKY_UNIT = os.getenv("FLAKY_UNIT", UNITS[-1] if UNITS else "")
# A boat with no sailor picked: it refuses starts, like a real Pi (test the coach's start gate)
NO_SAILOR_UNIT = os.getenv("NO_SAILOR_UNIT", "")

SAILORS = ["aoife", "cian", "niamh", "oisin", "saoirse", "fionn"]
LAP_A_M, LAP_B_M = 450.0, 220.0       # oval half-length and half-width
M_PER_DEG_LAT = 111_320.0


def iso(t: float) -> str:
    return datetime.fromtimestamp(t, timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")


class FakeBoat:
    def __init__(self, unit: str, index: int):
        self.unit = unit
        self.sailor = None if unit == NO_SAILOR_UNIT else SAILORS[index % len(SAILORS)]
        self.sailor_id = None if self.sailor is None else 100 + index
        self.speed_kn = 3.5 + 1.2 * index + random.uniform(-0.3, 0.3)
        self.angle = index * 2 * math.pi / max(1, len(UNITS))   # start spread round the oval
        self.started = time.time() - random.randint(60, 900)
        self.session_id = f"{unit}_{datetime.now(timezone.utc):%Y%m%d}_sim"
        self.race_state = "idle" if self.sailor is None else "racing"   # idle / countdown / racing / finished
        # three made-up finished sessions on earlier days, newest first
        self.history = []
        for d in (1, 2, 4):
            start = time.time() - d * 86400 - random.randint(0, 3600)
            self.history.append(self.summary(f"{unit}_{datetime.fromtimestamp(start, timezone.utc):%Y%m%d_%H%M%S}",
                                             start, random.randint(1500, 4500)))
        self.gun_at = None
        self.ended = None
        self.users = []          # the coach's sailor list, copied from sailcoach/users
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"fleet-sim-{unit}")
        if USER:
            self.client.username_pw_set(USER, PASSWORD)
        self.client.will_set(f"sailcoach/{unit}/status",
                             json.dumps({"online": False, "device_id": unit}), qos=1, retain=True)

    def connect(self) -> None:
        self.client.on_connect = lambda c, *_: c.subscribe([("sailcoach/race/cmd", 1),
                                                            (f"sailcoach/{self.unit}/request", 1),
                                                            ("sailcoach/users", 1)])
        self.client.on_message = self.on_command
        self.client.connect(HOST, PORT, keepalive=30)
        self.client.loop_start()
        self.publish_state("sim")

    def running(self) -> bool:
        return self.race_state == "racing"

    def publish_state(self, by: str, event: str = "hello") -> None:
        ms = lambda t: int(t * 1000) if t else None
        self.pub("session", {"state": "running" if self.running() else "stopped",
                             "session_id": self.session_id, "device_id": self.unit, "boat_id": self.unit,
                             "started_at": ms(self.started), "ended_at": ms(self.ended), "by": by}, retain=True)
        start = self.gun_at if self.race_state == "countdown" else (self.started if self.race_state != "idle" else None)
        self.pub("race/state", {"boat": self.unit, "event": event, "by": by, "state": self.race_state,
                                "startAt": ms(start), "endAt": ms(self.ended), "session_id": self.session_id,
                                "t": ms(time.time())}, retain=True)

    def event(self, kind: str, **extra) -> None:
        self.pub("event", {"type": kind, "ts": iso(time.time()), "session_id": self.session_id, **extra})

    def start_session(self, t: float, by: str, event: str) -> None:
        self.race_state, self.started, self.ended, self.gun_at = "racing", t, None, None
        self.session_id = f"{self.unit}_{datetime.fromtimestamp(t, timezone.utc):%Y%m%d_%H%M%S}"
        self.publish_state(by, event)
        self.event("session_start", by=by)

    def summary(self, session_id: str, start: float, dur: float) -> dict:
        avg = self.speed_kn + random.uniform(-0.5, 0.5)
        return {"session_id": session_id, "started_at": int(start * 1000), "ended_at": int((start + dur) * 1000),
                "duration_s": int(dur), "distance_nm": round(avg * dur / 3600, 3), "avg_speed_kn": round(avg, 2),
                "max_speed_kn": round(avg + random.uniform(1.5, 3), 2), "avg_heel_deg": round(random.uniform(8, 15), 1),
                "max_heel_deg": round(random.uniform(22, 35), 1), "boat_id": self.unit, "sailor": self.sailor,
                "coach_session": None}

    def answer(self, req: dict) -> None:
        rid = str(req.get("req_id", ""))[:40]
        out = {"req_id": rid, "ok": True, "type": req.get("type"), "device_id": self.unit, "t": int(time.time() * 1000)}
        if req.get("type") == "sessions":
            out["sessions"] = self.history
            if self.running():
                out["running"] = {"session_id": self.session_id, "started_at": int(self.started * 1000)}
        elif req.get("type") == "users":
            out["users"] = self.users
        elif req.get("type") == "session":
            s = next((h for h in self.history if h["session_id"] == req.get("session_id")), None)
            if not s:
                out.update(ok=False, error="no such session")
            else:
                out["session_id"] = s["session_id"]
                out["fields"] = ["t", "speed_kn", "max_speed_kn", "heel_deg", "pitch_deg", "boom_deg", "heading_deg"]
                pts, t, spd = [], s["started_at"], s["avg_speed_kn"]
                while t < s["ended_at"]:
                    k = (t - s["started_at"]) / 60000
                    v = max(0, spd + 1.2 * math.sin(k / 3) + random.uniform(-0.4, 0.4))
                    heel = 12 * math.copysign(1, math.sin(k / 7)) + random.uniform(-4, 4)
                    pts.append([t, round(v, 1), round(v + random.uniform(0.3, 1.2), 1), round(heel, 1),
                                round(random.uniform(-2, 2), 1), round(-heel * 3, 1), round((k * 20) % 360, 1)])
                    t += 10000
                out["points"] = pts
        else:
            out.update(ok=False, error="unknown request type")
        self.client.publish(f"sailcoach/{self.unit}/response/{rid}", json.dumps(out), qos=1)
        print(f"  {self.unit}: answered {req.get('type')} request {rid}")

    def copy_users(self, msg: dict) -> None:
        """Like the Pi's "Sailors from coach": keep the list, report the copy."""
        users = [u for u in msg.get("users", []) if isinstance(u, dict)]
        self.users = users
        self.pub("users/synced", {"device_id": self.unit, "version": msg.get("version", 0), "count": len(users),
                                  "copied": len(users), "clashes": [],
                                  "max_user_id": max([int(u.get("user_id", 0)) for u in users] or [0]),
                                  "t": int(time.time() * 1000)}, retain=True)
        print(f"  {self.unit}: copied {len(users)} users")

    def on_command(self, _client, _userdata, message) -> None:
        try:
            c = json.loads(message.payload)
        except ValueError:
            return
        if message.topic == "sailcoach/users":
            self.copy_users(c)
            return
        if message.topic.endswith("/request"):
            self.answer(c)
            return
        if c.get("boat") not in ("all", self.unit):
            return
        cmd, by, now = str(c.get("cmd", "")).lower(), c.get("source", "shore"), time.time()
        cmd = {"session_start": "start", "session_stop": "stop"}.get(cmd, cmd)
        if cmd in ("start", "countdown") and not self.running() and self.sailor is None:
            self.event("start_refused", by=by, reason="no sailor picked")
        elif cmd == "start" and not self.running():
            self.start_session(now, by, "start")
        elif cmd == "countdown" and not self.running():
            secs = min(600, max(1, float(c.get("seconds") or 10)))
            at = c.get("start_at")
            ok = isinstance(at, (int, float)) and now < at / 1000 <= now + secs + 5
            self.race_state, self.gun_at = "countdown", (at / 1000 if ok else now + secs)
            self.publish_state(by, "countdown")
            self.event("countdown", by=by, seconds=round(self.gun_at - now))
        elif cmd == "stop" and self.race_state == "countdown":
            self.race_state, self.gun_at = "idle", None
            self.publish_state(by, "stop")
            self.event("countdown_cancel", by=by)
        elif cmd == "stop" and self.running():
            self.race_state, self.ended = "finished", now
            self.history.insert(0, self.summary(self.session_id, self.started, now - self.started))
            self.publish_state(by, "stop")
            self.event("session_stop", by=by, duration_s=round(now - self.started))
        print(f"  {self.unit}: {cmd} from {by} -> {self.race_state}")

    def check_gun(self, now: float) -> None:
        if self.race_state == "countdown" and now >= self.gun_at:
            self.start_session(self.gun_at, "coach", "gun")

    def pub(self, kind: str, payload: dict, retain: bool = False) -> None:
        self.client.publish(f"sailcoach/{self.unit}/{kind}", json.dumps(payload),
                            qos=1 if retain else 0, retain=retain)

    def step(self, dt: float) -> tuple[float, float, float]:
        # move along the oval: arc length per second = speed
        speed_ms = self.speed_kn * 0.514444
        r = math.hypot(LAP_A_M * math.sin(self.angle), LAP_B_M * math.cos(self.angle))
        self.angle = (self.angle + speed_ms * dt / max(r, 1.0)) % (2 * math.pi)
        x = LAP_A_M * math.cos(self.angle)          # metres east
        y = LAP_B_M * math.sin(self.angle)          # metres north
        dx, dy = -LAP_A_M * math.sin(self.angle), LAP_B_M * math.cos(self.angle)
        heading = (math.degrees(math.atan2(dx, dy)) + 360) % 360
        lat = CENTER_LAT + y / M_PER_DEG_LAT
        lon = CENTER_LON + x / (M_PER_DEG_LAT * math.cos(math.radians(CENTER_LAT)))
        return lat, lon, heading

    def quiet(self, now: float) -> bool:
        return self.unit == FLAKY_UNIT and (now % 120) > 95

    def publish_live(self, now: float, dt: float) -> None:
        lat, lon, heading = self.step(dt)
        if self.quiet(now):
            return
        wind_from = 270.0                                    # wind from the west
        awa = ((wind_from - heading + 180) % 360) - 180      # -180..180
        sog = max(0.0, self.speed_kn + random.uniform(-0.4, 0.4))
        self.pub("live", {
            "ts": iso(now), "device_id": self.unit, "boat_id": self.unit, "sailor": self.sailor,
            "sailor_id": self.sailor_id,
            "session_id": self.session_id if self.running() else None,
            "session_state": "running" if self.running() else "stopped",
            "lat": round(lat, 6), "lon": round(lon, 6), "sog_kn": round(sog, 2),
            "cog_deg": round(heading, 1), "sats": 9, "source": "sim",
            "heading_deg": round((heading + random.uniform(-3, 3)) % 360, 1),
            "heel_deg": round(math.copysign(8 + 10 * abs(math.sin(math.radians(awa))), awa)
                              + random.uniform(-2, 2), 1),
            "pitch_deg": round(random.uniform(-2, 2), 1),
            "boom_deg": round(-math.copysign(min(80, abs(awa) / 2), awa), 1),
            "vane_deg": round(awa + random.uniform(-4, 4), 1),
        })

    def publish_status(self, now: float) -> None:
        quiet = self.quiet(now)
        self.pub("status", {
            "online": True, "ts": iso(now), "device_id": self.unit, "gateway_online": not quiet,
            "hull_ok": not quiet, "boom_ok": not quiet, "vane_ok": not quiet, "gps_fix": not quiet,
            "gps_source": "sim", "wifi_rssi_dbm": random.randint(-72, -55),
            "hull_hz": 10.0, "boom_hz": 19.8, "boom_battery_v": round(3.95 - (now - self.started) / 36000, 2),
            "session_state": "running" if self.running() else "stopped",
        }, retain=True)

    def offline(self) -> None:
        self.pub("status", {"online": False, "device_id": self.unit}, retain=True)
        self.client.loop_stop()
        self.client.disconnect()


def main() -> int:
    if not UNITS:
        print("UNITS is empty")
        return 1
    boats = [FakeBoat(u, i) for i, u in enumerate(UNITS)]
    for b in boats:
        b.connect()
    print(f"fleet-sim: {', '.join(UNITS)} -> {HOST}:{PORT}"
          + (f" ({FLAKY_UNIT} drops out 25 s every 2 min)" if FLAKY_UNIT else ""))

    running = True

    def stop(*_):
        nonlocal running
        running = False
    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)

    last = time.time()
    last_status = 0.0
    while running:
        now = time.time()
        dt, last = now - last, now
        for b in boats:
            b.check_gun(now)
            b.publish_live(now, dt)
        if now - last_status >= 10:
            last_status = now
            for b in boats:
                b.publish_status(now)
        time.sleep(max(0.0, 1.0 - (time.time() - now)))

    for b in boats:
        b.offline()
    print("fleet-sim: stopped, boats marked offline")
    return 0


if __name__ == "__main__":
    sys.exit(main())
