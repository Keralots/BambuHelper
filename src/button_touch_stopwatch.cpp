// M5Stack StopWatch capacitive touch backend (auto-detects CST820B @0x15 or
// CST9217 @0x5A on the internal I2C bus). See button_touch_backend.h.
#include "button_touch_backend.h"

#if defined(USE_STOPWATCH_TOUCH)

#include <Wire.h>

namespace {

constexpr uint8_t CST820_ADDR          = 0x15;
constexpr uint8_t CST820_TOUCH_NUM_REG = 0x02;

constexpr uint8_t CST9217_ADDR         = 0x5A;
constexpr uint8_t CST9217_ACK          = 0xAB;
constexpr uint8_t CST9217_REPORT_LEN   = 15;
constexpr uint8_t CST9217_MAX_FINGERS  = 2;

enum class TouchChip : uint8_t { Unknown = 0, Cst820, Cst9217 };

bool      busReady    = false;
TouchChip detected    = TouchChip::Unknown;
bool      lastDown    = false;
uint32_t  lastFrameMs = 0;
uint32_t  lastProbeMs = 0;
constexpr uint32_t DOWN_STALE_MS  = 1000;
constexpr uint32_t PROBE_RETRY_MS = 2000;

bool i2cProbe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission(true) == 0;
}

bool detectChip() {
  if (i2cProbe(CST820_ADDR)) {
    detected = TouchChip::Cst820;
    Serial.printf("StopWatch touch: detected CST820/CST816 @0x%02X (SDA=%d SCL=%d)\n",
                  CST820_ADDR, STOPWATCH_I2C_SDA, STOPWATCH_I2C_SCL);
    return true;
  }
  if (i2cProbe(CST9217_ADDR)) {
    detected = TouchChip::Cst9217;
    Serial.printf("StopWatch touch: detected CST9217 @0x%02X (SDA=%d SCL=%d)\n",
                  CST9217_ADDR, STOPWATCH_I2C_SDA, STOPWATCH_I2C_SCL);
    return true;
  }
  return false;
}

bool readCst820(uint8_t* buf) {
  Wire.beginTransmission(CST820_ADDR);
  Wire.write(CST820_TOUCH_NUM_REG);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(CST820_ADDR, (uint8_t)5) != 5) return false;
  for (int i = 0; i < 5; i++) buf[i] = Wire.read();
  return true;
}

bool readCst9217(bool& valid, bool& down, int16_t& x, int16_t& y) {
  uint8_t rb[CST9217_REPORT_LEN] = {0};
  Wire.beginTransmission(CST9217_ADDR);
  Wire.write(0xD0);
  Wire.write(0x00);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(CST9217_ADDR, CST9217_REPORT_LEN) != CST9217_REPORT_LEN)
    return false;
  for (uint8_t i = 0; i < CST9217_REPORT_LEN; i++) rb[i] = Wire.read();

  Wire.beginTransmission(CST9217_ADDR);
  Wire.write(0xD0);
  Wire.write(0x00);
  Wire.write(CST9217_ACK);
  Wire.endTransmission(true);

  valid = (rb[6] == CST9217_ACK);
  if (!valid) return true;
  const uint8_t fingers = rb[5] & 0x7F;
  down = fingers > 0 && fingers <= CST9217_MAX_FINGERS && (rb[0] & 0x0F) == 0x06;
  if (down) {
    x = (int16_t)(((uint16_t)rb[1] << 4) | ((rb[3] >> 4) & 0x0F));
    y = (int16_t)(((uint16_t)rb[2] << 4) | (rb[3] & 0x0F));
  }
  return true;
}

}  // namespace

void touchInit() {
  detected    = TouchChip::Unknown;
  lastDown    = false;
  lastFrameMs = 0;
  lastProbeMs = millis();

#ifdef STOPWATCH_TOUCH_INT
  pinMode(STOPWATCH_TOUCH_INT, INPUT_PULLUP);
#endif
  Wire.begin(STOPWATCH_I2C_SDA, STOPWATCH_I2C_SCL);
  Wire.setClock(100000);
  busReady = true;

  Serial.print("StopWatch touch: I2C scan ->");
  uint8_t found = 0;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    if (i2cProbe(a)) { Serial.printf(" 0x%02X", a); found++; }
  }
  if (!found) Serial.print(" (nothing)");
  Serial.println();

  // Touch reset was released during initDisplay(); retry briefly if waking up.
  for (int i = 0; i < 6; i++) {
    if (detectChip()) return;
    delay(15);
  }
  Serial.println("StopWatch touch: neither 0x15 (CST820) nor 0x5A (CST9217) answered; will retry");
}

TouchPoll touchPoll() {
  if (!busReady) return {TouchEvent::Unavailable, false};

  if (detected == TouchChip::Unknown) {
    uint32_t now = millis();
    if (now - lastProbeMs < PROBE_RETRY_MS) return {TouchEvent::Unavailable, false};
    lastProbeMs = now;
    if (!detectChip()) return {TouchEvent::Unavailable, false};
  }

  if (detected == TouchChip::Cst820) {
    uint8_t b[5];
    if (!readCst820(b)) return {TouchEvent::Unavailable, false};
    const bool down = b[0] > 0;
    TouchPoll tp = {TouchEvent::None, down, down};
    // M5Stack StopWatch CST820 reports half-resolution coordinates (0..233)
    // for the 466x466 panel (per M5GFX m5stopwatch.json spec).
    // Raw 233 would land on 466, one past the panel edge.
    tp.x = (int16_t)min((((b[1] & 0x0F) << 8) | b[2]) * 2, 465);
    tp.y = (int16_t)min((((b[3] & 0x0F) << 8) | b[4]) * 2, 465);
    return tp;
  }

  static int16_t lastX = 0, lastY = 0;
  bool valid = false, down = false;
  int16_t x = lastX, y = lastY;
  if (!readCst9217(valid, down, x, y)) return {TouchEvent::Unavailable, false};
  if (!valid) {
    if (lastDown && (millis() - lastFrameMs) > DOWN_STALE_MS) lastDown = false;
    TouchPoll tp = {TouchEvent::None, lastDown, lastDown};
    tp.x = lastX; tp.y = lastY;
    return tp;
  }
  lastDown    = down;
  lastFrameMs = millis();
  if (down) { lastX = x; lastY = y; }
  TouchPoll tp = {TouchEvent::None, lastDown, lastDown};
  tp.x = lastX; tp.y = lastY;
  return tp;
}

#endif  // USE_STOPWATCH_TOUCH
