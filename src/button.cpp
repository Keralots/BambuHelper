#include "button.h"
#include "settings.h"
#include "buzzer.h"
#include "button_touch_backend.h"
#include "config.h"
#include "led.h"   // isBoardPinFree()
#include "panel_dsi_boards.h"
#include "ui_lvgl/ui_lvgl.h"

// Touch-driver specifics live in button_touch_<driver>.cpp behind the
// button_touch_backend.h interface (mirrors the buzzer backends). This file owns
// pin sanitizing, the shared debounce/hold state, and the GPIO button types.

static bool lastRaw = false;
static bool stableState = false;
static unsigned long lastChangeMs = 0;
static unsigned long pressStartMs = 0;
static const unsigned long DEBOUNCE_MS = 50;

// Touchscreen coordinates (raw controller frame). `live` follows the finger;
// `press` is latched on the debounced press edge = where the tap landed.
// Compiled out where nothing reads them (HAS_TOUCH_ZONES).
#if HAS_TOUCH_ZONES
static bool    liveHasXY = false, pressHasXY = false;
static int16_t liveX = 0, liveY = 0, pressX = 0, pressY = 0;
static inline void noteLive(const TouchPoll& tp) {
  if (tp.hasXY) { liveX = tp.x; liveY = tp.y; liveHasXY = true; }
  else if (!tp.isDown) liveHasXY = false;
}
static inline void latchPress() { pressHasXY = liveHasXY; pressX = liveX; pressY = liveY; }
// Edge-managed backends can report the press before its first position.
static inline void latchLatePress(const TouchPoll& tp) {
  if (stableState && !pressHasXY && tp.hasXY && tp.ev == TouchEvent::None) latchPress();
}
#else
static inline void noteLive(const TouchPoll&) {}
static inline void latchPress() {}
static inline void latchLatePress(const TouchPoll&) {}
#endif

void sanitizeButtonPin() {
  // Only the GPIO-backed button types use buttonPin. Touchscreen talks over
  // a bus defined elsewhere and has no single pin to conflict.
  if (buttonType != BTN_PUSH && buttonType != BTN_TOUCH) return;
  if (buttonPin == 0) return;

  auto clash = [&](const char* what) {
    Serial.printf("Button: pin %u conflicts with %s, disabling\n",
                  (unsigned)buttonPin, what);
    buttonPin = 0;
  };

#if defined(BOARD_IS_DIY)
  // A pin carried over from another board's config could drive a DIY display
  // line, or one of the chip's flash / USB pins - see isDiyReservedPin().
  if (isDiyReservedPin(buttonPin)) { clash("a reserved DIY pin"); return; }
#endif
  if (activeBacklightPin() >= 0 && buttonPin == activeBacklightPin()) { clash("backlight"); return; }
#if defined(USE_AXS_TOUCH)
  if (buttonPin == AXS_TOUCH_SDA) { clash("AXS touch SDA"); return; }
  if (buttonPin == AXS_TOUCH_SCL) { clash("AXS touch SCL"); return; }
  if (buttonPin == AXS_TOUCH_INT) { clash("AXS touch INT"); return; }
#endif
#if defined(USE_ST77922_TOUCH)
  if (buttonPin == ST77922_TOUCH_SDA) { clash("ST77922 touch SDA"); return; }
  if (buttonPin == ST77922_TOUCH_SCL) { clash("ST77922 touch SCL"); return; }
  if (buttonPin == ST77922_TOUCH_INT) { clash("ST77922 touch INT"); return; }
  if (buttonPin == ST77922_TOUCH_RST) { clash("ST77922 touch RST"); return; }
#endif
#if defined(USE_FT6336)
  if (buttonPin == FT6336_SDA) { clash("FT6336 touch SDA"); return; }
  if (buttonPin == FT6336_SCL) { clash("FT6336 touch SCL"); return; }
#endif
#if defined(USE_FT5X06)
  #if defined(FT5X06_SDA)
  if (buttonPin == FT5X06_SDA) { clash("FT5X06 touch SDA"); return; }
  #endif
  #if defined(FT5X06_SCL)
  if (buttonPin == FT5X06_SCL) { clash("FT5X06 touch SCL"); return; }
  #endif
  #if defined(FT5X06_IRQ)
  if (buttonPin == FT5X06_IRQ) { clash("FT5X06 touch IRQ"); return; }
  #endif
#endif
#if defined(BOARD_IS_WS350)
  // Display SPI lines - driving any as a button GPIO disturbs the panel bus.
  // (Backlight 6 and I2C 7/8 are already covered above / by FT6336 checks.)
  if (buttonPin == 1) { clash("WS350 display MOSI"); return; }
  if (buttonPin == 2) { clash("WS350 display MISO"); return; }
  if (buttonPin == 3) { clash("WS350 display DC");   return; }
  if (buttonPin == 5) { clash("WS350 display SCLK"); return; }
#endif
#if defined(BOARD_IS_FNK0104S)
  // Display SPI + touch INT/RST (backlight 45 and touch I2C 15/16 are covered above).
  if (buttonPin == 10 || buttonPin == 11 || buttonPin == 12 ||
      buttonPin == 46) { clash("FNK0104S display SPI"); return; }
  if (buttonPin == 17 || buttonPin == 18) { clash("FNK0104S touch INT/RST"); return; }
  if (buttonPin == 1 || (buttonPin >= 4 && buttonPin <= 8)) { clash("FNK0104S ES8311 audio"); return; }
  if ((buttonPin >= 38 && buttonPin <= 41) || buttonPin == 47 ||
      buttonPin == 48) { clash("FNK0104S microSD"); return; }
#endif
#if defined(BOARD_IS_SC05X)
  // ST7789 8-bit 8080 parallel bus + control - driving any as a button GPIO
  // disturbs the panel. Backlight 47 and touch 8/9/48 are covered above.
  if (buttonPin == 1 || buttonPin == 2 || buttonPin == 7 ||
      buttonPin == 15 || buttonPin == 16 || buttonPin == 17 ||
      buttonPin == 18 || buttonPin == 40 || buttonPin == 41 ||
      buttonPin == 42) { clash("SC05_X LCD bus/control"); return; }
  if (buttonPin == 3)  { clash("SC05_X LCD reset"); return; }
  if (buttonPin == 38) { clash("SC05_X LCD_TE"); return; }
  if (buttonPin == 19 || buttonPin == 20) {
    clash("SC05_X native USB");
    return;
  }
  if (buttonPin >= 26 && buttonPin <= 37) {
    clash("SC05_X flash/PSRAM");
    return;
  }
  if (buttonPin == 4 || buttonPin == 5 || buttonPin == 6) {
    clash("SC05_X RS485");
    return;
  }
#endif
#if defined(BOARD_IS_SC01PLUS)
  // ST7796 8-bit 8080 parallel bus + control - driving any as a button GPIO
  // disturbs the panel. (Backlight 45 and touch SDA/SCL 6/5 are already covered
  // above / by FT6336 checks.)
  if (buttonPin == 0)  { clash("SC01PLUS LCD_RS/DC");  return; }
  if (buttonPin == 3 || buttonPin == 8 || buttonPin == 9 ||
      buttonPin == 15 || buttonPin == 16 || buttonPin == 17 ||
      buttonPin == 18 || buttonPin == 46) { clash("SC01PLUS LCD data bus"); return; }
  if (buttonPin == 47) { clash("SC01PLUS LCD_WR");     return; }
  if (buttonPin == 4)  { clash("SC01PLUS LCD/touch RST"); return; }
  if (buttonPin == 7)  { clash("SC01PLUS touch INT");  return; }
  if (buttonPin == 48) { clash("SC01PLUS LCD_TE");     return; }
#endif
#if defined(BOARD_IS_ES3N28P)
  // initButton() calls pinMode() on a configured physical-button pin, so a
  // stale/manual value pointing at a reserved peripheral must be rejected.
  // Same reserved set as the LED deny-list (led.cpp) and buzzer sanitizer.
  // (FT6336 SDA/SCL 16/15 and backlight 45 are already caught above.)
  {
    uint8_t p = buttonPin;
    bool reserved =
      (p == 10 || p == 11 || p == 12 || p == 13 || p == 46) ||  // display SPI
      (p == 1 || p == 4 || p == 5 || p == 6 || p == 7 || p == 8) ||  // audio + amp
      (p == 17 || p == 18) ||                                    // touch INT/RST
      (p == 9) ||                                                // battery ADC
      (p == 42) ||                                               // WS2812
      (p == 38 || p == 39 || p == 40 || p == 41 || p == 47 || p == 48) || // microSD
      (p == 19 || p == 20) ||                                    // USB CDC
      (p >= 26 && p <= 37);                                      // flash/PSRAM
    if (reserved) { clash("ES3N28P reserved peripheral"); return; }
  }
#endif
#if defined(BOARD_IS_WS200)
  // Same reserved set as the WS200 LED deny-list (led.cpp) and buzzer
  // sanitizer. initButton() calls pinMode() on the configured pin, so a
  // stale/manual value pointing at the flash/PSRAM bus must be rejected here
  // too. (CST816D SDA/SCL 48/47 and backlight 1 are already caught above.)
  {
    uint8_t p = buttonPin;
    bool reserved =
      (p == 38 || p == 39 || p == 40 || p == 42 || p == 45) ||  // display SPI
      (p == 5) ||                                                // battery ADC
      (p == 19 || p == 20) ||                                    // USB CDC
      (p >= 26 && p <= 37);                                      // flash/PSRAM
    if (reserved) { clash("WS200 reserved peripheral"); return; }
  }
#endif
#if defined(BOARD_IS_WS280)
  // Same reserved set as the WS280 LED deny-list (led.cpp) and buzzer
  // sanitizer. (CST328 SDA/SCL/IRQ/RST 1/3/4/2 and backlight 5 are already
  // caught above.)
  {
    uint8_t p = buttonPin;
    bool reserved =
      (p == 39 || p == 40 || p == 41 || p == 42 || p == 45) ||  // display SPI
      (p == 19 || p == 20) ||                                    // USB CDC
      (p >= 26 && p <= 37);                                      // flash/PSRAM
    if (reserved) { clash("WS280 reserved peripheral"); return; }
  }
#endif
#if defined(USE_CST816)
  if (buttonPin == CST816_SDA) { clash("CST816 touch SDA"); return; }
  if (buttonPin == CST816_SCL) { clash("CST816 touch SCL"); return; }
  #if defined(CST816_IRQ)
  if (buttonPin == CST816_IRQ) { clash("CST816 touch IRQ"); return; }
  #endif
  #if defined(CST816_RST)
  if (buttonPin == CST816_RST) { clash("CST816 touch RST"); return; }
  #endif
#endif
#if defined(USE_CST328)
  if (buttonPin == CST328_SDA) { clash("CST328 touch SDA"); return; }
  if (buttonPin == CST328_SCL) { clash("CST328 touch SCL"); return; }
  #if defined(CST328_IRQ)
  if (buttonPin == CST328_IRQ) { clash("CST328 touch IRQ"); return; }
  #endif
  #if defined(CST328_RST)
  if (buttonPin == CST328_RST) { clash("CST328 touch RST"); return; }
  #endif
#endif
#if defined(USE_GT911)
  if (buttonPin == GT911_SDA) { clash("GT911 touch SDA"); return; }
  if (buttonPin == GT911_SCL) { clash("GT911 touch SCL"); return; }
  if (buttonPin == GT911_INT) { clash("GT911 touch INT"); return; }
#endif
#if defined(USE_CST92XX)
  if (buttonPin == CST92XX_SDA) { clash("CST92xx touch SDA"); return; }
  if (buttonPin == CST92XX_SCL) { clash("CST92xx touch SCL"); return; }
  if (buttonPin == CST92XX_INT) { clash("CST92xx touch INT"); return; }
  if (buttonPin == CST92XX_RST) { clash("CST92xx touch RST"); return; }
#endif
#if defined(USE_CHSC6540)
  if (buttonPin == CHSC6540_SDA) { clash("CHSC6540 touch SDA"); return; }
  if (buttonPin == CHSC6540_SCL) { clash("CHSC6540 touch SCL"); return; }
#endif
#if defined(BOARD_IS_M5_STOPWATCH)
  {
    const uint8_t p = buttonPin;
    const bool reserved =
      (p == 1 || p == 2) ||                                   // onboard Key A / Key B
      (p == 12 || p == 13) ||                                 // PMIC IRQ / touch INT
      (p == 19 || p == 20) ||                                 // USB CDC
      (p >= 26 && p <= 37) ||                                 // flash/PSRAM
      (p >= 38 && p <= 42) || p == 45 || p == 46 ||           // QSPI display + TE
      (p == 47 || p == 48);                                   // internal I2C
    if (reserved) { clash("M5StopWatch onboard peripheral"); return; }
  }
#endif
#if defined(BOARD_IS_AMOLED175)
  {
    // QSPI display, I2S audio, microSD, USB and flash/PSRAM. The header's
    // free pins are 16/17/18 (+ UART 43/44).
    const uint8_t p = buttonPin;
    const bool reserved =
      (p >= 4 && p <= 7) || p == 12 || p == 38 || p == 39 ||  // QSPI display
      (p >= 1 && p <= 3) ||                                   // microSD
      (p >= 8 && p <= 10) || p == 42 || p == 45 || p == 46 || // ES8311/ES7210 I2S + PA
      (p == 19 || p == 20) ||                                 // USB CDC
      (p >= 26 && p <= 37);                                   // flash/PSRAM
    if (reserved) { clash("AMOLED175 onboard peripheral"); return; }
  }
#endif
#if PANEL_IS_MIPI_DSI
  if (dsiBoardPinReserved(buttonPin)) { clash("board peripheral"); return; }
#endif
#if defined(BOARD_IS_WS28C)
  {
    // ST7701 RGB bus + the octal-PSRAM/USB pins. LCD reset, LCD CS, touch
    // reset and the buzzer are expander bits, so they cannot clash here.
    const uint8_t p = buttonPin;
    const bool reserved =
      (p >= 1 && p <= 5) ||                      // SPI MOSI/SCLK, RGB D12/D0, battery ADC
      (p >= 8 && p <= 18) ||                     // RGB data + touch INT
      (p >= 38 && p <= 41) ||                    // RGB HSYNC/VSYNC/DE/PCLK
      (p == 45 || p == 46 || p == 47 || p == 48) ||  // RGB data
      (p == 19 || p == 20) ||                    // USB CDC
      (p >= 26 && p <= 37);                      // flash/PSRAM
    if (reserved) { clash("WS28C reserved peripheral"); return; }
  }
#endif
#if defined(BOARD_IS_VIEWE350) || defined(BOARD_IS_VIEWE_AMOLED175)
  if (!isBoardPinFree(buttonPin)) { clash("onboard peripheral"); return; }
#endif
#if defined(USE_XPT2046)
  if (buttonPin == TOUCH_CS)   { clash("XPT2046 CS");   return; }
  if (buttonPin == TOUCH_IRQ)  { clash("XPT2046 IRQ");  return; }
  if (buttonPin == TOUCH_MOSI) { clash("XPT2046 MOSI"); return; }
  if (buttonPin == TOUCH_MISO) { clash("XPT2046 MISO"); return; }
  if (buttonPin == TOUCH_CLK)  { clash("XPT2046 CLK");  return; }
#endif
  if (buzzerSettings.pin != 0 && buttonPin == buzzerSettings.pin) {
    clash("buzzer"); return;
  }
}

void initButton() {
  if (buttonType == BTN_DISABLED) return;
  sanitizeButtonPin();
  if (buttonType == BTN_TOUCHSCREEN) {
#if !HAS_UI_LVGL   // there the UI task owns the controller
    touchInit();  // bus/pins + first probe live in the selected backend
#endif
    return;
  }
  if (buttonPin == 0) return;
  if (buttonType == BTN_PUSH) {
    pinMode(buttonPin, INPUT_PULLUP);
  } else {  // BTN_TOUCH (TTP223)
    pinMode(buttonPin, INPUT);
  }
  lastRaw = false;
  stableState = false;
  lastChangeMs = 0;
  pressStartMs = 0;
}

bool wasButtonPressed() {
  if (buttonType == BTN_DISABLED) return false;

  bool raw = false;
  if (buttonType == BTN_TOUCHSCREEN) {
#if HAS_UI_LVGL
    const UiTouch ut = uiLvglCanvasTouch();
    TouchPoll tp = {ut == UiTouch::Unknown ? TouchEvent::Unavailable : TouchEvent::None, ut == UiTouch::Down};
    if (ut == UiTouch::Unknown) pressStartMs = 0;   // never let a silent controller complete a hold
#else
    TouchPoll tp = touchPoll();
#endif
    // A failed bus/read must NOT disturb debounce or hold state - it is not a
    // release (a genuinely held finger whose poll failed mid-hold stays held).
    if (tp.ev == TouchEvent::Unavailable) return false;
    noteLive(tp);
    latchLatePress(tp);
    // Edge-managed backends (AXS) resolve press/release from ISR activity
    // themselves; map the edge straight to hold state, bypassing the 50 ms
    // debounce. Level backends only ever report None, so they fall through
    // to the shared debouncer below.
    if (tp.ev == TouchEvent::Pressed) {
      stableState = true;
      pressStartMs = millis();
      latchPress();
      return true;
    }
    if (tp.ev == TouchEvent::Released) {
      stableState = false;
      pressStartMs = 0;
      return false;
    }
    // None: feed the raw finger-down level into the shared debouncer. (For an
    // edge-managed backend isDown mirrors its held state, so the debouncer
    // never sees a false->true edge it hasn't already reported as Pressed.)
    raw = tp.isDown;
  } else if (buttonType == BTN_PUSH) {
    if (buttonPin == 0) return false;
    raw = (digitalRead(buttonPin) == LOW);   // active LOW with pull-up
  } else {
    if (buttonPin == 0) return false;
    raw = (digitalRead(buttonPin) == HIGH);  // TTP223: active HIGH
  }

  // Debounce
  if (raw != lastRaw) {
    lastChangeMs = millis();
    lastRaw = raw;
  }
  if ((millis() - lastChangeMs) < DEBOUNCE_MS) return false;

  // Rising edge detection
  bool result = false;
  if (raw && !stableState) {
    result = true;
    pressStartMs = millis();
    if (buttonType == BTN_TOUCHSCREEN) latchPress();
  } else if (!raw && stableState) {
    pressStartMs = 0;
  }
  stableState = raw;

  return result;
}

bool isButtonHeld() {
  return stableState;
}

uint32_t buttonHoldDurationMs() {
  if (!stableState || pressStartMs == 0) return 0;
  return (uint32_t)(millis() - pressStartMs);
}

#if HAS_TOUCH_ZONES
bool buttonPressRaw(int16_t* x, int16_t* y) {
  if (buttonType != BTN_TOUCHSCREEN || !pressHasXY) return false;
  *x = pressX; *y = pressY;
  return true;
}

bool buttonStrokeRaw(int16_t* px, int16_t* py, int16_t* lx, int16_t* ly) {
  // live* keeps the last point after the finger lifts, so this works on release.
  if (buttonType != BTN_TOUCHSCREEN || !pressHasXY) return false;
  *px = pressX; *py = pressY; *lx = liveX; *ly = liveY;
  return true;
}

bool buttonTouchRaw(int16_t* x, int16_t* y) {
  if (buttonType != BTN_TOUCHSCREEN || !liveHasXY || !stableState) return false;
  *x = liveX; *y = liveY;
  return true;
}
#endif  // HAS_TOUCH_ZONES
