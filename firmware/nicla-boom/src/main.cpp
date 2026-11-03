// ─────────────────────────────────────────────────────────────────
//  NiclaBoom – boom orientation (boom-mounted Nicla Sense ME)
//  Sends the full orientation QUATERNION over BLE so the ESP32/Node-RED
//  can work out the TRUE boom angle (boom relative to the boat).
//
//  BLE packet (20 bytes, fits the default BLE MTU of 23):
//    qw(float) | qx(float) | qy(float) | qz(float) | seq(uint32)
//
//  Board: Arduino Nicla Sense ME   Libraries: Arduino_BHY2, ArduinoBLE
// ─────────────────────────────────────────────────────────────────
#include <Arduino.h>
#include <ArduinoBLE.h>
#include <Arduino_BHY2.h>
#include "Nicla_System.h"

// ── Identity (must match the ESP32 gateway) ──────────────────────
const char *DEVICE_NAME  = "NiclaBoom";
const char *SERVICE_UUID = "a7c1b3f0-1234-4abc-9def-1a2b3c4d5e6f";
const char *CHAR_UUID    = "b8d2c4e1-5678-4bcd-aefc-6f7e8d9c0a1b";

const uint32_t SEND_INTERVAL_MS = 100;   // 10 Hz to the ESP32
const uint32_t STATUS_PRINT_MS  = 1000;  // one serial status line per second

BLEService service(SERVICE_UUID);
// fixed-length 20-byte characteristic
BLECharacteristic quatChar(CHAR_UUID, BLERead | BLENotify, 20, true);

// Rotation vector = accel + gyro + magnetometer fusion (absolute heading)
SensorQuaternion rotation(SENSOR_ID_RV);

uint32_t seq = 0;
uint32_t lastSent = 0, lastStatus = 0;
uint32_t sentSinceStatus = 0;

// ── LED helpers: blue = advertising, green = connected, red = error ──
void ledAdvertising() { nicla::leds.setColor(blue); }
void ledConnected()   { nicla::leds.setColor(green); }
void ledError()       { nicla::leds.setColor(red); }

void onConnected(BLEDevice central) {
  Serial.print("[BLE] connected to ");
  Serial.println(central.address());
  ledConnected();
}

void onDisconnected(BLEDevice central) {
  Serial.print("[BLE] disconnected from ");
  Serial.print(central.address());
  Serial.println(" -> advertising again");
  BLE.advertise();               // make sure we are discoverable again
  ledAdvertising();
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 1500) {}   // don't hang on battery

  // IMPORTANT: NICLA_STANDALONE stops the BHY2 library from starting its
  // own BLE service ("NICLA" + DFU + sensor service). The default
  // BHY2.begin() calls BLE.begin()/BLE.advertise() itself, which clashes
  // with the custom service below.
  bool sensorsOk = BHY2.begin(NICLA_STANDALONE);
  nicla::leds.begin();
  if (!sensorsOk) Serial.println("[BHY2] begin() reported a problem");

  rotation.begin(50);            // ask the BHI260 for 50 Hz fusion output

  if (!BLE.begin()) {
    Serial.println("[BLE] BLE.begin() failed");
    ledError();
    while (true) delay(1000);
  }

  BLE.setLocalName(DEVICE_NAME);
  BLE.setDeviceName(DEVICE_NAME);
  BLE.setAdvertisedService(service);
  service.addCharacteristic(quatChar);
  BLE.addService(service);
  BLE.setEventHandler(BLEConnected, onConnected);
  BLE.setEventHandler(BLEDisconnected, onDisconnected);

  uint8_t zero[20] = {0};
  quatChar.writeValue(zero, sizeof(zero));
  BLE.advertise();
  ledAdvertising();

  Serial.print(DEVICE_NAME);
  Serial.println(" ready, advertising");
}

void loop() {
  BLE.poll();
  BHY2.update();

  uint32_t now = millis();

  // ── Send quaternion at a fixed rate (only while someone is connected) ──
  if (now - lastSent >= SEND_INTERVAL_MS) {
    lastSent = now;
    float q[4] = { rotation.w(), rotation.x(), rotation.y(), rotation.z() };
    float n = sqrtf(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);

    if (n > 0.5f && BLE.connected()) {     // n≈1 once fusion is running
      for (int i = 0; i < 4; i++) q[i] /= n;
      uint8_t buf[20];
      memcpy(buf,      q,    16);
      memcpy(buf + 16, &seq, 4);
      quatChar.writeValue(buf, sizeof(buf));
      seq++;
      sentSinceStatus++;
    }
  }

  // ── One status line per second (NOT every loop – that floods serial
  //    and slows BLE.poll()) ──
  if (now - lastStatus >= STATUS_PRINT_MS) {
    lastStatus = now;
    Serial.print("[STATUS] connected=");   Serial.print(BLE.connected());
    Serial.print(" subscribed=");          Serial.print(quatChar.subscribed());
    Serial.print(" sent/s=");              Serial.print(sentSinceStatus);
    Serial.print(" seq=");                 Serial.print(seq);
    Serial.print(" q=");                   Serial.print(rotation.w(), 3);
    Serial.print(",");                     Serial.print(rotation.x(), 3);
    Serial.print(",");                     Serial.print(rotation.y(), 3);
    Serial.print(",");                     Serial.print(rotation.z(), 3);
    Serial.print(" acc=");                 Serial.println(rotation.accuracy());
    sentSinceStatus = 0;
  }
}
