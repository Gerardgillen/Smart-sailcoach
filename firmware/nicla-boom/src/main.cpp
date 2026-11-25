// ─────────────────────────────────────────────────────────────────
//  NiclaBoom – boom orientation (boom-mounted Nicla Sense ME)   (firmware v2)
//
//  Sends TWO orientations over BLE in one 20-byte packet:
//    RV  = rotation vector      (gyro + accel + MAGNETOMETER) → compass heading
//    GRV = game rotation vector (gyro + accel only, NO compass) → boom angle
//  The boom angle uses GRV so compass errors can't leak into it.
//
//  Packet v2 (20 bytes, fits the default BLE MTU of 23):
//    [0]     version = 2
//    [1]     RV accuracy (0-3, 3 = compass well calibrated)
//    [2..9]  RV  quaternion  w,x,y,z  as int16, value × 16384
//    [10..17]GRV quaternion  w,x,y,z  as int16, value × 16384
//    [18..19]seq (uint16)
//
//  Battery (second characteristic, BATT_UUID, read + notify):
//    2 bytes, uint16 little-endian, battery voltage in millivolts.
//    Updated every 30 s. The packet above is full, so it lives here.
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
const char *BATT_UUID    = "c9e3d5f2-9abc-4cde-8f01-2b3c4d5e6f70";

const uint8_t  PACKET_VERSION   = 2;
const uint32_t SEND_INTERVAL_MS = 50;    // 20 Hz → less lag between the two boards
const uint32_t STATUS_PRINT_MS  = 1000;
const uint32_t BATTERY_MS       = 30000; // battery voltage every 30 s

BLEService service(SERVICE_UUID);
BLECharacteristic quatChar(CHAR_UUID, BLERead | BLENotify, 20, true);
BLECharacteristic battChar(BATT_UUID, BLERead | BLENotify, 2, true);

SensorQuaternion rotation(SENSOR_ID_RV);       // with compass
SensorQuaternion gameRotation(SENSOR_ID_GAMERV); // gyro + accel only

uint16_t seq = 0;
uint32_t lastSent = 0, lastStatus = 0, sentSinceStatus = 0, lastBattery = 0;
uint16_t batteryMv = 0;
bool rvStarted = false, grvStarted = false;
bool rvAvailable = false, grvAvailable = false;
float rvQ[4]  = {1, 0, 0, 0};
float grvQ[4] = {1, 0, 0, 0};
uint8_t rvAccuracy = 0;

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
  BLE.advertise();
  ledAdvertising();
}

// normalise q, return false if it is not a valid rotation yet
bool normalise(float q[4]) {
  float n = sqrtf(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
  if (n < 0.5f) return false;
  for (int i = 0; i < 4; i++) q[i] /= n;
  return true;
}

void packQuat(uint8_t *dst, const float q[4]) {
  for (int i = 0; i < 4; i++) {
    float v = q[i] * 16384.0f;
    if (v > 32767.0f) v = 32767.0f;
    if (v < -32767.0f) v = -32767.0f;
    int16_t s = (int16_t)lroundf(v);
    memcpy(dst + 2 * i, &s, 2);
  }
}

// Battery voltage from the Nicla's PMIC, in millivolts (0 = no reading)
void updateBattery() {
  float v = nicla::getCurrentBatteryVoltage();
  batteryMv = (v > 0.5f && v < 6.0f) ? (uint16_t)lroundf(v * 1000.0f) : 0;
  uint8_t b[2];
  memcpy(b, &batteryMv, 2);
  battChar.writeValue(b, sizeof(b));
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 1500) {}

  if (!nicla::begin()) Serial.println("[NICLA] PMIC initialization failed");
  nicla::setBatteryNTCEnabled(true);

  // NICLA_STANDALONE: stop the BHY2 library starting its own BLE service
  bool sensorsOk = BHY2.begin(NICLA_STANDALONE);
  nicla::leds.begin();
  if (!sensorsOk) Serial.println("[BHY2] begin() reported a problem");

  rvStarted  = rotation.begin(50);
  grvStarted = gameRotation.begin(50);
  if (!rvStarted)  Serial.println("[BHY2] rotation vector (RV) unavailable");
  if (!grvStarted) Serial.println("[BHY2] game rotation vector (GRV) unavailable");

  if (!BLE.begin()) {
    Serial.println("[BLE] BLE.begin() failed");
    ledError();
    while (true) delay(1000);
  }

  BLE.setLocalName(DEVICE_NAME);
  BLE.setDeviceName(DEVICE_NAME);
  BLE.setAdvertisedService(service);
  service.addCharacteristic(quatChar);
  service.addCharacteristic(battChar);
  BLE.addService(service);
  BLE.setEventHandler(BLEConnected, onConnected);
  BLE.setEventHandler(BLEDisconnected, onDisconnected);

  uint8_t zero[20] = {0};
  quatChar.writeValue(zero, sizeof(zero));
  updateBattery();
  BLE.advertise();
  ledAdvertising();

  Serial.print(DEVICE_NAME);
  Serial.println(" ready (packet v2: RV + GRV), advertising");
}

void loop() {
  BHY2.update();
  BLE.poll();
  uint32_t now = millis();

  if (rotation.dataAvailable()) {
    rvQ[0] = rotation.w(); rvQ[1] = rotation.x(); rvQ[2] = rotation.y(); rvQ[3] = rotation.z();
    rvAccuracy = (uint8_t)rotation.accuracy();
    rotation.clearDataAvailFlag();
    rvAvailable = true;
  }
  if (gameRotation.dataAvailable()) {
    grvQ[0] = gameRotation.w(); grvQ[1] = gameRotation.x();
    grvQ[2] = gameRotation.y(); grvQ[3] = gameRotation.z();
    gameRotation.clearDataAvailFlag();
    grvAvailable = true;
  }

  if (now - lastSent >= SEND_INTERVAL_MS) {
    lastSent = now;
    float rv[4], grv[4];
    memcpy(rv, rvQ, 16);
    memcpy(grv, grvQ, 16);

    if (rvAvailable && grvAvailable && normalise(rv) && normalise(grv) && BLE.connected()) {
      uint8_t buf[20];
      buf[0] = PACKET_VERSION;
      buf[1] = rvAccuracy > 3 ? 3 : rvAccuracy;
      packQuat(buf + 2, rv);
      packQuat(buf + 10, grv);
      memcpy(buf + 18, &seq, 2);
      int written = quatChar.writeValue(buf, sizeof(buf));
      if (written == sizeof(buf)) {
        seq++;
        sentSinceStatus++;
      } else {
        Serial.print("[BLE] write failed, bytes=");
        Serial.println(written);
      }
    }
  }

  if (now - lastBattery >= BATTERY_MS) {
    lastBattery = now;
    updateBattery();
  }

  if (now - lastStatus >= STATUS_PRINT_MS) {
    lastStatus = now;
    Serial.print("[STATUS] connected=");  Serial.print(BLE.connected());
    Serial.print(" subscribed=");         Serial.print(quatChar.subscribed());
    Serial.print(" rv=");                 Serial.print(rvAvailable);
    Serial.print(" grv=");                Serial.print(grvAvailable);
    Serial.print(" sent/s=");             Serial.print(sentSinceStatus);
    Serial.print(" seq=");                Serial.print(seq);
    Serial.print(" rvq=");                Serial.print(rvQ[0], 3);  Serial.print(",");
    Serial.print(rvQ[1], 3);  Serial.print(","); Serial.print(rvQ[2], 3);  Serial.print(",");
    Serial.print(rvQ[3], 3);
    Serial.print(" grvq=");               Serial.print(grvQ[0], 3); Serial.print(",");
    Serial.print(grvQ[1], 3); Serial.print(","); Serial.print(grvQ[2], 3); Serial.print(",");
    Serial.print(grvQ[3], 3);
    Serial.print(" compass_acc=");        Serial.print(rvAccuracy);
    Serial.print(" battery_mv=");         Serial.println(batteryMv);
    sentSinceStatus = 0;
  }
}
