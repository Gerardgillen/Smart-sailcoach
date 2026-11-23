// Fake ESP32: publishes sensor data like the real boat
const mqtt = require('mqtt'); const c = mqtt.connect('mqtt://localhost:1883');
let t0 = Date.now();
c.on('connect', () => setInterval(() => {
  const t = (Date.now()-t0)/1000;
  const hdg = (40 + 10*Math.sin(t/8) + 360) % 360;
  c.publish('sailcoach/boat1/telemetry', JSON.stringify({heading: hdg, roll: 15+4*Math.sin(t/3), gps:{sog: 4.5+Math.sin(t/5), fix:true}, wind: -38 + 6*Math.sin(t/6)}));
}, 250));
