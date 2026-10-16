#include <NimBLEDevice.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <cmath>
#include <cstring>

// ── WiFi Credentials ─────────────────────────────────────────────
// Production network (default)
#define PROD_WIFI_SSID "SMART-PRD-ENG"
#define PROD_WIFI_PASSWORD "REDACTED_WIFI_PASSWORD"

// Test / home network – used when built with -DUSE_TEST_WIFI
#define TEST_WIFI_SSID "Gillan"
#define TEST_WIFI_PASSWORD "REDACTED_WIFI_PASSWORD"

#ifdef USE_TEST_WIFI
const char *WIFI_SSID = TEST_WIFI_SSID;
const char *WIFI_PASSWORD = TEST_WIFI_PASSWORD;
#else
const char *WIFI_SSID = PROD_WIFI_SSID;
const char *WIFI_PASSWORD = PROD_WIFI_PASSWORD;
#endif

// ── MQTT Configuration ──────────────────────────────────────────
const char *MQTT_HOST = "r00270461pi.local";
const int MQTT_PORT = 1883;
const char *MQTT_USER = "";
const char *MQTT_PASSWORD = "";
const char *MQTT_TOPIC = "nicla/01/orientation";

// ── BLE UUIDs ───────────────────────────────────────────────────
const char *SERVICE_UUID = "e905de3e-0000-44de-92c4-bb6e0bbb0212"; // Nicla Sense ME IMU Service
const char *QUAT_UUID =
    "917649a1-d98e-11e5-9eec-0222a5d5c51b"; // Nicla Sense ME Quat Service

// ── Global Objects ──────────────────────────────────────────────
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
NimBLEClient *bleClient = nullptr;
NimBLERemoteCharacteristic *quatChar = nullptr;
NimBLEAddress targetAddress("00:00:00:00:00:00", BLE_ADDR_PUBLIC);
bool targetFound = false;
bool scanning = false;
float latest[4] = {0, 0, 0, 1};
volatile bool fresh = false;
unsigned long lastWifiTry = 0, lastMqttTry = 0, lastBleTry = 0;

// ── BLE Notification Callback ───────────────────────────────────
void onQuaternion(NimBLERemoteCharacteristic *, uint8_t *data, size_t len,
                  bool) {
  if (len != 16)
    return;
  float q[4];
  memcpy(q, data, 16);
  for (int i = 0; i < 4; i++)
    if (!isfinite(q[i]))
      return;
  memcpy(latest, q, 16);
  fresh = true;
}

// ── BLE Scan Callbacks ─────────────────────────────────────────
class ScanCallbacks : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *device) override {
    if (device->isAdvertisingService(NimBLEUUID(SERVICE_UUID))) {
      targetAddress = device->getAddress();
      targetFound = true;
      NimBLEDevice::getScan()->stop();
    }
  }
};
ScanCallbacks scanCallbacks;

void startScan() {
  if (scanning || targetFound)
    return;
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);
  scan->start(3000, false); // 3-second discovery scan
  scanning = true;
}

void connectBLE() {
  if (!targetFound || millis() - lastBleTry < 2000)
    return;
  lastBleTry = millis();
  if (!bleClient)
    bleClient = NimBLEDevice::createClient();
  if (!bleClient->connect(targetAddress)) {
    targetFound = false;
    return;
  }
  NimBLERemoteService *service = bleClient->getService(SERVICE_UUID);
  if (!service) {
    bleClient->disconnect();
    targetFound = false;
    return;
  }
  quatChar = service->getCharacteristic(QUAT_UUID);
  if (!quatChar || !quatChar->canNotify() ||
      !quatChar->subscribe(true, onQuaternion)) {
    bleClient->disconnect();
    targetFound = false;
    return;
  }
  Serial.println("Nicla connected and subscribed");
}

// ── Arduino Entry Points ────────────────────────────────────────
void setup() {
  Serial.begin(115200);

  Serial.print("Connecting to WiFi: ");
  Serial.println(WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(256);
  NimBLEDevice::init("ESP32-Nicla-Gateway");
  NimBLEDevice::getScan()->setScanCallbacks(&scanCallbacks, false);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED && millis() - lastWifiTry > 5000) {
    lastWifiTry = millis();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
  if (WiFi.status() == WL_CONNECTED) {
    if (!mqtt.connected() && millis() - lastMqttTry > 5000) {
      lastMqttTry = millis();
      if (mqtt.connect("esp32-nicla-gateway-01", MQTT_USER, MQTT_PASSWORD))
        Serial.println("MQTT connected");
      else
        Serial.println("MQTT connection failed");
    }
    if (mqtt.connected())
      mqtt.loop();
  }
  if (bleClient && bleClient->isConnected()) {
    scanning = false;
  } else if (targetFound) {
    scanning = false;
    connectBLE();
  } else if (millis() - lastBleTry > 4000) {
    lastBleTry = millis();
    scanning = false;
    startScan();
  }
  if (fresh) {
    float q[4];
    noInterrupts();
    memcpy(q, latest, 16);
    fresh = false;
    interrupts();
    char payload[160];
    snprintf(payload, sizeof(payload),
             "{\"x\":%.6f,\"y\":%.6f,\"z\":%.6f,\"w\":%.6f,\"ms\":%lu}", q[0],
             q[1], q[2], q[3], millis());
    if (mqtt.connected())
      mqtt.publish(MQTT_TOPIC, payload);
  }
  delay(5);
}
