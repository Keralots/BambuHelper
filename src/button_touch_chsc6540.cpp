// ChipSemi CHSC6540 capacitive touch backend (viewe_lcd_350). See
// button_touch_backend.h. I2C 0x2E, 8-bit registers. Report, from 0x02 on:
//   count, XH (low nibble), XL, YH (low nibble), YL
// The read has to start at 0x00, as in the vendor driver (esp_lcd_touch_chsc6540):
// one that starts at 0x02 keeps returning the old report, without any I2C error.
#include "button_touch_backend.h"

#if defined(USE_CHSC6540)

#include <Wire.h>

#ifndef CHSC6540_ADDR
#define CHSC6540_ADDR 0x2E
#endif
#define CHSC6540_REPORT_LEN  15
#define CHSC6540_POINTS_OFS  2
#define CHSC6540_MAX_POINTS  2
#define CHSC6540_WIDTH       320
#define CHSC6540_HEIGHT      480

static bool busReady = false;
static bool seen     = false;
// A controller that stops answering right after a release would leave the shared
// debouncer holding the press, so a failed read ends a press after this long.
static bool     lastDown = false;
static uint32_t lastOkMs = 0;
static const uint32_t DOWN_STALE_MS = 250;
static const uint32_t POLL_MS = 10;   // the controller's own report period

static bool chsc6540ReadPoint(uint8_t* buf) {
  Wire.beginTransmission(CHSC6540_ADDR);
  Wire.write(0x00);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)CHSC6540_ADDR, (uint8_t)CHSC6540_REPORT_LEN) != CHSC6540_REPORT_LEN) return false;
  uint8_t report[CHSC6540_REPORT_LEN];
  for (uint8_t& b : report) b = Wire.read();
  memcpy(buf, report + CHSC6540_POINTS_OFS, 5);
  // A read that lands while the controller updates its report comes back as FF
  // from some byte on. Taken at face value that is a release, or a wrong spot.
  if (buf[0] > CHSC6540_MAX_POINTS || buf[1] == 0xFF) return false;
  return (((buf[1] & 0x0F) << 8) | buf[2]) < CHSC6540_WIDTH &&
         (((buf[3] & 0x0F) << 8) | buf[4]) < CHSC6540_HEIGHT;
}

void touchInit() {
  lastDown = false;
  Wire.begin(CHSC6540_SDA, CHSC6540_SCL);
  Wire.setClock(400000);
  busReady = true;

  // One-shot bus scan - the first thing to look at on untested hardware.
  Serial.print("CHSC6540: I2C scan ->");
  uint8_t found = 0;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission(true) == 0) { Serial.printf(" 0x%02X", a); found++; }
  }
  if (!found) Serial.print(" (nothing)");
  Serial.println();

  uint8_t b[5];
  if (chsc6540ReadPoint(b)) {
    seen = true;
    Serial.printf("CHSC6540 touch initialized (addr 0x%02X, SDA=%d SCL=%d, points=%u)\n",
                  CHSC6540_ADDR, CHSC6540_SDA, CHSC6540_SCL, b[0]);
  } else {
    Serial.printf("CHSC6540 touch did not answer at init (addr 0x%02X, SDA=%d SCL=%d); will keep retrying at runtime\n",
                  CHSC6540_ADDR, CHSC6540_SDA, CHSC6540_SCL);
  }
}

static TouchPoll readTouch() {
  uint8_t b[5];
  if (!chsc6540ReadPoint(b)) {
    if (!seen || (lastDown && (millis() - lastOkMs) <= DOWN_STALE_MS))
      return {TouchEvent::Unavailable, false};
    lastDown = false;
    return {TouchEvent::None, false};
  }
  if (!seen) {
    Serial.printf("CHSC6540 touch became responsive at runtime (addr 0x%02X)\n", CHSC6540_ADDR);
    seen = true;
  }
  lastDown = b[0] > 0;
  lastOkMs = millis();
  TouchPoll tp = {TouchEvent::None, lastDown, lastDown};
  tp.x = (int16_t)(((b[1] & 0x0F) << 8) | b[2]);
  tp.y = (int16_t)(((b[3] & 0x0F) << 8) | b[4]);
  return tp;
}

TouchPoll touchPoll() {
  if (!busReady) return {TouchEvent::Unavailable, false};
  static TouchPoll last = {TouchEvent::Unavailable, false};
  static uint32_t lastPollMs = 0;
  if (millis() - lastPollMs >= POLL_MS) {
    lastPollMs = millis();
    last = readTouch();
  }
  return last;
}

#endif  // USE_CHSC6540
