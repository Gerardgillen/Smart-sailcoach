// ─────────────────────────────────────────────────────────────────
//  ESP32 dual-Nicla BLE → MQTT gateway
//
//  hull ─┐
//                    ├─ BLE ─► ESP32 ─ Wi-Fi/MQTT ─► Raspberry Pi (Node-RED)
//  boom ─┘
//
//  Both Niclas send 20-byte packets:
//    ver | acc | RV quat (4×int16) | GRV quat (4×int16) | seq(uint16)
//    RV  = with compass (heading)   GRV = gyro only (boom angle)
//  NiclaMain also alternates packet v3:
//    ver | reserved | accel x,y,z (3×int16) | reserved | seq(uint16)
//  The Nicla disconnect test sends packet v4 immediately before disconnecting.
//
//  MQTT topics published:
//    raw/hull  {"heading_deg","heel_deg","pitch_deg","qw".."qz","cal_acc","seq","uptime_ms"}
//                          (heading/roll/pitch keep your existing UI working)
//    raw/boom  {"qw".."qz","cal_acc","seq","uptime_ms"}
//    raw/accel {"ax_g","ay_g","az_g","seq","uptime_ms"}
//    q* = RV (compass) quaternion, g* = GRV (gyro-only) quaternion
//    raw/vane  {"valid","raw","sensor_deg","north_raw","angle_deg","uptime_ms"}
//    gw/status link health, every 2 s (retained, with Last Will)
//
//  MQTT topic subscribed:
//    gw/cmd    {"cmd":"vane_set_north"} saves the vane's current raw angle
//              as north (0°) in flash; the reply goes to gw/ack
//
//  Libraries: NimBLE-Arduino 2.x, PubSubClient
// ─────────────────────────────────────────────────────────────────
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <cmath>
#include <cstring>
#include <TinyGPSPlus.h>
#include <Wire.h>
#include <Preferences.h>

// ── Wi-Fi credentials ────────────────────────────────────────────
// SSIDs and passwords live in include/secrets.h, which git ignores.
// Copy include/secrets.example.h to include/secrets.h and fill it in.
#include "secrets.h"

struct WifiCredential {
  const char *ssid;
  const char *password;
};

const WifiCredential WIFI_NETWORKS[] = {
  {HOTSPOT_SSID, HOTSPOT_PASSWORD},
  {TEST_WIFI_SSID, TEST_WIFI_PASSWORD},
  {PROD_WIFI_SSID, PROD_WIFI_PASSWORD},
  
};
const size_t WIFI_NETWORK_COUNT =
    sizeof(WIFI_NETWORKS) / sizeof(WIFI_NETWORKS[0]);

// ── Wind vane encoder ──────────────────────────────────────────────
constexpr int VANE_SDA_PIN = 21;
constexpr int VANE_SCL_PIN = 22;

constexpr uint8_t AS5600_ADDR = 0x36;
constexpr uint8_t AS5600_STATUS_REG = 0x0B;
constexpr uint8_t AS5600_RAW_ANGLE_REG = 0x0C;
constexpr uint8_t AS5600_CONF_H_REG = 0x07;  // WD | FTH[2:0] | SF[1:0]
constexpr uint8_t AS5600_CONF_L_REG = 0x08;  // PWMF | OUTS | HYST[1:0] | PM[1:0]

// Vane smoothing, tuned with firmware/wind-vane/vane-tuning (keep in step).
// The vane is read at 50 Hz; each reading goes through a deadband and an
// exponential moving average that goes the short way round the circle.
constexpr float VANE_ALPHA = 0.05f;          // EMA weight per 50 Hz sample (~0.4 s)
constexpr float VANE_DEADBAND_DEG = 1.0f;    // ignore changes smaller than this
constexpr float VANE_MAX_RATE_DPS = 0.0f;    // max deg/s the output may move, 0 = off
constexpr uint8_t VANE_CHIP_SF = 0;          // AS5600 slow filter 16x
constexpr uint8_t VANE_CHIP_FTH = 0;         // AS5600 fast filter off
constexpr uint8_t VANE_CHIP_HYST = 0;        // AS5600 hysteresis off
float vaneSmoothDeg = 0.0f;                  // smoothed angle after north, 0..360
bool vaneSmoothInit = false;

float vaneSensorDeg = 0.0f;
uint16_t vaneRaw = 0;
bool vaneValid = false;
uint32_t lastVaneReadMs = 0;
bool vaneReadBackoff = false;

// North (0°) calibration: the raw AS5600 count (0..4095) that means 0°.
// Saved in flash (NVS) by the "Set North" button so it survives power cycles.
Preferences prefs;
const char *PREFS_NAMESPACE = "vane";
const char *PREFS_NORTH_KEY = "north_raw";
uint16_t vaneNorthRaw = 0;

// ── GPS ───────────────────────────────────────────────────────────
constexpr int GPS_RX_PIN = 16;
constexpr int GPS_TX_PIN = 17;
constexpr int GPS_BAUD = 9600;
TinyGPSPlus gps;
HardwareSerial gpsSerial(2);

// ── MQTT ─────────────────────────────────────────────────────────
const char *MQTT_HOST = "r00270461pi.local";  // Raspberry Pi
const int   MQTT_PORT = 1883;
const char *MQTT_USER = "";
const char *MQTT_PASSWORD = "";
char MQTT_CLIENT_ID[32];
char ESP32_MAC[13];
const char *TOPIC_HULL        = "raw/hull";
const char *TOPIC_BOOM        = "raw/boom";
const char *TOPIC_ACCEL       = "raw/accel";
const char *TOPIC_STATUS      = "gw/status";
const char *TOPIC_GPS         = "raw/gps";
const char *TOPIC_VANE        = "raw/vane";
const char *TOPIC_CMD         = "gw/cmd";    // commands in (from Node-RED)
const char *TOPIC_ACK         = "gw/ack";    // command replies out
const char *FW_VERSION        = "1.1.0";

// ── Timing ───────────────────────────────────────────────────────
const uint32_t SCAN_TIME_MS       = 5000;  // one discovery scan
const uint32_t CONNECT_TIMEOUT_MS = 5000;  // default is 30 s and blocks loop()
const uint32_t RETRY_GAP_MS       = 2000;  // wait between connect attempts
const uint32_t DATA_TIMEOUT_MS    = 3000;  // no notifications → force reconnect
const uint32_t STATUS_MS          = 2000;
const uint32_t PUBLISH_MIN_MS     = 50;   // max 20 Hz per topic to MQTT
const uint32_t GPS_PUBLISH_MS     = 1000;
const uint32_t GPS_SERIAL_MS      = 1000;
const uint32_t ENCODER_READ_MS    = 20;   // vane read rate, 50 Hz (matches the smoothing)
const uint32_t VANE_PUBLISH_MS    = 100;  // raw/vane publish rate, 10 Hz
const uint32_t VANE_ERROR_RETRY_MS = 3000;

// ── One struct per Nicla ─────────────────────────────────────────
struct Peer {
  const char *name;
  NimBLEUUID svcUuid;
  NimBLEUUID chrUuid;
  NimBLEClient *client = nullptr;
  NimBLEAddress addr;
  bool found = false;        // seen in a scan, address known
  bool subscribed = false;   // notifications enabled
  uint32_t lastTryMs = 0;
  uint32_t connectedAtMs = 0;
  // latest sample (written in BLE task, read in loop → protected by mux)
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  float q[8] = {1, 0, 0, 0, 1, 0, 0, 0};  // [0..3] RV, [4..7] GRV
  int16_t accel[3] = {0, 0, 0};            // raw BHY2 acceleration, mg
  uint8_t acc = 0;                         // compass accuracy 0-3
  uint32_t seq = 0;
  uint16_t orientationSeq = 0;
  uint16_t accelSeq = 0;
  uint16_t lastSeq = 0;
  bool seqInitialized = false;
  uint32_t drops = 0;
  uint32_t orientationUptimeMs = 0;
  uint32_t accelUptimeMs = 0;
  uint32_t lastRxMs = 0;
  uint32_t rxCount = 0;      // packets received since last status
  uint32_t badCount = 0;     // wrong-length / invalid packets
  uint32_t disconnectTestCount = 0;
  bool fresh = false;
  bool accelFresh = false;
  uint32_t hullLastPubMs = 0;
  uint32_t boomLastPubMs = 0;
  uint32_t accelLastPubMs = 0;
  int lastDisconnectReason = 0;
  uint32_t disconnects = 0;
  // Optional battery characteristic (NiclaBoom only): uint16 millivolts
  NimBLEUUID battUuid;
  bool hasBatt = false;
  uint16_t batteryMv = 0;
  uint32_t batteryRxMs = 0;

  Peer(const char *n, const char *s, const char *c, const char *b = nullptr)
      : name(n), svcUuid(s), chrUuid(c) {
    if (b) { battUuid = NimBLEUUID(b); hasBatt = true; }
  }
};

Peer hull("hull", "e905de3e-0000-44de-92c4-bb6e0bbb0212",
            "917649a1-d98e-11e5-9eec-0222a5d5c51b");
Peer boom("boom", "a7c1b3f0-1234-4abc-9def-1a2b3c4d5e6f",
          "b8d2c4e1-5678-4bcd-aefc-6f7e8d9c0a1b",
          "c9e3d5f2-9abc-4cde-8f01-2b3c4d5e6f70");   // battery (NiclaBoom fw with battery)
Peer *peers[] = {&hull, &boom};

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
uint32_t lastWifiTry = 0, lastMqttTry = 0, lastStatus = 0;
uint32_t lastGpsPublish = 0;
uint32_t lastGpsSerial = 0;
uint32_t wifiAttemptStarted = 0;
size_t wifiNetworkIndex = 0;
bool wifiAttemptActive = false;
bool wifiWasConnected = false;
String wifiConnectedSsid;

// ── Helpers ──────────────────────────────────────────────────────
bool isConnected(Peer &p) { return p.client && p.client->isConnected(); }

// Same ZYX maths as your original NiclaMain code, now done on the ESP32
void quatToEuler(const float q[4], float &heading, float &roll, float &pitch) {
  float w = q[0], x = q[1], y = q[2], z = q[3];
  heading = atan2f(2.0f * (w * z + x * y), 1.0f - 2.0f * (y * y + z * z));
  float sinp = 2.0f * (w * y - z * x);
  pitch = (fabsf(sinp) >= 1.0f) ? copysignf(M_PI / 2.0f, sinp) : asinf(sinp);
  roll = atan2f(2.0f * (w * x + y * z), 1.0f - 2.0f * (x * x + y * y));
  heading *= 180.0f / M_PI;
  roll *= 180.0f / M_PI;
  pitch *= 180.0f / M_PI;
  if (heading < 0.0f) heading += 360.0f;
}

bool as5600Read(uint8_t reg, uint8_t *buf, uint8_t count) {
  Wire.beginTransmission(AS5600_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(AS5600_ADDR, count) != count) return false;
  for (uint8_t i = 0; i < count; i++) buf[i] = Wire.read();
  return true;
}

// Writes the AS5600 filter settings (not burned into the chip, so done at
// every boot). Returns false if the chip did not answer.
bool configureVaneChip() {
  uint8_t c[2];
  if (!as5600Read(AS5600_CONF_H_REG, c, 2)) return false;
  c[0] = (c[0] & ~0x1F) | ((VANE_CHIP_FTH & 0x07) << 2) | (VANE_CHIP_SF & 0x03);
  c[1] = (c[1] & ~0x0C) | ((VANE_CHIP_HYST & 0x03) << 2);
  Wire.beginTransmission(AS5600_ADDR);
  Wire.write(AS5600_CONF_H_REG);
  Wire.write(c[0]);
  Wire.write(c[1]);
  return Wire.endTransmission() == 0;
}

float vaneAngleDeg();

// Deadband, then EMA the short way round the circle, then optional rate limit.
void smoothVane(float dt) {
  float a = vaneAngleDeg();
  if (!vaneSmoothInit) {
    vaneSmoothDeg = a;
    vaneSmoothInit = true;
    return;
  }
  float diff = fmodf(a - vaneSmoothDeg + 540.0f, 360.0f) - 180.0f;
  if (fabsf(diff) < VANE_DEADBAND_DEG) return;
  float step = VANE_ALPHA * diff;
  if (VANE_MAX_RATE_DPS > 0.0f) {
    float maxStep = VANE_MAX_RATE_DPS * dt;
    step = constrain(step, -maxStep, maxStep);
  }
  vaneSmoothDeg = fmodf(vaneSmoothDeg + step + 360.0f, 360.0f);
}

void readVane() {
  uint32_t now = millis();
  uint32_t retryIntervalMs =
      vaneReadBackoff ? VANE_ERROR_RETRY_MS : ENCODER_READ_MS;
  if (now - lastVaneReadMs < retryIntervalMs) return;
  lastVaneReadMs = now;

  uint8_t status;
  if (!as5600Read(AS5600_STATUS_REG, &status, 1)) {
    vaneValid = false;
    vaneReadBackoff = true;
    return;
  }

  if (!(status & 0x20)) {
    vaneValid = false;
    vaneReadBackoff = false;
    return;
  }

  uint8_t bytes[2];
  if (!as5600Read(AS5600_RAW_ANGLE_REG, bytes, 2)) {
    vaneValid = false;
    vaneReadBackoff = true;
    return;
  }

  vaneRaw = ((uint16_t(bytes[0]) << 8) | bytes[1]) & 0x0FFF;
  vaneSensorDeg = vaneRaw * (360.0f / 4096.0f);
  vaneValid = true;
  vaneReadBackoff = false;
  smoothVane(ENCODER_READ_MS / 1000.0f);
}

// Wind angle after the north calibration: (raw - north + 360) % 360,
// worked out in raw counts so it is exact.
float vaneAngleDeg() {
  uint16_t counts = (uint16_t)((vaneRaw + 4096 - vaneNorthRaw) & 0x0FFF);
  return counts * (360.0f / 4096.0f);
}

void loadVaneNorth() {
  prefs.begin(PREFS_NAMESPACE, false);  // read-write so a first boot does not log NOT_FOUND
  vaneNorthRaw = prefs.getUShort(PREFS_NORTH_KEY, 0) & 0x0FFF;
  prefs.end();
  Serial.printf("[VANE] north offset loaded: raw %u (%.2f deg)\n", vaneNorthRaw,
                vaneNorthRaw * (360.0f / 4096.0f));
}

bool saveVaneNorth(uint16_t raw) {
  prefs.begin(PREFS_NAMESPACE, false);
  bool ok = prefs.putUShort(PREFS_NORTH_KEY, raw & 0x0FFF) == sizeof(uint16_t);
  prefs.end();
  if (ok) {
    vaneNorthRaw = raw & 0x0FFF;
    vaneSmoothInit = false;  // jump straight to the new angle, no slow swing
  }
  return ok;
}

// ── Notification handling (runs in the NimBLE task) ─────────────
void handlePacket(Peer &p, const uint8_t *data, size_t len) {
  if (len != 20) {
    portENTER_CRITICAL(&p.mux);
    p.badCount++;
    portEXIT_CRITICAL(&p.mux);
    return;
  }

  uint16_t seq;
  memcpy(&seq, data + 18, 2);
  uint32_t arrivalMs = millis();

  if (data[0] == 2) {
    float q[8];
    for (int i = 0; i < 8; i++) {
      int16_t s;
      memcpy(&s, data + 2 + 2 * i, 2);
      q[i] = s / 16384.0f;
    }
    // Both quaternions must have length ≈ 1, otherwise the packet is garbage.
    for (int k = 0; k < 2; k++) {
      const float *v = q + 4 * k;
      float n = v[0]*v[0] + v[1]*v[1] + v[2]*v[2] + v[3]*v[3];
      if (n < 0.8f || n > 1.2f) {
        portENTER_CRITICAL(&p.mux);
        p.badCount++;
        portEXIT_CRITICAL(&p.mux);
        return;
      }
    }

    portENTER_CRITICAL(&p.mux);
    if (p.seqInitialized) {
      uint16_t delta = seq - p.lastSeq;
      if (delta > 1) p.drops += delta - 1;
    } else {
      p.seqInitialized = true;
    }
    p.lastSeq = seq;
    memcpy(p.q, q, sizeof(q));
    p.acc = data[1];
    p.orientationSeq = seq;
    p.seq = seq;
    p.orientationUptimeMs = arrivalMs;
    p.lastRxMs = arrivalMs;
    p.rxCount++;
    p.fresh = true;
    portEXIT_CRITICAL(&p.mux);
  } else if (data[0] == 3) {
    int16_t accel[3];
    memcpy(accel, data + 2, sizeof(accel));

    portENTER_CRITICAL(&p.mux);
    if (p.seqInitialized) {
      uint16_t delta = seq - p.lastSeq;
      if (delta > 1) p.drops += delta - 1;
    } else {
      p.seqInitialized = true;
    }
    p.lastSeq = seq;
    memcpy(p.accel, accel, sizeof(accel));
    p.accelSeq = seq;
    p.seq = seq;
    p.accelUptimeMs = arrivalMs;
    p.lastRxMs = arrivalMs;
    p.rxCount++;
    p.accelFresh = true;
    portEXIT_CRITICAL(&p.mux);
  } else if (data[0] == 4) {
    uint32_t connectedFor;
    memcpy(&connectedFor, data + 2, sizeof(connectedFor));
    portENTER_CRITICAL(&p.mux);
    p.disconnectTestCount++;
    portEXIT_CRITICAL(&p.mux);
    Serial.printf("[%s] disconnect test packet, connected_ms=%lu\n",
                  p.name, (unsigned long)connectedFor);
  } else {
    portENTER_CRITICAL(&p.mux);
    p.badCount++;
    portEXIT_CRITICAL(&p.mux);
  }
}

// ── Client callbacks: now we SEE disconnects and why ────────────
class ClientCB : public NimBLEClientCallbacks {
 public:
  explicit ClientCB(Peer &p) : peer(p) {}
  void onConnect(NimBLEClient *c) override {
    Serial.printf("[%s] link up (%s)\n", peer.name,
                  c->getPeerAddress().toString().c_str());
  }
  void onConnectFail(NimBLEClient *, int reason) override {
    Serial.printf("[%s] connect FAILED, reason=%d (%s)\n", peer.name, reason,
                  NimBLEUtils::returnCodeToString(reason));
  }
  void onDisconnect(NimBLEClient *, int reason) override {
    peer.subscribed = false;
    portENTER_CRITICAL(&peer.mux);
    peer.lastDisconnectReason = reason;
    peer.disconnects++;
    peer.drops = 0;
    peer.seqInitialized = false;
    peer.lastSeq = 0;
    peer.fresh = false;
    peer.accelFresh = false;
    peer.rxCount = 0;
    portEXIT_CRITICAL(&peer.mux);
    Serial.printf("[%s] DISCONNECTED, reason=%d (%s)\n", peer.name, reason,
                  NimBLEUtils::returnCodeToString(reason));
  }
 private:
  Peer &peer;
};
ClientCB hullCB(hull), boomCB(boom);

// ── Scanning ─────────────────────────────────────────────────────
class ScanCB : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *dev) override {
    for (Peer *p : peers) {
      if (!p->found && !isConnected(*p) &&
          dev->isAdvertisingService(p->svcUuid)) {
        p->addr = dev->getAddress();
        p->found = true;
        Serial.printf("[SCAN] found %s at %s, RSSI %d dBm\n", p->name,
                      p->addr.toString().c_str(), dev->getRSSI());
      }
    }
    // Stop as soon as nothing is left to look for → frees the radio
    bool missing = false;
    for (Peer *p : peers)
      if (!p->found && !isConnected(*p)) missing = true;
    if (!missing) NimBLEDevice::getScan()->stop();
  }
  void onScanEnd(const NimBLEScanResults &, int) override {}
};
ScanCB scanCB;

// ── Connect + subscribe (only called while NOT scanning) ─────────
bool connectPeer(Peer &p) {
  p.lastTryMs = millis();
  if (!p.client) {
    p.client = NimBLEDevice::createClient();
    p.client->setClientCallbacks(&p == &boom ? (NimBLEClientCallbacks *)&boomCB
                                             : (NimBLEClientCallbacks *)&hullCB,
                                 false);
    p.client->setConnectTimeout(CONNECT_TIMEOUT_MS);
    // interval 15–30 ms, latency 0, supervision timeout 4 s (units of 10 ms).
    // A longer supervision timeout tolerates the radio being shared with Wi-Fi.
    p.client->setConnectionParams(12, 24, 0, 400);
  }

  Serial.printf("[%s] connecting...\n", p.name);
  if (!p.client->connect(p.addr)) {
    p.found = false;            // re-scan: the address may have changed
    return false;
  }

  NimBLERemoteService *svc = p.client->getService(p.svcUuid);
  NimBLERemoteCharacteristic *chr = svc ? svc->getCharacteristic(p.chrUuid) : nullptr;
  if (!chr || !chr->canNotify()) {
    Serial.printf("[%s] service/characteristic missing – wrong firmware?\n", p.name);
    p.client->disconnect();
    p.found = false;
    return false;
  }

  Peer *pp = &p;
  bool ok = chr->subscribe(true, [pp](NimBLERemoteCharacteristic *, uint8_t *d,
                                      size_t l, bool) { handlePacket(*pp, d, l); });
  if (!ok) {
    Serial.printf("[%s] subscribe failed\n", p.name);
    p.client->disconnect();
    return false;
  }

  // Battery voltage: optional, so older NiclaBoom firmware still connects
  if (p.hasBatt) {
    NimBLERemoteCharacteristic *bat = svc->getCharacteristic(p.battUuid);
    if (bat) {
      auto onBatt = [pp](const uint8_t *d, size_t l) {
        if (l < 2) return;
        uint16_t mv;
        memcpy(&mv, d, 2);
        portENTER_CRITICAL(&pp->mux);
        pp->batteryMv = mv;
        pp->batteryRxMs = millis();
        portEXIT_CRITICAL(&pp->mux);
      };
      NimBLEAttValue v = bat->readValue();
      onBatt(v.data(), v.size());
      if (bat->canNotify())
        bat->subscribe(true, [onBatt](NimBLERemoteCharacteristic *, uint8_t *d,
                                      size_t l, bool) { onBatt(d, l); });
    } else {
      Serial.printf("[%s] no battery characteristic (older firmware)\n", p.name);
    }
  }

  p.subscribed = true;
  p.connectedAtMs = millis();
  p.lastRxMs = millis();       // start the data watchdog now
  Serial.printf("[%s] connected + subscribed, MTU %u\n", p.name, p.client->getMTU());
  return true;
}

// ── BLE manager: scan OR connect, never both at once ─────────────
void manageBle() {
  NimBLEScan *scan = NimBLEDevice::getScan();
  uint32_t now = millis();

  // Data watchdog: connected but silent → drop and reconnect
  for (Peer *p : peers) {
    if (isConnected(*p) && p->subscribed && now - p->lastRxMs > DATA_TIMEOUT_MS) {
      Serial.printf("[%s] no data for %lu ms → reconnecting\n", p->name,
                    (unsigned long)(now - p->lastRxMs));
      p->client->disconnect();
    }
  }

  if (scan->isScanning()) return;   // let the scan finish first

  // Connect to any peer whose address we know
  for (Peer *p : peers) {
    if (!isConnected(*p) && p->found && now - p->lastTryMs > RETRY_GAP_MS) {
      connectPeer(*p);
      return;                       // one connection attempt per loop
    }
  }

  // Still missing someone? scan for them
  for (Peer *p : peers) {
    if (!isConnected(*p) && !p->found) {
      scan->start(SCAN_TIME_MS, false, true);
      return;
    }
  }
}

// ── Wi-Fi / MQTT ─────────────────────────────────────────────────
void startWifiAttempt() {
  const WifiCredential &network = WIFI_NETWORKS[wifiNetworkIndex];
  lastWifiTry = millis();
  wifiAttemptStarted = lastWifiTry;
  wifiAttemptActive = true;
  Serial.printf("[WIFI] trying %s (%lu/%lu)\n", network.ssid,
                (unsigned long)(wifiNetworkIndex + 1),
                (unsigned long)WIFI_NETWORK_COUNT);
  WiFi.disconnect();
  WiFi.begin(network.ssid, network.password);
}

void manageNetwork() {
  uint32_t now = millis();
  bool wifiConnected = WiFi.status() == WL_CONNECTED;
  if (wifiConnected && !wifiWasConnected) {
    wifiWasConnected = true;
    wifiConnectedSsid = WiFi.SSID();
    Serial.printf("[WIFI] connected to %s, RSSI %d dBm\n",
                  wifiConnectedSsid.c_str(), WiFi.RSSI());
  } else if (!wifiConnected && wifiWasConnected) {
    Serial.printf("[WIFI] disconnected from %s\n",
                  wifiConnectedSsid.c_str());
    wifiConnectedSsid = "";
    wifiWasConnected = false;
  }

  if (!wifiConnected) {
    if (wifiAttemptActive &&
        now - wifiAttemptStarted >= CONNECT_TIMEOUT_MS) {
      Serial.printf("[WIFI] %s unavailable\n",
                    WIFI_NETWORKS[wifiNetworkIndex].ssid);
      wifiAttemptActive = false;
      wifiNetworkIndex = (wifiNetworkIndex + 1) % WIFI_NETWORK_COUNT;
    }
    if (!wifiAttemptActive && now - lastWifiTry >= RETRY_GAP_MS) {
      startWifiAttempt();
    }
    return;
  }
  if (wifiAttemptActive) {
    wifiAttemptActive = false;
  }
  if (!mqtt.connected()) {
    if (now - lastMqttTry > 5000) {
      lastMqttTry = now;
      // Last Will: dashboard can show "gateway offline"
      if (mqtt.connect(MQTT_CLIENT_ID, MQTT_USER, MQTT_PASSWORD, TOPIC_STATUS, 1,
                       true, "{\"online\":false}")) {
        Serial.println("[MQTT] connected");
        mqtt.subscribe(TOPIC_CMD, 1);
      } else {
        Serial.printf("[MQTT] connect failed, state=%d\n", mqtt.state());
      }
    }
    return;
  }
  mqtt.loop();
}

// ── Publishing ───────────────────────────────────────────────────
bool takeHull(Peer &p, float q[8], uint8_t &acc, uint32_t &seq,
              uint32_t &uptimeMs) {
  uint32_t now = millis();
  if (now - p.hullLastPubMs < PUBLISH_MIN_MS) return false;
  portENTER_CRITICAL(&p.mux);
  if (!p.fresh) {
    portEXIT_CRITICAL(&p.mux);
    return false;
  }
  memcpy(q, p.q, 8 * sizeof(float));
  acc = p.acc;
  seq = p.orientationSeq;
  uptimeMs = p.orientationUptimeMs;
  p.fresh = false;
  portEXIT_CRITICAL(&p.mux);
  p.hullLastPubMs = now;
  return true;
}

bool takeBoom(Peer &p, float q[8], uint8_t &acc, uint32_t &seq,
              uint32_t &uptimeMs) {
  uint32_t now = millis();
  if (now - p.boomLastPubMs < PUBLISH_MIN_MS) return false;
  portENTER_CRITICAL(&p.mux);
  if (!p.fresh) {
    portEXIT_CRITICAL(&p.mux);
    return false;
  }
  memcpy(q, p.q, 8 * sizeof(float));
  acc = p.acc;
  seq = p.orientationSeq;
  uptimeMs = p.orientationUptimeMs;
  p.fresh = false;
  portEXIT_CRITICAL(&p.mux);
  p.boomLastPubMs = now;
  return true;
}

bool takeAcceleration(Peer &p, int16_t accel[3], uint32_t &seq,
                      uint32_t &uptimeMs) {
  uint32_t now = millis();
  if (now - p.accelLastPubMs < PUBLISH_MIN_MS) return false;
  portENTER_CRITICAL(&p.mux);
  if (!p.accelFresh) {
    portEXIT_CRITICAL(&p.mux);
    return false;
  }
  memcpy(accel, p.accel, sizeof(p.accel));
  seq = p.accelSeq;
  uptimeMs = p.accelUptimeMs;
  p.accelFresh = false;
  portEXIT_CRITICAL(&p.mux);
  p.accelLastPubMs = now;
  return true;
}

int writeRvQuats(char *dst, size_t size, const float q[8]) {
  return snprintf(dst, size,
                  "\"qw\":%.5f,\"qx\":%.5f,\"qy\":%.5f,\"qz\":%.5f",
                  q[0], q[1], q[2], q[3]);
}

void publishData() {
  if (!mqtt.connected()) return;
  char payload[384];
  float q[8];
  int16_t accel[3];
  uint8_t acc;
  uint32_t seq;
  uint32_t uptimeMs;

  if (takeAcceleration(hull, accel, seq, uptimeMs)) {
    float ax = accel[0] / 1000.0f;
    float ay = accel[1] / 1000.0f;
    float az = accel[2] / 1000.0f;
    snprintf(payload, sizeof(payload),
             "{\"ax_g\":%.5f,\"ay_g\":%.5f,\"az_g\":%.5f,"
             "\"seq\":%lu,\"uptime_ms\":%lu}",
             ax, ay, az, (unsigned long)seq, (unsigned long)uptimeMs);
    mqtt.publish(TOPIC_ACCEL, payload);
  }

  if (takeHull(hull, q, acc, seq, uptimeMs)) {
    float heading, roll, pitch;
    quatToEuler(q, heading, roll, pitch);
    int n = snprintf(payload, sizeof(payload),
                     "{\"heading_deg\":%.2f,\"heel_deg\":%.2f,\"pitch_deg\":%.2f,",
                     heading, roll, pitch);
    n += writeRvQuats(payload + n, sizeof(payload) - n, q);
    snprintf(payload + n, sizeof(payload) - n, ",\"cal_acc\":%u,\"seq\":%lu,\"uptime_ms\":%lu}",
             acc, (unsigned long)seq, (unsigned long)uptimeMs);
    mqtt.publish(TOPIC_HULL, payload);
  }

  if (takeBoom(boom, q, acc, seq, uptimeMs)) {
    int n = snprintf(payload, sizeof(payload), "{");
    n += writeRvQuats(payload + n, sizeof(payload) - n, q);
    snprintf(payload + n, sizeof(payload) - n, ",\"cal_acc\":%u,\"seq\":%lu,\"uptime_ms\":%lu}",
             acc, (unsigned long)seq, (unsigned long)uptimeMs);
    mqtt.publish(TOPIC_BOOM, payload);
  }
}

void publishStatus() {
  uint32_t now = millis();
  if (now - lastStatus < STATUS_MS) return;
  float secs = (now - lastStatus) / 1000.0f;
  lastStatus = now;

  char line[640];
  int n = snprintf(line, sizeof(line),
                   "{\"online\":true,\"fw\":\"%s\",\"mac\":\"%s\",\"uptime_ms\":%lu,"
                   "\"wifi_rssi_dbm\":%d",
                   FW_VERSION, ESP32_MAC, (unsigned long)now,
                   WiFi.RSSI());
  for (Peer *p : peers) {
    bool c = isConnected(*p);
    uint32_t rxCount, badCount, drops, disconnects, lastRxMs;
    int lastReason;
    uint16_t batteryMv;
    uint32_t batteryRxMs;
    portENTER_CRITICAL(&p->mux);
    batteryMv = p->batteryMv;
    batteryRxMs = p->batteryRxMs;
    rxCount = p->rxCount;
    badCount = p->badCount;
    drops = p->drops;
    disconnects = p->disconnects;
    lastRxMs = p->lastRxMs;
    lastReason = p->lastDisconnectReason;
    p->rxCount = 0;
    portEXIT_CRITICAL(&p->mux);

    n += snprintf(line + n, sizeof(line) - n,
                  ",\"%s\":{\"connected\":%s,\"rate_hz\":%.1f,\"age_ms\":%lu,"
                  "\"rssi_dbm\":%d,\"bad\":%lu,\"drops\":%lu,\"disconnects\":%lu,"
                  "\"last_reason\":%d",
                  p->name, c ? "true" : "false", rxCount / secs,
                  (unsigned long)(c ? now - lastRxMs : 0),
                  c ? p->client->getRssi() : 0,
                  (unsigned long)badCount, (unsigned long)drops,
                  (unsigned long)disconnects, lastReason);
    // Battery: only while connected and heard in the last 2 minutes
    if (c && batteryMv > 0 && now - batteryRxMs < 120000)
      n += snprintf(line + n, sizeof(line) - n, ",\"battery_v\":%.2f", batteryMv / 1000.0f);
    n += snprintf(line + n, sizeof(line) - n, "}");
    Serial.printf("[STATUS] %s conn=%d hz=%.1f bad=%lu drops=%lu disconnects=%lu\n",
                  p->name, c, rxCount / secs,
                  (unsigned long)badCount, (unsigned long)drops,
                  (unsigned long)disconnects);
  }
  snprintf(line + n, sizeof(line) - n, "}");
  if (mqtt.connected()) mqtt.publish(TOPIC_STATUS, line, true);
}

void publishVane() {
  static uint32_t lastVanePublish = 0;
  uint32_t now = millis();
  if (!mqtt.connected() || now - lastVanePublish < VANE_PUBLISH_MS) return;
  lastVanePublish = now;

  char payload[160];
  int n;
  if (!vaneValid) {
    n = snprintf(payload, sizeof(payload),
                 "{\"valid\":false,\"uptime_ms\":%lu}", (unsigned long)now);
  } else {
    n = snprintf(payload, sizeof(payload),
                 "{\"valid\":true,\"raw\":%u,\"sensor_deg\":%.2f,"
                 "\"north_raw\":%u,\"angle_deg\":%.2f,\"uptime_ms\":%lu}",
                 vaneRaw, vaneSensorDeg, vaneNorthRaw, vaneSmoothDeg,
                 (unsigned long)now);
  }
  if (n <= 0 || static_cast<size_t>(n) >= sizeof(payload)) return;

  mqtt.publish(TOPIC_VANE, payload);
}

void handleGps() {
  while (gpsSerial.available() > 0) {
    gps.encode(gpsSerial.read());
  }

  uint32_t now = millis();
  if (now - lastGpsSerial >= GPS_SERIAL_MS) {
    lastGpsSerial = now;
    if (gps.location.isValid()) {
      Serial.printf(
          "[GPS] lat=%.6f lon=%.6f alt=%.2fm sats=%lu hdop=%.2f "
          "date=%04u-%02u-%02u time=%02u:%02u:%02u.%02u\n",
          gps.location.lat(), gps.location.lng(),
          gps.altitude.isValid() ? gps.altitude.meters() : 0.0,
          gps.satellites.isValid() ? gps.satellites.value() : 0,
          gps.hdop.isValid() ? gps.hdop.hdop() : 0.0,
          gps.date.isValid() ? gps.date.year() : 0,
          gps.date.isValid() ? gps.date.month() : 0,
          gps.date.isValid() ? gps.date.day() : 0,
          gps.time.isValid() ? gps.time.hour() : 0,
          gps.time.isValid() ? gps.time.minute() : 0,
          gps.time.isValid() ? gps.time.second() : 0,
          gps.time.isValid() ? gps.time.centisecond() : 0);
    } else {
      Serial.printf("[GPS] waiting for location fix (chars=%lu)\n",
                    (unsigned long)gps.charsProcessed());
    }
  }

  if (!mqtt.connected() || now - lastGpsPublish < GPS_PUBLISH_MS) {
    return;
  }

  bool locationValid = gps.location.isValid();
  char payload[512];
  int n = snprintf(payload, sizeof(payload), "{\"fix\":%s",
                   locationValid ? "true" : "false");

  if (locationValid) {
    n += snprintf(payload + n, sizeof(payload) - n,
                  ",\"lat\":%.6f,\"lon\":%.6f",
                  gps.location.lat(), gps.location.lng());
  }
  if (gps.speed.isValid()) {
    n += snprintf(payload + n, sizeof(payload) - n,
                  ",\"sog_kn\":%.2f", gps.speed.knots());
  }
  if (gps.course.isValid()) {
    n += snprintf(payload + n, sizeof(payload) - n,
                  ",\"cog_deg\":%.2f", gps.course.deg());
  }
  if (gps.satellites.isValid()) {
    n += snprintf(payload + n, sizeof(payload) - n,
                  ",\"sats\":%lu",
                  (unsigned long)gps.satellites.value());
  }
  if (gps.hdop.isValid()) {
    n += snprintf(payload + n, sizeof(payload) - n,
                  ",\"hdop\":%.2f", gps.hdop.hdop());
  }
  if (gps.date.isValid() && gps.time.isValid()) {
    n += snprintf(payload + n, sizeof(payload) - n,
                  ",\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02uZ\"",
                  gps.date.year(), gps.date.month(), gps.date.day(),
                  gps.time.hour(), gps.time.minute(), gps.time.second());
  }
  n += snprintf(payload + n, sizeof(payload) - n,
                ",\"uptime_ms\":%lu}", (unsigned long)now);

  if (n <= 0 || static_cast<size_t>(n) >= sizeof(payload)) {
    return;
  }

  lastGpsPublish = now;
  if (!mqtt.publish(TOPIC_GPS, payload)) {
    Serial.println("[MQTT] GPS publish failed");
  }
}



// ── Commands from Node-RED (gw/cmd) ──────────────────────────────
// Runs inside mqtt.loop(), so it is on the main loop task like readVane().
void onMqttMessage(char *topic, byte *payload, unsigned int len) {
  if (strcmp(topic, TOPIC_CMD) != 0) return;
  char body[128];
  size_t n = len < sizeof(body) - 1 ? len : sizeof(body) - 1;
  memcpy(body, payload, n);
  body[n] = '\0';

  // Accepts {"cmd":"vane_set_north",...} or the bare word vane_set_north
  if (!strstr(body, "vane_set_north")) {
    Serial.printf("[CMD] ignored: %s\n", body);
    return;
  }

  char reply[160];
  if (!vaneValid) {
    snprintf(reply, sizeof(reply),
             "{\"cmd\":\"vane_set_north\",\"ok\":false,\"reason\":\"vane not reading\","
             "\"north_raw\":%u}", vaneNorthRaw);
    Serial.println("[VANE] set north refused: no valid reading");
  } else if (!saveVaneNorth(vaneRaw)) {
    snprintf(reply, sizeof(reply),
             "{\"cmd\":\"vane_set_north\",\"ok\":false,\"reason\":\"flash write failed\","
             "\"north_raw\":%u}", vaneNorthRaw);
    Serial.println("[VANE] set north failed: flash write");
  } else {
    snprintf(reply, sizeof(reply),
             "{\"cmd\":\"vane_set_north\",\"ok\":true,\"north_raw\":%u,"
             "\"north_deg\":%.2f}", vaneNorthRaw, vaneNorthRaw * (360.0f / 4096.0f));
    Serial.printf("[VANE] north set to raw %u and saved\n", vaneNorthRaw);
  }
  mqtt.publish(TOPIC_ACK, reply);
}

// ── Arduino entry points ─────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  Wire.begin(VANE_SDA_PIN, VANE_SCL_PIN, 100000);
  loadVaneNorth();
  if (!configureVaneChip()) Serial.println("[VANE] AS5600 config write failed");
  WiFi.mode(WIFI_STA);
  String mac = WiFi.macAddress();
  mac.toLowerCase();
  mac.replace(":", "");
  snprintf(ESP32_MAC, sizeof(ESP32_MAC), "%s", mac.c_str());
  snprintf(MQTT_CLIENT_ID, sizeof(MQTT_CLIENT_ID), "esp32-gw-%s", ESP32_MAC);
  // NOTE: do NOT call WiFi.setSleep(false) – Wi-Fi modem sleep is required
  // when Wi-Fi and BLE share the ESP32 radio.
  lastWifiTry = millis() - RETRY_GAP_MS;
  startWifiAttempt();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(768);
  mqtt.setSocketTimeout(3);     // don't block BLE handling for 15 s
  mqtt.setCallback(onMqttMessage);

  NimBLEDevice::init("ESP32-Dual-Nicla-GW");
  NimBLEDevice::setPower(9);    // max TX power (dBm) – helps on the water
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&scanCB, false);
  scan->setActiveScan(true);    // ArduinoBLE puts the name in the scan response
  scan->setInterval(100);
  scan->setWindow(60);

  // Start the GPS serial port
  gpsSerial.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);

}

void loop() {
  manageNetwork();
  manageBle();
  readVane();
  handleGps();
  publishData();
  publishVane();
  publishStatus();
  delay(5);
}
