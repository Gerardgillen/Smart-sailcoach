// AS5600 wind vane tuning sketch (ESP32, I2C 0x36, SDA 21 / SCL 22)
//
// Measures how noisy the vane is and lets you try smoothing settings live
// over Serial (115200 baud, line ending "Newline"), with no reflashing.
// Type "help" in the Serial Monitor for the command list.
//
// Smoothing chain, applied to every sample:
//   AS5600 chip filter (sf / fth / hyst, set in the chip's CONF register)
//   -> deadband  (ignore changes smaller than N deg)
//   -> EMA       (smoothed += alpha * difference, done the short way round
//                 the circle, so 179 -> -179 is a 2 deg step, not 358)
//   -> rate limit (max deg/s the output may move, 0 = off)
//
// "save" stores the settings in flash; they are loaded again at power-up.

#include <Wire.h>
#include <Preferences.h>
#include <math.h>

// ---- Pins and chip ----
constexpr int SDA_PIN = 21;
constexpr int SCL_PIN = 22;
constexpr uint8_t AS5600_ADDR = 0x36;
constexpr uint8_t REG_CONF_H = 0x07;   // WD | FTH[2:0] | SF[1:0]
constexpr uint8_t REG_CONF_L = 0x08;   // PWMF | OUTS | HYST[1:0] | PM[1:0]
constexpr uint8_t REG_RAW_ANGLE = 0x0C;
constexpr uint8_t REG_ANGLE = 0x0E;    // same angle, but with chip hysteresis applied
constexpr uint8_t REG_STATUS = 0x0B;
constexpr uint8_t REG_AGC = 0x1A;
constexpr uint8_t REG_MAGNITUDE = 0x1B;

// ---- Tunable settings (changed live over Serial) ----
struct Settings {
  float alpha = 0.15f;        // EMA weight of each new sample, 0..1 (1 = no smoothing)
  float deadbandDeg = 0.5f;   // ignore changes smaller than this
  float maxRateDps = 0.0f;    // max output change in deg/s, 0 = off
  uint16_t sampleHz = 50;     // how often the AS5600 is read
  uint16_t printHz = 10;      // how often a line is printed
  uint8_t sf = 0;             // chip slow filter: 0=16x (smoothest) 1=8x 2=4x 3=2x (fastest)
  uint8_t fth = 0;            // chip fast-filter threshold: 0=off (slow filter only), 1..7
  uint8_t hyst = 0;           // chip output hysteresis: 0=off, 1..3 LSB
  bool useAngleReg = false;   // false = RAW_ANGLE, true = ANGLE (has chip hysteresis)
  float bowOffsetDeg = 0.0f;  // sensor reading when the vane points at the bow
};
Settings cfg;
Preferences prefs;

// ---- State ----
float smoothed = 0.0f;        // smoothed relative angle, -180..180
bool haveSmoothed = false;
float lastRel = 0.0f;         // last unsmoothed relative angle
bool plotMode = true;         // true = Serial Plotter format, false = readable text
uint32_t lastSampleUs = 0;
uint32_t lastPrintMs = 0;
uint32_t i2cErrors = 0;
uint32_t noMagnet = 0;

// Rolling 1-second numbers for the text view
float sumRawRate = 0, sumSmRate = 0;
uint32_t rateCount = 0;

// Still test
bool testing = false;
uint32_t testEndMs = 0;
uint32_t testN = 0;
double rawSumSin = 0, rawSumCos = 0, smSumSin = 0, smSumCos = 0;
const int TEST_MAX = 3000;    // 60 s at 50 Hz
float testRaw[TEST_MAX];
float testSm[TEST_MAX];
float testRawRateSum = 0, testSmRateSum = 0;

// ---------------------------------------------------------------------------

float wrap180(float a) {
  a = fmodf(a + 180.0f, 360.0f);
  if (a < 0) a += 360.0f;
  return a - 180.0f;
}

bool as5600Read(uint8_t reg, uint8_t *buf, uint8_t count) {
  Wire.beginTransmission(AS5600_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(AS5600_ADDR, count) != count) return false;
  for (uint8_t i = 0; i < count; i++) buf[i] = Wire.read();
  return true;
}

bool as5600Write(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(AS5600_ADDR);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

// Writes sf / fth / hyst into the chip's CONF register. This is NOT burned
// into the chip (no BURN command), so it resets at power-up; the sketch
// writes it again on every boot.
bool applyChipConfig() {
  uint8_t c[2];
  if (!as5600Read(REG_CONF_H, c, 2)) return false;
  c[0] = (c[0] & ~0x1F) | ((cfg.fth & 0x07) << 2) | (cfg.sf & 0x03);
  c[1] = (c[1] & ~0x0C) | ((cfg.hyst & 0x03) << 2);
  return as5600Write(REG_CONF_H, c[0]) && as5600Write(REG_CONF_L, c[1]);
}

// Returns false if the read failed or there is no magnet.
bool readSensorDeg(float &deg, uint16_t &raw) {
  uint8_t b[2];
  if (!as5600Read(REG_STATUS, b, 1)) { i2cErrors++; return false; }
  if (!(b[0] & 0x20)) { noMagnet++; return false; }
  if (!as5600Read(cfg.useAngleReg ? REG_ANGLE : REG_RAW_ANGLE, b, 2)) { i2cErrors++; return false; }
  raw = ((uint16_t(b[0]) << 8) | b[1]) & 0x0FFF;
  deg = raw * (360.0f / 4096.0f);
  return true;
}

// One step of the smoothing chain. dt in seconds.
float smoothStep(float rel, float dt) {
  if (!haveSmoothed) { haveSmoothed = true; return rel; }
  float diff = wrap180(rel - smoothed);          // short way round the circle
  if (fabsf(diff) < cfg.deadbandDeg) return smoothed;
  float step = cfg.alpha * diff;
  if (cfg.maxRateDps > 0) {
    float maxStep = cfg.maxRateDps * dt;
    if (step > maxStep) step = maxStep;
    if (step < -maxStep) step = -maxStep;
  }
  return wrap180(smoothed + step);
}

// ---- Settings storage ----
void loadSettings() {
  prefs.begin("vanetune", true);
  if (prefs.isKey("cfg") && prefs.getBytesLength("cfg") == sizeof(Settings)) {
    prefs.getBytes("cfg", &cfg, sizeof(Settings));
  }
  prefs.end();
}

void saveSettings() {
  prefs.begin("vanetune", false);
  prefs.putBytes("cfg", &cfg, sizeof(Settings));
  prefs.end();
}

// ---- Output ----
void printSettings() {
  float dt = 1.0f / cfg.sampleHz;
  float tau = (cfg.alpha > 0) ? dt * (1.0f - cfg.alpha) / cfg.alpha : INFINITY;
  const char *sfNames[] = {"16x (smoothest)", "8x", "4x", "2x (fastest)"};
  const int fthLsb[] = {0, 6, 7, 9, 18, 21, 24, 10};
  Serial.println();
  Serial.println("---- Current settings ----");
  Serial.printf("alpha    %.3f   (EMA, time constant about %.2f s)\n", cfg.alpha, tau);
  Serial.printf("dead     %.2f deg\n", cfg.deadbandDeg);
  Serial.printf("rate     %.1f deg/s %s\n", cfg.maxRateDps, cfg.maxRateDps > 0 ? "" : "(off)");
  Serial.printf("hz       %u samples/s, print %u lines/s\n", cfg.sampleHz, cfg.printHz);
  Serial.printf("sf       %u = %s\n", cfg.sf, sfNames[cfg.sf & 3]);
  if (cfg.fth == 0) Serial.println("fth      0 = off (slow filter only)");
  else Serial.printf("fth      %u = jump to fast filter above %d LSB\n", cfg.fth, fthLsb[cfg.fth & 7]);
  Serial.printf("hyst     %u LSB%s\n", cfg.hyst, cfg.useAngleReg ? "" : "  (only has an effect with 'reg angle')");
  Serial.printf("reg      %s\n", cfg.useAngleReg ? "angle (0x0E)" : "raw (0x0C)");
  Serial.printf("bow      %.2f deg\n", cfg.bowOffsetDeg);
  Serial.printf("errors   i2c=%lu  no-magnet=%lu\n", (unsigned long)i2cErrors, (unsigned long)noMagnet);
  Serial.println("--------------------------");
}

void printHelp() {
  Serial.println();
  Serial.println("---- Commands (type then Enter) ----");
  Serial.println("a 0.1      EMA alpha 0..1. Smaller = smoother but slower. 1 = off");
  Serial.println("d 0.5      deadband in deg. Changes smaller than this are ignored");
  Serial.println("r 90       max output rate deg/s (0 = off)");
  Serial.println("hz 50      sample rate (5..200)");
  Serial.println("p 10       print rate (1..50 lines/s)");
  Serial.println("sf 0       chip slow filter 0=16x smoothest .. 3=2x fastest");
  Serial.println("fth 0      chip fast-filter threshold 0=off .. 7");
  Serial.println("hyst 0     chip hysteresis 0..3 LSB (use with 'reg angle')");
  Serial.println("reg raw    read RAW_ANGLE  |  reg angle  read ANGLE (with hysteresis)");
  Serial.println("test 10    hold the vane still: measure noise for N seconds");
  Serial.println("zero       current direction becomes 0 (bow)");
  Serial.println("diag       magnet strength (AGC, magnitude, too weak/strong)");
  Serial.println("plot       Serial Plotter output  |  text  readable output");
  Serial.println("show       print settings   |  save  store in flash  |  reset  defaults");
  Serial.println("------------------------------------");
}

void printDiag() {
  uint8_t st, agc, mag[2];
  if (!as5600Read(REG_STATUS, &st, 1) || !as5600Read(REG_AGC, &agc, 1) ||
      !as5600Read(REG_MAGNITUDE, mag, 2)) {
    Serial.println("diag: I2C read failed (check wiring, address 0x36)");
    return;
  }
  uint16_t magnitude = ((uint16_t(mag[0]) << 8) | mag[1]) & 0x0FFF;
  Serial.println();
  Serial.printf("Magnet detected: %s\n", (st & 0x20) ? "yes" : "NO");
  Serial.printf("Too weak (ML):   %s\n", (st & 0x10) ? "YES - move magnet closer" : "no");
  Serial.printf("Too strong (MH): %s\n", (st & 0x08) ? "YES - move magnet further away" : "no");
  Serial.printf("AGC: %u  (5V: 0..255, 3.3V: 0..128; middle of the range is best)\n", agc);
  Serial.printf("Magnitude: %u\n", magnitude);
  Serial.println("A weak or off-centre magnet is the most common cause of jitter.");
}

// ---- Still test ----
void startTest(int seconds) {
  if (seconds < 1) seconds = 1;
  if (seconds * cfg.sampleHz > TEST_MAX) seconds = TEST_MAX / cfg.sampleHz;
  testN = 0;
  rawSumSin = rawSumCos = smSumSin = smSumCos = 0;
  testRawRateSum = testSmRateSum = 0;
  testing = true;
  testEndMs = millis() + seconds * 1000UL;
  Serial.printf("\nTEST: hold the vane still for %d s...\n", seconds);
}

void testStats(const float *v, double sSin, double sCos, float &mean, float &sd, float &p2p) {
  mean = atan2f((float)sSin, (float)sCos) * 180.0f / PI;
  double sq = 0;
  float lo = 1e9, hi = -1e9;
  for (uint32_t i = 0; i < testN; i++) {
    float e = wrap180(v[i] - mean);
    sq += e * e;
    if (e < lo) lo = e;
    if (e > hi) hi = e;
  }
  sd = sqrtf((float)(sq / testN));
  p2p = hi - lo;
}

void finishTest() {
  testing = false;
  if (testN < 2) { Serial.println("TEST: not enough samples (magnet?)"); return; }
  float rm, rsd, rp, sm, ssd, sp;
  testStats(testRaw, rawSumSin, rawSumCos, rm, rsd, rp);
  testStats(testSm, smSumSin, smSumCos, sm, ssd, sp);
  float rRate = testRawRateSum / (testN - 1);
  float sRate = testSmRateSum / (testN - 1);
  Serial.println();
  Serial.printf("TEST RESULT (%lu samples at %u Hz)\n", (unsigned long)testN, cfg.sampleHz);
  Serial.println("               raw       smoothed");
  Serial.printf("mean deg     %8.2f   %8.2f\n", rm, sm);
  Serial.printf("std dev deg  %8.3f   %8.3f\n", rsd, ssd);
  Serial.printf("peak-peak    %8.3f   %8.3f\n", rp, sp);
  Serial.printf("avg |rate|   %8.2f   %8.2f  deg/s\n", rRate, sRate);
  Serial.printf("(1 LSB = %.3f deg)\n", 360.0f / 4096.0f);
  if (ssd > 0.001f) Serial.printf("Noise reduced %.1fx\n", rsd / ssd);
  printSettings();
}

// ---- Serial commands ----
void handleCommand(String line) {
  line.trim();
  if (line.length() == 0) return;
  int sp = line.indexOf(' ');
  String cmd = (sp < 0) ? line : line.substring(0, sp);
  String arg = (sp < 0) ? "" : line.substring(sp + 1);
  arg.trim();
  cmd.toLowerCase();
  float v = arg.toFloat();
  bool chip = false;

  if (cmd == "a" || cmd == "alpha") cfg.alpha = constrain(v, 0.001f, 1.0f);
  else if (cmd == "d" || cmd == "dead") cfg.deadbandDeg = constrain(v, 0.0f, 20.0f);
  else if (cmd == "r" || cmd == "rate") cfg.maxRateDps = constrain(v, 0.0f, 2000.0f);
  else if (cmd == "hz") cfg.sampleHz = constrain((int)v, 5, 200);
  else if (cmd == "p") cfg.printHz = constrain((int)v, 1, 50);
  else if (cmd == "sf") { cfg.sf = constrain((int)v, 0, 3); chip = true; }
  else if (cmd == "fth") { cfg.fth = constrain((int)v, 0, 7); chip = true; }
  else if (cmd == "hyst") { cfg.hyst = constrain((int)v, 0, 3); chip = true; }
  else if (cmd == "reg") cfg.useAngleReg = arg.startsWith("ang");
  else if (cmd == "test") { startTest(arg.length() ? (int)v : 10); return; }
  else if (cmd == "zero") {
    float deg; uint16_t raw;
    if (readSensorDeg(deg, raw)) {
      cfg.bowOffsetDeg = deg;
      haveSmoothed = false;
      Serial.printf("Bow offset set to %.2f deg (type 'save' to keep it)\n", deg);
    } else Serial.println("zero: could not read the sensor");
    return;
  }
  else if (cmd == "diag") { printDiag(); return; }
  else if (cmd == "plot") { plotMode = true; return; }
  else if (cmd == "text") { plotMode = false; return; }
  else if (cmd == "show") { printSettings(); return; }
  else if (cmd == "save") { saveSettings(); Serial.println("Saved to flash."); return; }
  else if (cmd == "reset") { cfg = Settings(); chip = true; haveSmoothed = false; }
  else if (cmd == "help" || cmd == "?") { printHelp(); return; }
  else { Serial.printf("Unknown command '%s'. Type help\n", cmd.c_str()); return; }

  if (chip && !applyChipConfig()) Serial.println("Could not write the AS5600 config (I2C)");
  printSettings();
}

// A command ends at Enter (CR or LF), or after 300 ms with no new characters,
// so it also works when the Serial Monitor sends "No line ending".
void runCommand(String &buf) {
  buf.trim();
  if (buf.length()) {
    Serial.printf("\n> %s\n", buf.c_str());
    handleCommand(buf);
  }
  buf = "";
}

void readSerial() {
  static String buf;
  static uint32_t lastCharMs = 0;
  while (Serial.available()) {
    char c = Serial.read();
    lastCharMs = millis();
    if (c == '\n' || c == '\r') runCommand(buf);
    else if (buf.length() < 40) buf += c;
  }
  if (buf.length() && millis() - lastCharMs > 300) runCommand(buf);
}

// ---------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);
  delay(300);
  Wire.begin(SDA_PIN, SCL_PIN, 400000);
  loadSettings();
  if (!applyChipConfig()) Serial.println("AS5600 not found at 0x36 (check wiring)");
  Serial.println("\nAS5600 wind vane tuning. Type 'help' for commands.");
  printSettings();
  lastSampleUs = micros();
}

void loop() {
  readSerial();

  uint32_t nowUs = micros();
  uint32_t periodUs = 1000000UL / cfg.sampleHz;
  if (nowUs - lastSampleUs < periodUs) return;
  float dt = (nowUs - lastSampleUs) / 1e6f;
  lastSampleUs = nowUs;

  float deg; uint16_t raw;
  if (!readSensorDeg(deg, raw)) return;

  float rel = wrap180(deg - cfg.bowOffsetDeg);
  float prevSmoothed = smoothed;
  bool hadPrev = haveSmoothed;
  smoothed = smoothStep(rel, dt);

  if (hadPrev) {
    float rawRate = fabsf(wrap180(rel - lastRel)) / dt;
    float smRate = fabsf(wrap180(smoothed - prevSmoothed)) / dt;
    sumRawRate += rawRate; sumSmRate += smRate; rateCount++;
    if (testing && testN > 0) { testRawRateSum += rawRate; testSmRateSum += smRate; }
  }
  lastRel = rel;

  if (testing) {
    if (testN < TEST_MAX) {
      testRaw[testN] = rel; testSm[testN] = smoothed;
      float rr = rel * PI / 180.0f, sr = smoothed * PI / 180.0f;
      rawSumSin += sinf(rr); rawSumCos += cosf(rr);
      smSumSin += sinf(sr); smSumCos += cosf(sr);
      testN++;
    }
    if ((int32_t)(millis() - testEndMs) >= 0 || testN >= TEST_MAX) finishTest();
    return;   // keep the output quiet during the test
  }

  uint32_t nowMs = millis();
  if (nowMs - lastPrintMs < 1000UL / cfg.printHz) return;
  lastPrintMs = nowMs;
  float avgRaw = rateCount ? sumRawRate / rateCount : 0;
  float avgSm = rateCount ? sumSmRate / rateCount : 0;
  sumRawRate = sumSmRate = 0; rateCount = 0;

  if (plotMode) {
    // Arduino IDE Serial Plotter: one "label:value" pair per series
    Serial.printf("raw:%.2f smoothed:%.2f\n", rel, smoothed);
  } else {
    Serial.printf("raw %4u | rel %7.2f | smoothed %7.2f | rate raw %6.1f sm %6.1f deg/s\n",
                  raw, rel, smoothed, avgRaw, avgSm);
  }
}
