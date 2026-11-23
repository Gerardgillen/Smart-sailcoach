// ─────────────────────────────────────────────────────────────────
//  ESP32 dual-Nicla BLE → MQTT gateway
//
//  NiclaMain (hull) ─┐
//                    ├─ BLE ─► ESP32 ─ Wi-Fi/MQTT ─► Raspberry Pi (Node-RED)
//  NiclaBoom (boom) ─┘
//
//  Both Niclas send 20-byte packets:
//    ver | acc | RV quat (4×int16) | GRV quat (4×int16) | seq(uint16)
//    RV  = with compass (heading)   GRV = gyro only (boom angle)
//  NiclaMain also alternates packet v3:
//    ver | reserved | accel x,y,z (3×int16) | reserved | seq(uint16)
//  The Nicla disconnect test sends packet v4 immediately before disconnecting.
//
//  MQTT topics published:
//    nicla/01/orientation  {"heading","roll","pitch","qw".."qz","gw".."gz","acc","seq","ms"}
//                          (heading/roll/pitch keep your existing UI working)
//    nicla/01/boom         {"qw".."qz","gw".."gz","acc","seq","ms"}
//    nicla/01/acceleration {"ax","ay","az","ax_g","ay_g","az_g","seq","ms"}
//    q* = RV (compass) quaternion, g* = GRV (gyro-only) quaternion
//    nicla/01/status       link health, every 2 s (retained, with Last Will)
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

// ── Wi-Fi credentials ────────────────────────────────────────────
// Tip: move these into a git-ignored "secrets.h" before pushing to GitHub.
#define PROD_WIFI_SSID     "SMART-PRD-ENG"
#define PROD_WIFI_PASSWORD "REDACTED_WIFI_PASSWORD"
#define TEST_WIFI_SSID     "Gillan"
#define TEST_WIFI_PASSWORD "REDACTED_WIFI_PASSWORD"
#define HOTSPOT_SSID "Galaxy S22 DDDD"
#define HOTSPOT_PASSWORD "REDACTED_WIFI_PASSWORD"

struct WifiCredential {
  const char *ssid;
  const char *password;
};

const WifiCredential WIFI_NETWORKS[] = {
  {PROD_WIFI_SSID, PROD_WIFI_PASSWORD},
  {TEST_WIFI_SSID, TEST_WIFI_PASSWORD},
  {HOTSPOT_SSID, HOTSPOT_PASSWORD},
};
const size_t WIFI_NETWORK_COUNT =
    sizeof(WIFI_NETWORKS) / sizeof(WIFI_NETWORKS[0]);

// ── WindVane Encoder ──────────────────────────────────────────────
constexpr int SDA_PIN = 21;
constexpr int SCL_PIN = 22;

constexpr uint8_t AS5600_ADDR = 0x36;
constexpr uint8_t STATUS_REG = 0x0B;
constexpr uint8_t RAW_ANGLE_REG = 0x0C;

float bowOffsetDeg = 0.0f;
float windAngle = 0.0f;
float windSensorAngle = 0.0f;
uint16_t windRawAngle = 0;
bool windAngleValid = false;
uint32_t lastEncoderRead = 0;

// ── GPS ───────────────────────────────────────────────────────────
const int RX_Pin = 16;
const int TX_Pin = 17;
TinyGPSPlus gpsModule;
const int GPS_Baud_Rate = 9600;

HardwareSerial gpsSerialPort(2);

// ── MQTT ─────────────────────────────────────────────────────────
const char *MQTT_HOST = "172.31.26.40 ";  // Raspberry Pi
const int   MQTT_PORT = 1883;
const char *MQTT_USER = "";
const char *MQTT_PASSWORD = "";
const char *MQTT_CLIENT_ID    = "esp32-dual-nicla-gw";
const char *TOPIC_ORIENT      = "nicla/01/orientation";
const char *TOPIC_BOOM        = "nicla/01/boom";       // was "Boom Angle"
const char *TOPIC_ACCEL       = "nicla/01/acceleration";
const char *TOPIC_STATUS      = "nicla/01/status";
const char *TOPIC_GPS         = "GPS/01/loc";
const char *TOPIC_ENCODER     = "Encoder/01/data";

// ── Timing ───────────────────────────────────────────────────────
const uint32_t SCAN_TIME_MS       = 5000;  // one discovery scan
const uint32_t CONNECT_TIMEOUT_MS = 5000;  // default is 30 s and blocks loop()
const uint32_t RETRY_GAP_MS       = 2000;  // wait between connect attempts
const uint32_t DATA_TIMEOUT_MS    = 3000;  // no notifications → force reconnect
const uint32_t STATUS_MS          = 2000;
const uint32_t PUBLISH_MIN_MS     = 50;   // max 20 Hz per topic to MQTT
const uint32_t GPS_PUBLISH_MS     = 1000;
const uint32_t GPS_SERIAL_MS      = 1000;
const uint32_t ENCODER_READ_MS    = 100;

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
  uint32_t lastRxMs = 0;
  uint32_t rxCount = 0;      // packets received since last status
  uint32_t badCount = 0;     // wrong-length / invalid packets
  uint32_t disconnectTestCount = 0;
  bool fresh = false;
  bool accelFresh = false;
  uint32_t lastPubMs = 0;
  int lastDisconnectReason = 0;
  uint32_t disconnects = 0;

  Peer(const char *n, const char *s, const char *c)
      : name(n), svcUuid(s), chrUuid(c) {}
};

Peer orient("NiclaMain", "e905de3e-0000-44de-92c4-bb6e0bbb0212",
            "917649a1-d98e-11e5-9eec-0222a5d5c51b");
Peer boom("NiclaBoom", "a7c1b3f0-1234-4abc-9def-1a2b3c4d5e6f",
          "b8d2c4e1-5678-4bcd-aefc-6f7e8d9c0a1b");
Peer *peers[] = {&orient, &boom};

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

void readWindAngle() {
  uint32_t now = millis();
  if (now - lastEncoderRead < ENCODER_READ_MS) return;
  lastEncoderRead = now;

  uint8_t status;
  if (!as5600Read(STATUS_REG, &status, 1)) {
    windAngleValid = false;
    return;
  }

  if (!(status & 0x20)) {
    windAngleValid = false;
    return;
  }

  uint8_t bytes[2];
  if (!as5600Read(RAW_ANGLE_REG, bytes, 2)) {
    windAngleValid = false;
    return;
  }

  windRawAngle = ((uint16_t(bytes[0]) << 8) | bytes[1]) & 0x0FFF;
  windSensorAngle = windRawAngle * (360.0f / 4096.0f);
  windAngle = fmodf(windSensorAngle - bowOffsetDeg + 540.0f, 360.0f) - 180.0f;
  windAngleValid = true;
}

// ── Notification handling (runs in the NimBLE task) ─────────────
void handlePacket(Peer &p, const uint8_t *data, size_t len) {
  if (len != 20) { p.badCount++; return; }

  uint16_t seq;
  memcpy(&seq, data + 18, 2);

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
      if (n < 0.8f || n > 1.2f) { p.badCount++; return; }
    }

    portENTER_CRITICAL(&p.mux);
    memcpy(p.q, q, sizeof(q));
    p.acc = data[1];
    p.orientationSeq = seq;
    p.seq = seq;
    p.lastRxMs = millis();
    p.rxCount++;
    p.fresh = true;
    portEXIT_CRITICAL(&p.mux);
  } else if (data[0] == 3) {
    int16_t accel[3];
    memcpy(accel, data + 2, sizeof(accel));

    portENTER_CRITICAL(&p.mux);
    memcpy(p.accel, accel, sizeof(accel));
    p.accelSeq = seq;
    p.seq = seq;
    p.lastRxMs = millis();
    p.rxCount++;
    p.accelFresh = true;
    portEXIT_CRITICAL(&p.mux);
  } else if (data[0] == 4) {
    uint32_t connectedFor;
    memcpy(&connectedFor, data + 2, sizeof(connectedFor));
    p.disconnectTestCount++;
    Serial.printf("[%s] disconnect test packet, connected_ms=%lu\n",
                  p.name, (unsigned long)connectedFor);
  } else {
    p.badCount++;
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
    peer.lastDisconnectReason = reason;
    peer.disconnects++;
    Serial.printf("[%s] DISCONNECTED, reason=%d (%s)\n", peer.name, reason,
                  NimBLEUtils::returnCodeToString(reason));
  }
 private:
  Peer &peer;
};
ClientCB orientCB(orient), boomCB(boom);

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
                                             : (NimBLEClientCallbacks *)&orientCB,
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
      } else {
        Serial.printf("[MQTT] connect failed, state=%d\n", mqtt.state());
      }
    }
    return;
  }
  mqtt.loop();
}

// ── Publishing ───────────────────────────────────────────────────
bool takeSample(Peer &p, float q[8], uint8_t &acc, uint32_t &seq) {
  if (!p.fresh || millis() - p.lastPubMs < PUBLISH_MIN_MS) return false;
  portENTER_CRITICAL(&p.mux);
  memcpy(q, p.q, 8 * sizeof(float));
  acc = p.acc;
  seq = p.orientationSeq;
  p.fresh = false;
  portEXIT_CRITICAL(&p.mux);
  p.lastPubMs = millis();
  return true;
}

bool takeAcceleration(Peer &p, int16_t accel[3], uint32_t &seq) {
  if (!p.accelFresh || millis() - p.lastPubMs < PUBLISH_MIN_MS) return false;
  portENTER_CRITICAL(&p.mux);
  memcpy(accel, p.accel, sizeof(p.accel));
  seq = p.accelSeq;
  p.accelFresh = false;
  portEXIT_CRITICAL(&p.mux);
  p.lastPubMs = millis();
  return true;
}

// writes ,"qw":..,"qx":..,"qy":..,"qz":..,"gw":..,"gx":..,"gy":..,"gz":..
int writeQuats(char *dst, size_t size, const float q[8]) {
  return snprintf(dst, size,
                  "\"qw\":%.5f,\"qx\":%.5f,\"qy\":%.5f,\"qz\":%.5f,"
                  "\"gw\":%.5f,\"gx\":%.5f,\"gy\":%.5f,\"gz\":%.5f",
                  q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7]);
}

void publishData() {
  if (!mqtt.connected()) return;
  char payload[384];
  float q[8];
  int16_t accel[3];
  uint8_t acc;
  uint32_t seq;

  if (takeAcceleration(orient, accel, seq)) {
    float ax = accel[0] / 1000.0f;
    float ay = accel[1] / 1000.0f;
    float az = accel[2] / 1000.0f;
    snprintf(payload, sizeof(payload),
             "{\"ax\":%d,\"ay\":%d,\"az\":%d,"
             "\"ax_g\":%.5f,\"ay_g\":%.5f,\"az_g\":%.5f,"
             "\"seq\":%lu,\"ms\":%lu}",
             accel[0], accel[1], accel[2], ax, ay, az,
             (unsigned long)seq, (unsigned long)millis());
    mqtt.publish(TOPIC_ACCEL, payload);
  }

  if (takeSample(orient, q, acc, seq)) {
    float heading, roll, pitch;
    quatToEuler(q, heading, roll, pitch);    // RV part, for your old UI
    int n = snprintf(payload, sizeof(payload),
                     "{\"heading\":%.2f,\"roll\":%.2f,\"pitch\":%.2f,",
                     heading, roll, pitch);
    n += writeQuats(payload + n, sizeof(payload) - n, q);
    snprintf(payload + n, sizeof(payload) - n, ",\"acc\":%u,\"seq\":%lu,\"ms\":%lu}",
             acc, (unsigned long)seq, (unsigned long)millis());
    mqtt.publish(TOPIC_ORIENT, payload);
  }

  if (takeSample(boom, q, acc, seq)) {
    int n = snprintf(payload, sizeof(payload), "{");
    n += writeQuats(payload + n, sizeof(payload) - n, q);
    snprintf(payload + n, sizeof(payload) - n, ",\"acc\":%u,\"seq\":%lu,\"ms\":%lu}",
             acc, (unsigned long)seq, (unsigned long)millis());
    mqtt.publish(TOPIC_BOOM, payload);
  }
}

void publishStatus() {
  uint32_t now = millis();
  if (now - lastStatus < STATUS_MS) return;
  float secs = (now - lastStatus) / 1000.0f;
  lastStatus = now;

  char line[384];
  int n = snprintf(line, sizeof(line), "{\"online\":true,\"wifi_rssi\":%d", WiFi.RSSI());
  for (Peer *p : peers) {
    bool c = isConnected(*p);
    n += snprintf(line + n, sizeof(line) - n,
                  ",\"%s\":{\"connected\":%s,\"hz\":%.1f,\"age_ms\":%lu,"
                  "\"rssi\":%d,\"bad\":%lu,\"drops\":%lu,\"last_reason\":%d}",
                  p->name, c ? "true" : "false", p->rxCount / secs,
                  (unsigned long)(now - p->lastRxMs), c ? p->client->getRssi() : 0,
                  (unsigned long)p->badCount, (unsigned long)p->disconnects,
                  p->lastDisconnectReason);
    Serial.printf("[STATUS] %s conn=%d hz=%.1f seq=%lu bad=%lu drops=%lu\n",
                  p->name, c, p->rxCount / secs, (unsigned long)p->seq,
                  (unsigned long)p->badCount, (unsigned long)p->disconnects);
    p->rxCount = 0;
  }
  snprintf(line + n, sizeof(line) - n, "}");
  if (mqtt.connected()) mqtt.publish(TOPIC_STATUS, line, true);
}

void publishEncoderData() {
  static uint32_t lastEncoderPublish = 0;
  uint32_t now = millis();
  if (!mqtt.connected() || now - lastEncoderPublish < ENCODER_READ_MS) return;
  lastEncoderPublish = now;

  char payload[160];
  int n = snprintf(payload, sizeof(payload),
                   "{\"angle_deg\":%.2f,\"valid\":%s,"
                   "\"raw\":%u,\"sensor_deg\":%.2f,\"ms\":%lu}",
                   windAngle, windAngleValid ? "true" : "false",
                   windRawAngle, windSensorAngle, (unsigned long)now);
  if (n <= 0 || static_cast<size_t>(n) >= sizeof(payload)) return;

  mqtt.publish(TOPIC_ENCODER, payload);
}

void displayGPSData() {
  while (gpsSerialPort.available() > 0) {
    gpsModule.encode(gpsSerialPort.read());
  }

  uint32_t now = millis();
  if (now - lastGpsSerial >= GPS_SERIAL_MS) {
    lastGpsSerial = now;
    if (gpsModule.location.isValid()) {
      Serial.printf(
          "[GPS] lat=%.6f lon=%.6f alt=%.2fm sats=%lu hdop=%.2f "
          "date=%04u-%02u-%02u time=%02u:%02u:%02u.%02u\n",
          gpsModule.location.lat(), gpsModule.location.lng(),
          gpsModule.altitude.isValid() ? gpsModule.altitude.meters() : 0.0,
          gpsModule.satellites.isValid() ? gpsModule.satellites.value() : 0,
          gpsModule.hdop.isValid() ? gpsModule.hdop.hdop() : 0.0,
          gpsModule.date.isValid() ? gpsModule.date.year() : 0,
          gpsModule.date.isValid() ? gpsModule.date.month() : 0,
          gpsModule.date.isValid() ? gpsModule.date.day() : 0,
          gpsModule.time.isValid() ? gpsModule.time.hour() : 0,
          gpsModule.time.isValid() ? gpsModule.time.minute() : 0,
          gpsModule.time.isValid() ? gpsModule.time.second() : 0,
          gpsModule.time.isValid() ? gpsModule.time.centisecond() : 0);
    } else {
      Serial.printf("[GPS] waiting for location fix (chars=%lu)\n",
                    (unsigned long)gpsModule.charsProcessed());
    }
  }

  if (!mqtt.connected() || now - lastGpsPublish < GPS_PUBLISH_MS) {
    return;
  }

  bool locationValid = gpsModule.location.isValid();
  bool altitudeValid = gpsModule.altitude.isValid();
  bool dateValid = gpsModule.date.isValid();
  bool timeValid = gpsModule.time.isValid();
  bool satellitesValid = gpsModule.satellites.isValid();
  bool hdopValid = gpsModule.hdop.isValid();

  char payload[256];
  int n = snprintf(
      payload, sizeof(payload),
      "{\"location_valid\":%s,\"latitude\":%.6f,\"longitude\":%.6f,"
      "\"altitude_valid\":%s,\"altitude_m\":%.2f,"
      "\"date_valid\":%s,\"date\":\"%04u-%02u-%02u\","
      "\"time_valid\":%s,\"time\":\"%02u:%02u:%02u.%02u\","
      "\"satellites_valid\":%s,\"satellites\":%lu,"
      "\"hdop_valid\":%s,\"hdop\":%.2f}",
      locationValid ? "true" : "false",
      locationValid ? gpsModule.location.lat() : 0.0,
      locationValid ? gpsModule.location.lng() : 0.0,
      altitudeValid ? "true" : "false",
      altitudeValid ? gpsModule.altitude.meters() : 0.0,
      dateValid ? "true" : "false",
      dateValid ? gpsModule.date.year() : 0,
      dateValid ? gpsModule.date.month() : 0,
      dateValid ? gpsModule.date.day() : 0,
      timeValid ? "true" : "false",
      timeValid ? gpsModule.time.hour() : 0,
      timeValid ? gpsModule.time.minute() : 0,
      timeValid ? gpsModule.time.second() : 0,
      timeValid ? gpsModule.time.centisecond() : 0,
      satellitesValid ? "true" : "false",
      satellitesValid ? gpsModule.satellites.value() : 0,
      hdopValid ? "true" : "false",
      hdopValid ? gpsModule.hdop.hdop() : 0.0);

  if (n <= 0 || static_cast<size_t>(n) >= sizeof(payload)) {
    return;
  }

  lastGpsPublish = now;
  if (!mqtt.publish(TOPIC_GPS, payload)) {
    Serial.println("[MQTT] GPS publish failed");
  }
}



// ── Arduino entry points ─────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  Wire.begin(SDA_PIN, SCL_PIN, 100000);
  WiFi.mode(WIFI_STA);
  // NOTE: do NOT call WiFi.setSleep(false) – Wi-Fi modem sleep is required
  // when Wi-Fi and BLE share the ESP32 radio.
  lastWifiTry = millis() - RETRY_GAP_MS;
  startWifiAttempt();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(512);
  mqtt.setSocketTimeout(3);     // don't block BLE handling for 15 s

  NimBLEDevice::init("ESP32-Dual-Nicla-GW");
  NimBLEDevice::setPower(9);    // max TX power (dBm) – helps on the water
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&scanCB, false);
  scan->setActiveScan(true);    // ArduinoBLE puts the name in the scan response
  scan->setInterval(100);
  scan->setWindow(60);

  // Start the GPS serial port
  gpsSerialPort.begin(GPS_Baud_Rate, SERIAL_8N1, RX_Pin, TX_Pin);

}

void loop() {
  manageNetwork();
  manageBle();
  readWindAngle();
  displayGPSData();
  publishData();
  publishEncoderData();
  publishStatus();
  delay(5);
}
