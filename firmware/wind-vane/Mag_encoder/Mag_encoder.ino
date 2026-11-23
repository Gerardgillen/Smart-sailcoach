#include <Wire.h>
#include <math.h>

// ---- AS5600 wind vane ----
constexpr uint8_t AS5600_ADDR = 0x36;
float bowOffsetDeg = 0.0f;   // sensor reading when vane points at the bow

float windAngle = 0.0f;      // latest wind angle: -180 to +180 deg (0 = bow)
bool windAngleValid = false; // false if last read failed or no magnet

bool as5600Read(uint8_t reg, uint8_t *buf, uint8_t count) {
  Wire.beginTransmission(AS5600_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(AS5600_ADDR, count) != count) return false;
  for (uint8_t i = 0; i < count; i++) buf[i] = Wire.read();
  return true;
}

void readWindAngle() {
  uint8_t b[2];

  if (!as5600Read(0x0B, b, 1)) {
    Serial.println("Wind: I2C status read failed");
    windAngleValid = false;
    return;
  }

  if (!(b[0] & 0x20)) {
    Serial.println("Wind: no magnet detected");
    windAngleValid = false;
    return;
  }

  if (!as5600Read(0x0C, b, 2)) {
    Serial.println("Wind: I2C angle read failed");
    windAngleValid = false;
    return;
  }

  uint16_t raw = ((uint16_t(b[0]) << 8) | b[1]) & 0x0FFF;
  float sensorAngle = raw * (360.0f / 4096.0f);

  windAngle = fmodf(sensorAngle - bowOffsetDeg + 540.0f, 360.0f) - 180.0f;
  windAngleValid = true;

  Serial.printf("Wind | Raw: %u | Sensor: %.2f deg | Relative: %.2f deg\n",
                raw, sensorAngle, windAngle);
}


void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22, 100000);   // only once for all I2C sensors
  // ...your other setup
}

void loop() {
  readWindAngle();
  // ...rest of your loop
}