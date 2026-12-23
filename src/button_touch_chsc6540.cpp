// ChipSemi CHSC6540 capacitive touch backend (viewe_lcd_350). See
// button_touch_backend.h. I2C 0x2E, 8-bit registers. One burst from 0x02:
//   count, XH (low nibble), XL, YH (low nibble), YL
// Same layout as the vendor driver (esp_lcd_touch_chsc6540), which polls too.
#include "button_touch_backend.h"

#if defined(USE_CHSC6540)

#include <Wire.h>

#ifndef CHSC6540_ADDR
#define CHSC6540_ADDR 0x2E
#endif
#define CHSC6540_REG_POINTS  0x02
#define CHSC6540_MAX_POINTS  2

static bool busReady = false;
static bool seen     = false;
// A controller that stops answering right after a release would leave the shared
// debouncer holding the press, so a failed read ends a press after this long.
static bool     lastDown = false;
static uint32_t lastOkMs = 0;
static const uint32_t DOWN_STALE_MS = 250;

static bool chsc6540ReadPoint(uint8_t* buf) {
  Wire.beginTransmission(CHSC6540_ADDR);
  Wire.write(CHSC6540_REG_POINTS);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)CHSC6540_ADDR, (uint8_t)5) != 5) return false;
  for (int i = 0; i < 5; i++) buf[i] = Wire.read();
  return true;
}

void touchInit() {
  lastDown = false;
  Wire.begin(CHSC6540_SDA, CHSC6540_SCL);
  Wire.setClock(400000);
  busReady = true;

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

TouchPoll touchPoll() {
  if (!busReady) return {TouchEvent::Unavailable, false};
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
  lastDown = b[0] > 0 && b[0] <= CHSC6540_MAX_POINTS;
  lastOkMs = millis();
  TouchPoll tp = {TouchEvent::None, lastDown, lastDown};
  tp.x = (int16_t)(((b[1] & 0x0F) << 8) | b[2]);
  tp.y = (int16_t)(((b[3] & 0x0F) << 8) | b[4]);
  return tp;
}

#endif  // USE_CHSC6540
