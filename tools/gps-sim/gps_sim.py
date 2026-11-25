#!/usr/bin/env python3
"""Simulated GPS publisher for the dinghy monitoring demo.
Moves a point in a straight line from a start lat/lon and publishes to MQTT.
All settings come from environment variables (see docker-compose.yml)."""
import json, math, os, time
import paho.mqtt.client as mqtt

START_LAT  = float(os.getenv("START_LAT", "53.2950"))   # e.g. Dun Laoghaire
START_LON  = float(os.getenv("START_LON", "-6.1300"))
SPEED_KMH  = float(os.getenv("SPEED_KMH", "12"))        # target speed over ground
HEADING    = float(os.getenv("HEADING_DEG", "0"))       # 0 = north (latitude only), 90 = east
RATE_HZ    = float(os.getenv("RATE_HZ", "2"))           # messages per second
BROKER     = os.getenv("MQTT_HOST", "localhost")
PORT       = int(os.getenv("MQTT_PORT", "1883"))
TOPIC      = os.getenv("MQTT_TOPIC", "GPSSimData")

M_PER_DEG_LAT = 111_320.0

def main():
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="gps-sim")
    while True:  # wait for broker on boot
        try:
            client.connect(BROKER, PORT, 60); break
        except OSError as e:
            print(f"Broker not ready ({e}), retrying..."); time.sleep(2)
    client.loop_start()

    lat, lon = START_LAT, START_LON
    speed_ms = SPEED_KMH / 3.6
    dt = 1.0 / RATE_HZ
    step_m = speed_ms * dt
    print(f"Publishing to '{TOPIC}' at {RATE_HZ} Hz, {SPEED_KMH} km/h, step {step_m:.2f} m")

    # time.monotonic() for the timing: the Pi has no clock battery, so
    # time.time() can jump months forward when NTP sets the clock after boot.
    # With time.time() the loop then "caught up" by publishing as fast as it
    # could (thousands of messages a second) and swamped Mosquitto/Node-RED.
    # prev_t one step back, so the first message's speed is right (not ~0 s apart)
    prev_lat, prev_lon, prev_t = lat, lon, time.monotonic() - dt
    next_t = time.monotonic()
    while True:
        h = math.radians(HEADING)
        lat += (step_m * math.cos(h)) / M_PER_DEG_LAT
        lon += (step_m * math.sin(h)) / (M_PER_DEG_LAT * math.cos(math.radians(lat)))
        now = time.monotonic()

        # Speed over ground calculated from position change (like you would with real GPS)
        dy = (lat - prev_lat) * M_PER_DEG_LAT
        dx = (lon - prev_lon) * M_PER_DEG_LAT * math.cos(math.radians(lat))
        sog_ms = math.hypot(dx, dy) / max(now - prev_t, 1e-6)
        prev_lat, prev_lon, prev_t = lat, lon, now

        payload = {
            "lat": round(lat, 7), "lon": round(lon, 7),
            "sog_kmh": round(sog_ms * 3.6, 2),
            "sog_knots": round(sog_ms * 1.943844, 2),
            "cog_deg": HEADING,
            "fix": True, "simulated": True,
            "timestamp": int(time.time() * 1000),
        }
        client.publish(TOPIC, json.dumps(payload))
        next_t += dt
        delay = next_t - time.monotonic()
        if delay < 0:              # fell behind: carry on from now, never burst to catch up
            next_t = time.monotonic()
            delay = 0
        time.sleep(delay)

if __name__ == "__main__":
    main()
