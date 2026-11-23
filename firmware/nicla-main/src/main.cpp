// ─────────────────────────────────────────────────────────────────
//  NiclaMain – boat orientation (hull-mounted Nicla Sense ME)   (firmware v2)
//
//  Sends TWO orientations and acceleration over BLE using 20-byte packets:
//    RV  = rotation vector      (gyro + accel + MAGNETOMETER) → compass heading
//    GRV = game rotation vector (gyro + accel only, NO compass) → boom angle
//  The boom angle uses GRV so compass errors can't leak into it.
//
//  Orientation packet v2 (20 bytes, fits the default BLE MTU of 23):
//    [0]     version = 2
//    [1]     RV accuracy (0-3, 3 = compass well calibrated)
//    [2..9]  RV  quaternion  w,x,y,z  as int16, value × 16384
//    [10..17]GRV quaternion  w,x,y,z  as int16, value × 16384
//    [18..19]seq (uint16)
//
//  Acceleration packet v3 (20 bytes):
//    [0]     version = 3
//    [1]     reserved = 0
//    [2..7]  acceleration x,y,z as int16, raw BHY2 accelerometer units (mg)
//    [8..17]reserved = 0
//    [18..19]seq (uint16)
//
//  Disconnect-test packet v4 (20 bytes):
//    [0]     version = 4
//    [1]     test reason = 1
//    [2..5]  milliseconds since the test connection started (uint32)
//    [18..19]seq (uint16)
//
//  Version 2 and version 3 packets alternate on the same characteristic.
//
//  Board: Arduino Nicla Sense ME   Libraries: Arduino_BHY2, ArduinoBLE
// ─────────────────────────────────────────────────────────────────
#include <Arduino.h>
#include <ArduinoBLE.h>
#include <Arduino_BHY2.h>
#include "Nicla_System.h"

// ── Identity (must match the ESP32 gateway) ──────────────────────
const char *DEVICE_NAME  = "NiclaMain";
const char *SERVICE_UUID = "e905de3e-0000-44de-92c4-bb6e0bbb0212";
const char *CHAR_UUID    = "917649a1-d98e-11e5-9eec-0222a5d5c51b";

const uint8_t  PACKET_VERSION   = 2;
const uint8_t  ACCEL_PACKET_VERSION = 3;
const uint8_t  DISCONNECT_TEST_PACKET_VERSION = 4;
const uint32_t SEND_INTERVAL_MS = 50;    // 20 Hz → less lag between the two boards
const uint32_t STATUS_PRINT_MS  = 1000;

BLEService service(SERVICE_UUID);
BLECharacteristic quatChar(CHAR_UUID, BLERead | BLENotify, 20, true);

SensorQuaternion rotation(SENSOR_ID_RV);       // with compass
SensorQuaternion gameRotation(SENSOR_ID_GAMERV); // gyro + accel only
SensorXYZ accelerometer(SENSOR_ID_ACC);

uint16_t seq = 0;
uint32_t lastSent = 0, lastStatus = 0, sentSinceStatus = 0;
bool rvStarted = false, grvStarted = false;
bool rvAvailable = false, grvAvailable = false;
bool accelAvailable = false;
float rvQ[4]  = {1, 0, 0, 0};
float grvQ[4] = {1, 0, 0, 0};
int16_t accel[3] = {0, 0, 0};
uint8_t rvAccuracy = 0;
bool nextPacketIsAccel = false;
uint32_t disconnectTestConnectedAt = 0;
bool disconnectTestTriggered = false;

void ledAdvertising() { nicla::leds.setColor(blue); }
void ledConnected()   { nicla::leds.setColor(green); }
void ledError()       { nicla::leds.setColor(red); }

void onConnected(BLEDevice central) {
  Serial.print("[BLE] connected to ");
  Serial.println(central.address());
  ledConnected();
  disconnectTestConnectedAt = millis();
  disconnectTestTriggered = false;
}

void onDisconnected(BLEDevice central) {
  Serial.print("[BLE] disconnected from ");
  Serial.print(central.address());
  Serial.println(" -> advertising again");
  disconnectTestConnectedAt = 0;
  disconnectTestTriggered = false;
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

// TEST ONLY: uncomment disconnectedTesting() in loop() to enable.
// After five seconds of connection, send one v4 test packet and disconnect.
void disconnectedTesting() {
  if (!BLE.connected()) {
    disconnectTestConnectedAt = 0;
    disconnectTestTriggered = false;
    return;
  }

  if (disconnectTestConnectedAt == 0) {
    disconnectTestConnectedAt = millis();
  }

  if (disconnectTestTriggered ||
      millis() - disconnectTestConnectedAt < 5000) {
    return;
  }

  uint8_t buf[20] = {0};
  uint32_t connectedFor = millis() - disconnectTestConnectedAt;
  buf[0] = DISCONNECT_TEST_PACKET_VERSION;
  buf[1] = 1; // deliberate disconnect test
  memcpy(buf + 2, &connectedFor, sizeof(connectedFor));
  memcpy(buf + 18, &seq, sizeof(seq));

  int written = quatChar.writeValue(buf, sizeof(buf));
  Serial.print("[TEST] disconnect packet sent, bytes=");
  Serial.print(written);
  Serial.print(" connected_ms=");
  Serial.println(connectedFor);
  disconnectTestTriggered = true;

  delay(100);
  Serial.println("[TEST] disconnecting BLE connection");
  if (!BLE.disconnect()) {
    Serial.println("[TEST] BLE.disconnect() failed");
  }
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 1500) {}

  // NICLA_STANDALONE: stop the BHY2 library starting its own BLE service
  bool sensorsOk = BHY2.begin(NICLA_STANDALONE);
  nicla::leds.begin();
  if (!sensorsOk) Serial.println("[BHY2] begin() reported a problem");

  rvStarted  = rotation.begin(50);
  grvStarted = gameRotation.begin(50);
  bool accelStarted = accelerometer.begin(50);
  if (!rvStarted)  Serial.println("[BHY2] rotation vector (RV) unavailable");
  if (!grvStarted) Serial.println("[BHY2] game rotation vector (GRV) unavailable");
  if (!accelStarted) Serial.println("[BHY2] accelerometer unavailable");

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
  Serial.println(" ready (packet v2 orientation + v3 acceleration), advertising");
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
  if (accelerometer.dataAvailable()) {
    accel[0] = accelerometer.x();
    accel[1] = accelerometer.y();
    accel[2] = accelerometer.z();
    accelerometer.clearDataAvailFlag();
    accelAvailable = true;
  }

  // TEST ONLY: uncomment to disconnect five seconds after connecting.
    //disconnectedTesting();

  if (now - lastSent >= SEND_INTERVAL_MS) {
    lastSent = now;
    if (BLE.connected() && accelAvailable && nextPacketIsAccel) {
      uint8_t buf[20];
      memset(buf, 0, sizeof(buf));
      buf[0] = ACCEL_PACKET_VERSION;
      memcpy(buf + 2, accel, sizeof(accel));
      memcpy(buf + 18, &seq, 2);
      int written = quatChar.writeValue(buf, sizeof(buf));
      if (written == sizeof(buf)) {
        seq++;
        sentSinceStatus++;
        nextPacketIsAccel = false;
      } else {
        Serial.print("[BLE] write failed, bytes=");
        Serial.println(written);
      }
    } else if (BLE.connected() && rvAvailable && grvAvailable) {
      float rv[4], grv[4];
      memcpy(rv, rvQ, 16);
      memcpy(grv, grvQ, 16);

      if (normalise(rv) && normalise(grv)) {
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
          nextPacketIsAccel = true;
        } else {
          Serial.print("[BLE] write failed, bytes=");
          Serial.println(written);
        }
      }
    }
  }

  if (now - lastStatus >= STATUS_PRINT_MS) {
    lastStatus = now;
    Serial.print("[STATUS] connected=");  Serial.print(BLE.connected());
    Serial.print(" subscribed=");         Serial.print(quatChar.subscribed());
    Serial.print(" rv=");                 Serial.print(rvAvailable);
    Serial.print(" grv=");                Serial.print(grvAvailable);
    Serial.print(" accel=");              Serial.print(accelAvailable);
    Serial.print(" sent/s=");             Serial.print(sentSinceStatus);
    Serial.print(" seq=");                Serial.print(seq);
    Serial.print(" rvq=");                Serial.print(rvQ[0], 3);  Serial.print(",");
    Serial.print(rvQ[1], 3);  Serial.print(","); Serial.print(rvQ[2], 3);  Serial.print(",");
    Serial.print(rvQ[3], 3);
    Serial.print(" grvq=");               Serial.print(grvQ[0], 3); Serial.print(",");
    Serial.print(grvQ[1], 3); Serial.print(","); Serial.print(grvQ[2], 3); Serial.print(",");
    Serial.print(grvQ[3], 3);
    Serial.print(" compass_acc=");        Serial.println(rvAccuracy);
    sentSinceStatus = 0;
  }
}
