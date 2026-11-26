"""Fake boats for testing the coach dashboard (Azure phase 2).

Each fake boat publishes the same topics a real Pi sends to the Azure broker:
  sailcoach/<unit>/live     every second (position, speed, heading, heel, boom, vane)
  sailcoach/<unit>/status   retained, every 10 s, Last Will {"online":false}
  sailcoach/<unit>/session  retained, one running session per boat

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

SAILORS = ["aoife", "cian", "niamh", "oisin", "saoirse", "fionn"]
LAP_A_M, LAP_B_M = 450.0, 220.0       # oval half-length and half-width
M_PER_DEG_LAT = 111_320.0


def iso(t: float) -> str:
    return datetime.fromtimestamp(t, timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")


class FakeBoat:
    def __init__(self, unit: str, index: int):
        self.unit = unit
        self.sailor = SAILORS[index % len(SAILORS)]
        self.speed_kn = 3.5 + 1.2 * index + random.uniform(-0.3, 0.3)
        self.angle = index * 2 * math.pi / max(1, len(UNITS))   # start spread round the oval
        self.started = time.time() - random.randint(60, 900)
        self.session_id = f"{unit}_{datetime.now(timezone.utc):%Y%m%d}_sim"
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"fleet-sim-{unit}")
        if USER:
            self.client.username_pw_set(USER, PASSWORD)
        self.client.will_set(f"sailcoach/{unit}/status",
                             json.dumps({"online": False, "device_id": unit}), qos=1, retain=True)

    def connect(self) -> None:
        self.client.connect(HOST, PORT, keepalive=30)
        self.client.loop_start()
        self.pub("session", {"state": "running", "session_id": self.session_id, "device_id": self.unit,
                             "boat_id": self.unit, "started_at": int(self.started * 1000),
                             "ended_at": None, "by": "sim"}, retain=True)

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
            "session_id": self.session_id, "session_state": "running",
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
            "session_state": "running",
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
