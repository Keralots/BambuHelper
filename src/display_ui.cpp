#include "core_compat.h"
#include "portal_auth.h"
#include "display_ui.h"
#include "display_gauges.h"
#include "display_split.h"
#include "display_card.h"
#include "display_anim.h"
#include "display_edge_glow.h"
#include "clock_mode.h"
#include "clock_pong.h"
#include "icons.h"
#include "config.h"
#include "layout.h"
#include "bambu_state.h"
#include "bambu_mqtt.h"
#include "settings.h"
#include "tasmota.h"
#include "fonts.h"
#include "battery.h"
#include "camera_client.h"
#include "thumb_fetch.h"
#include "hms_lookup.h"
#include "wifi_manager.h"
#include "touch_zones.h"
#include "button.h"
#include "ui_lvgl/ui_lvgl.h"
#include <WiFi.h>
#include <time.h>
#if PANEL_HAS_IO_EXPANDER
#include <Wire.h>     // SenseCAP: PCA9535PW IO expander / ws_lcd_350: TCA9554 LCD reset
#include "io_expander_tca9554.h"
#endif
#include <new>   // placement new for CYD panel variant selection

// Chamber Fan gauge default label: H2C/X2D feed it the exhaust fan (func 2),
// H3C its real chamber fan (func 10).
const char* chamberFanDefaultLabel(const BambuState& s) {
  const bool exhaust = (s.airductFuncs & (1u << 2)) && !(s.airductFuncs & (1u << 10));
  return exhaust ? "Exhaust" : "Chamber";
}

// --- AMS label formatters (honor gaugeLabels.amsBase override) --------------
// Centralized so every AMS draw site (grid, bars, sidebar captions, drying,
// split bands) renders the same custom base with a consistent suffix.
// The AMS base label is user-supplied UTF-8 (up to GAUGE_LABEL_LEN-1 bytes), so
// callers must pass a buffer large enough to hold "<base> HT N  (i/c)" without
// snprintf slicing a multi-byte char; utf8TrimPartial() is a final guard in
// case a caller's buffer is still tight.
void formatAmsNumberLabel(char* out, size_t len, uint8_t unitIndex) {
  snprintf(out, len, "%s %u", gaugeLabelOr(gaugeLabels.amsBase, "AMS"), unitIndex + 1);
  utf8TrimPartial(out);
}
void formatAmsLetterLabel(char* out, size_t len, uint8_t unitIndex) {
  snprintf(out, len, "%s %c", gaugeLabelOr(gaugeLabels.amsBase, "AMS"), 'A' + unitIndex);
  utf8TrimPartial(out);
}
bool formatAmsSplitLabel(char* out, size_t len, const AmsState& ams, uint8_t unitIndex) {
  if (!amsUnitIsSplit(ams, unitIndex)) return false;
  const AmsUnit& u = ams.units[unitIndex];
  const uint8_t n = u.trayCount ? u.trayCount : AMS_TRAYS_PER_UNIT;
  if (n == 1) snprintf(out, len, "%u", u.trayBase + 1);
  else        snprintf(out, len, "%u-%u", u.trayBase + 1, u.trayBase + n);
  return true;
}

#if HAS_TOUCH_ZONES
// AMS unit a gauge tile shows (humidity / temp / filament / bars), or -1.
int8_t amsUnitOfGauge(uint8_t gt) {
  if (gt >= GAUGE_AMS_HUM_1 && gt <= GAUGE_AMS_HUM_4)           return gt - GAUGE_AMS_HUM_1;
  if (gt >= GAUGE_AMS_TEMP_1 && gt <= GAUGE_AMS_TEMP_4)         return gt - GAUGE_AMS_TEMP_1;
  if (gt >= GAUGE_AMS_FILAMENT_1 && gt <= GAUGE_AMS_FILAMENT_4) return gt - GAUGE_AMS_FILAMENT_1;
  if (gt >= GAUGE_AMS_BARS_1 && gt <= GAUGE_AMS_BARS_4)         return gt - GAUGE_AMS_BARS_1;
  return -1;
}

// AMS gauge tile as a tap target. arg = gauge type (unique per tile).
static void touchZoneAmsGauge(uint8_t gt, int16_t cx, int16_t cy, int16_t r) {
  if (amsUnitOfGauge(gt) >= 0) touchZoneSet(TZ_AMS_GAUGE, gt, cx - r, cy - r, 2 * r, 2 * r);
}
#endif
void formatAmsDryName(char* out, size_t len, bool isHT, uint8_t displayNum,
                      uint8_t dryDisplayIdx, uint8_t dryCount) {
  const char* base = gaugeLabelOr(gaugeLabels.amsBase, "AMS");
  char pfx[GAUGE_LABEL_LEN + 4];
  if (isHT) snprintf(pfx, sizeof(pfx), "%s HT", base);
  else      strlcpy(pfx, base, sizeof(pfx));
  char num[8] = "";
  // Bus ids past the AMS 1-4 range (AMS 3H = 32) are not a count.
  if (isHT || displayNum <= AMS_TRAY_UNITS) snprintf(num, sizeof(num), " %u", displayNum);
  if (dryCount > 1)
    snprintf(out, len, "%s%s  (%u/%u)", pfx, num, dryDisplayIdx + 1, dryCount);
  else
    snprintf(out, len, "%s%s", pfx, num);
  utf8TrimPartial(out);
}

// --- Status badge wording / colour ------------------------------------------
// Every status surface used to open-code the same gcode-state ladder. Both
// overrides that sit on top of it are shared, so they live here once:
//
//   * an active error replaces the state word with ERR in the severity colour
//   * a cancel is not a fault - the printer reports FAILED plus a cancel-class
//     print_error, and saying CANCELED is the honest reading of that
//
// On boards without the HMS feature both collapse to constant false and the
// ladder is what is left.
const char* stateBadgeText(const BambuState& s) {
  if (errorBadgeActive(s))   return ERROR_BADGE_TEXT;
  if (printerWasCanceled(s)) return CANCELED_STATE_TEXT;
  return s.gcodeState;
}

// Writes the error / cancel colour and returns true when one applies. Surfaces
// with their own state ladder (the round rim line) call this first and keep
// their ladder for everything else.
static bool stateBadgeOverrideColor(const BambuState& s, uint16_t& out) {
  const ErrorBadge b = errorBadgeFor(s);
  if (b.active)              { out = errorSeverityColor(b.severity); return true; }
  if (printerWasCanceled(s)) { out = CLR_YELLOW; return true; }  // stop, not a fault
  return false;
}

uint16_t stateBadgeColor(const BambuState& s) {
  uint16_t override_;
  if (stateBadgeOverrideColor(s, override_)) return override_;
  // FINISH and IDLE are healthy states, so they take the same accent RUNNING
  // does. They used to fall through to the dim default, which left a "FINISH"
  // badge grey on the print screen (keepPrintScreen) while the very same state
  // painted green on the Ready and Finished screens.
  if (s.gcodeStateId == GCODE_RUNNING ||
      s.gcodeStateId == GCODE_FINISH  ||
      s.gcodeStateId == GCODE_IDLE)    return dispSettings.statusOkColor;
  if (s.gcodeStateId == GCODE_PAUSE)   return CLR_YELLOW;
  if (s.gcodeStateId == GCODE_FAILED)  return CLR_RED;
  if (s.gcodeStateId == GCODE_PREPARE) return CLR_BLUE;
  return CLR_TEXT_DIM;
}

// LovyanGFX board-specific configurations - the 12 LGFX device classes and the
// per-board `_tft_instance` - live in their own header to keep this file
// focused on UI logic. Included exactly once, here. See src/lgfx_boards.h.
#include "lgfx_boards.h"

// Global pointer + reference — accessed via `tft` throughout the codebase.
// For CYD, _tft_instance is backed by a union (see _tft_storage) that is
// populated with either the V2 or Classic panel in initDisplay(), so method
// calls via this reference/pointer dispatch to whichever variant was chosen.
lgfx::LovyanGFX* tft_ptr = &_tft_instance;
lgfx::LGFX_Device& displayDevice() { return _tft_instance; }
// `tft` is now a macro in display_ui.h — `#define tft (*tft_ptr)` — so
// every call site re-dereferences the pointer and picks up runtime
// retargeting to the JC3248W535 PSRAM sprite.

// Direct panel pointer for JC3248W535 sprite escape-hatch; nullptr on all
// other boards so the extern declaration in display_ui.h is always satisfied.
#if PANEL_REQUIRES_AXS_FRAME_SPRITE
FramePanel* g_axs_panel = _tft_instance.framePanel();
#else
FramePanel* g_axs_panel = nullptr;
#endif

#if PANEL_HAS_FRAME_SPRITE
// Full-frame PSRAM sprite. All BambuHelper draws are redirected here in
// initDisplay() (via tft_ptr), then flushed to the panel once per loop()
// tick via flushFrame(). Neither panel on this path can take arbitrary
// draws (see PANEL_HAS_FRAME_SPRITE in config.h), so a framebuffer-and-
// single-raster-flush is the only reliable render path.
static lgfx::LGFX_Sprite _frame_sprite(&_tft_instance);
#if PANEL_REQUIRES_AXS_FRAME_SPRITE
static const int16_t FRAME_W = 320, FRAME_H = 480;
#else
static const int16_t FRAME_W = LY_W, FRAME_H = LY_H;
#endif

// Dirty flag: start true so the very first flushFrame() pushes the cleared
// sprite + splash. Redraw sites call markFrameDirty() to request another
// push. A keepalive in flushFrame() also forces one push every
// FRAME_KEEPALIVE_MS as a safety net against missed dirty marks.
static bool g_frame_dirty = true;
static unsigned long g_last_flush_ms = 0;
static const unsigned long FRAME_KEEPALIVE_MS = 500;
#endif

void markFrameDirty() {
#if PANEL_HAS_FRAME_SPRITE
  g_frame_dirty = true;
#endif
}

void flushFrame() {
#if HAS_UI_LVGL
  Panel_Canvas& cv = _tft_instance.canvas();
  int16_t y0 = 1, y1 = 0;
  const bool rows = cv.dirtyRows(&y0, &y1);
  if (uiLvglLoopTick(cv.pixels(), y0, y1) && rows) cv.clearDirty();
#endif
#if PANEL_HAS_FRAME_SPRITE
  if (!_frame_sprite.getBuffer()) return;
  unsigned long now = millis();
  bool keepalive_due = (now - g_last_flush_ms) >= FRAME_KEEPALIVE_MS;
  if (!g_frame_dirty && !keepalive_due) return;
#if PANEL_REQUIRES_AXS_FRAME_SPRITE
  if (!g_axs_panel) return;
  g_axs_panel->pushRawPixels(
    static_cast<uint16_t*>(_frame_sprite.getBuffer()),
    320u * 480u);
#elif PANEL_CO5300_FRAME_SPRITE
  // A starved DMA heap leaves the frame dirty, so the next tick retries.
  if (!_tft_instance.pushFrame(_frame_sprite.getBuffer())) return;
#endif
  g_frame_dirty = false;
  g_last_flush_ms = now;
#endif
}

// Pass-through hook for any future board-level rotation constraints. All four
// rotations are supported on every current board; JC3248W535 applies rotation
// at the sprite level (panel MADCTL stays at 0) while CYD/ws_lcd_200 use real
// hardware MADCTL via LovyanGFX setRotation().
static uint8_t sanitizeRotation(uint8_t r) {
  return r;
}

// Use user-configured bg color instead of hardcoded CLR_BG
#undef  CLR_BG
#define CLR_BG  (dispSettings.bgColor)

static ScreenState currentScreen = SCREEN_SPLASH;
static ScreenState prevScreen = SCREEN_SPLASH;
static bool forceRedraw = true;
static unsigned long lastDisplayUpdate = 0;

// Previous state for smart redraw
static BambuState prevState;
static bool prevWaitingForDoor = false;
static unsigned long connectScreenStart = 0;

// Battery indicator cache: forces a bottom-bar redraw when the icon's visible
// state, percentage, or critical-blink phase changes. Without this, hot-plug
// or web-UI toggle wouldn't refresh the bar until the next forced redraw.
static bool    prevBatShown          = false;
static uint8_t prevBatPercent        = 0;
static bool    prevBatCriticalBlink  = false;
static inline void resetBatteryRedrawCache() {
  prevBatShown          = false;
  prevBatPercent        = 0;
  prevBatCriticalBlink  = false;
}
static bool    batteryStateChanged() {
  bool shown = dispSettings.showBatteryIndicator && Battery::isPresent();
  uint8_t pct = Battery::percent();
  bool blink = Battery::isCritical() ? ((millis() / 500) & 1) != 0 : false;
  bool changed = (shown != prevBatShown) ||
                 (shown && pct != prevBatPercent) ||
                 (shown && Battery::isCritical() && blink != prevBatCriticalBlink);
  prevBatShown          = shown;
  prevBatPercent        = pct;
  prevBatCriticalBlink  = blink;
  return changed;
}

// ---------------------------------------------------------------------------
//  Smooth gauge interpolation - values lerp toward MQTT actuals each frame
// ---------------------------------------------------------------------------
static float smoothNozzleTemp   = 0;
static float smoothNozzleTempN[2] = {0, 0};  // dual-nozzle fixed L/R gauges
static float smoothBedTemp      = 0;
static float smoothPartFan     = 0;
static float smoothAuxFan      = 0;
static float smoothAuxRightFan = 0;
static float smoothChamberFan  = 0;
static float smoothExhaustFan  = 0;
static float smoothChamberTemp = 0;
static float smoothHeatbreakFan= 0;
static bool  smoothInited      = false;

static bool gaugesAnimating = false;       // true while arcs are interpolating
static const unsigned long GAUGE_ANIM_MS = 80; // ~12 Hz during animation

// Per-frame easing factor (at 12Hz). Index by dispSettings.gaugeSmoothing:
// 0=Off(instant), 1=Slow(~2s), 2=Normal(~1s, default), 3=Fast(~0.4s).
static const float SMOOTH_ALPHAS[4] = { 1.0f, 0.05f, 0.09f, 0.18f };
static const float SNAP_THRESH  = 0.5f;   // snap when within 0.5 of target

static void smoothLerp(float& cur, float target) {
  uint8_t mode = dispSettings.gaugeSmoothing <= 3 ? dispSettings.gaugeSmoothing : 2;
  float diff = target - cur;
  if (fabsf(diff) < SNAP_THRESH) cur = target;
  else cur += diff * SMOOTH_ALPHAS[mode];
}

// One dot per configured printer, centered on cx; green = currently displayed
// slot. For two configured printers the output is pixel-identical to the old
// fixed cx-5 / cx+5 layout. Call sites keep their getActiveConnCount() > 1 guard.
static void drawPrinterDots(int cx, int cy) {
  uint8_t slots[MAX_ACTIVE_PRINTERS], n = 0;
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++)
    if (isPrinterConfigured(i)) slots[n++] = i;
  int x0 = cx - (n - 1) * LY_SC(5);
  for (uint8_t k = 0; k < n; k++) {
    // Active slot in the Status OK accent, the rest dark: the marker says
    // "this printer is the one on screen", so it belongs to the same accent
    // family as the badge it sits under rather than a fixed green.
    uint16_t clr = (slots[k] == rotState.displayIndex) ? dispSettings.statusOkColor
                                                       : CLR_TEXT_DARK;
    tft.fillCircle(x0 + k * LY_SC(10), cy, LY_SC(3), clr);
  }
}

// Returns true if any gauge is still animating
static bool tickGaugeSmooth(const BambuState& s, bool snap) {
  if (snap || !smoothInited) {
    smoothNozzleTemp   = s.nozzleTemp;
    smoothNozzleTempN[0] = s.nozzleTempN[0];
    smoothNozzleTempN[1] = s.nozzleTempN[1];
    smoothBedTemp      = s.bedTemp;
    smoothPartFan      = s.coolingFanPct;
    smoothAuxFan       = s.auxFanPct;
    smoothAuxRightFan  = s.auxFanRightPct;
    smoothChamberFan   = s.chamberFanPct;
    smoothExhaustFan   = s.exhaustFanPct;
    smoothChamberTemp  = s.chamberTemp;
    smoothHeatbreakFan = s.heatbreakFanPct;
    smoothInited = true;
    return false;
  }
  smoothLerp(smoothNozzleTemp,   s.nozzleTemp);
  smoothLerp(smoothNozzleTempN[0], s.nozzleTempN[0]);
  smoothLerp(smoothNozzleTempN[1], s.nozzleTempN[1]);
  smoothLerp(smoothBedTemp,      s.bedTemp);
  smoothLerp(smoothPartFan,      (float)s.coolingFanPct);
  smoothLerp(smoothAuxFan,       (float)s.auxFanPct);
  smoothLerp(smoothAuxRightFan,  (float)s.auxFanRightPct);
  smoothLerp(smoothChamberFan,   (float)s.chamberFanPct);
  smoothLerp(smoothExhaustFan,   (float)s.exhaustFanPct);
  smoothLerp(smoothChamberTemp,  s.chamberTemp);
  smoothLerp(smoothHeatbreakFan, (float)s.heatbreakFanPct);

  const float ANIM_EPS = 0.01f;
  return (fabsf(smoothNozzleTemp   - s.nozzleTemp)              > ANIM_EPS) ||
         (fabsf(smoothNozzleTempN[0] - s.nozzleTempN[0])        > ANIM_EPS) ||
         (fabsf(smoothNozzleTempN[1] - s.nozzleTempN[1])        > ANIM_EPS) ||
         (fabsf(smoothBedTemp      - s.bedTemp)                 > ANIM_EPS) ||
         (fabsf(smoothPartFan      - (float)s.coolingFanPct)    > ANIM_EPS) ||
         (fabsf(smoothAuxFan       - (float)s.auxFanPct)        > ANIM_EPS) ||
         (fabsf(smoothAuxRightFan  - (float)s.auxFanRightPct)   > ANIM_EPS) ||
         (fabsf(smoothChamberFan   - (float)s.chamberFanPct)    > ANIM_EPS) ||
         (fabsf(smoothExhaustFan   - (float)s.exhaustFanPct)    > ANIM_EPS) ||
         (fabsf(smoothChamberTemp  - s.chamberTemp)             > ANIM_EPS) ||
         (fabsf(smoothHeatbreakFan - (float)s.heatbreakFanPct)  > ANIM_EPS);
}

// ---------------------------------------------------------------------------
//  Backlight
// ---------------------------------------------------------------------------
static uint8_t lastAppliedBrightness = 0;

void setBacklight(uint8_t level) {
#if PANEL_BRIGHTNESS_DCS
  _tft_instance.setBrightness(level);   // AMOLED: DCS 0x51, no PWM pin
#else
  int8_t pin = activeBacklightPin();
  if (pin >= 0) analogWrite(pin, BACKLIGHT_ACTIVE_LOW ? 255 - level : level);
#endif
  lastAppliedBrightness = level;
}

static void applyPanelInversion() {
#if defined(BOARD_IS_DIY)
  // DIY class sets cfg.invert = DIY_INVERT; LovyanGFX's setInvert() XORs its
  // argument with cfg.invert, so pass the checkbox directly (checkbox off = the
  // DIY_INVERT baseline, on = flipped). Do NOT XOR DIY_INVERT again here.
  _tft_instance.invertDisplay(dispSettings.invertColors);
#elif defined(DISPLAY_CYD)
  _tft_instance.invertDisplay(dispSettings.invertColors);
#elif defined(BOARD_IS_SC05X) || defined(BOARD_IS_ES3N28P)
  // These panels set cfg.invert=true in LovyanGFX, so "false" is the native
  // corrected state and the user checkbox is an extra flip on top of that.
  _tft_instance.invertDisplay(dispSettings.invertColors);
#elif defined(DISPLAY_240x320) && defined(USE_ST7789_INVERT)
  // ST7789 panels with cfg.invert=false need INVON as the baseline.
  // tzt_2432 also lands here on purpose: it sets BOTH cfg.invert=true and
  // USE_ST7789_INVERT, so the double flip yields net INVOFF with the checkbox
  // unchecked - the state TZT units have shipped with since #88/#89. Moving it
  // to the branch above would silently invert fielded TZT displays.
  _tft_instance.invertDisplay(!dispSettings.invertColors);
#elif defined(USE_ST7789_INVERT)
  _tft_instance.invertDisplay(true);
#elif defined(DISPLAY_240x320)
  _tft_instance.invertDisplay(dispSettings.invertColors);
#endif
  // No ws_lcd_28c branch on purpose: its ST7701 vendor list never sends 0x21,
  // so the panel init is authoritative and this must stay a no-op. That only
  // holds because its env does not inherit s3_common's USE_ST7789_INVERT.
}

// ---------------------------------------------------------------------------
//  Active-canvas helpers (rotation-aware; needed before drawing)
// ---------------------------------------------------------------------------
#if defined(LAYOUT_HAS_LANDSCAPE)
// Forward declared here so non-CYD-specific drawers can call them.
static bool isLandscape() {
  return (dispSettings.rotation == 1 || dispSettings.rotation == 3);
}
static int16_t uiW() { return (int16_t)tft.width(); }
static int16_t uiH() { return (int16_t)tft.height(); }
// In landscape with 0..2 AMS units the bottom bar spans the full 320px and
// the AMS column ends higher (BOT_SHORT). With 3-4 AMS units the bottom bar
// is limited to 240px so AMS can extend further down (BOT_FULL).
static bool landBottomBarFullWidth(uint8_t units) {
  return units <= 2;
}
#else
static inline bool isLandscape() { return false; }
static inline int16_t uiW() { return SCREEN_W; }
static inline int16_t uiH() { return SCREEN_H; }
static inline bool landBottomBarFullWidth(uint8_t) { return true; }
#endif

// Split (dual-printer) screen is offered on profiles that define
// LAYOUT_HAS_SPLIT. Portrait gives stacked top/bottom bands; layouts that also
// define LAYOUT_HAS_SPLIT_LANDSCAPE add a side-by-side left/right variant, so
// the split survives a landscape rotation there. Layouts without the landscape
// variant keep the portrait-only restriction. Compiled-out boards (e.g. 480x480
// SenseCAP) return false so the feature stays inert.
bool displaySupportsSplit() {
#if defined(LAYOUT_HAS_SPLIT) && defined(LAYOUT_HAS_SPLIT_LANDSCAPE)
  return true;
#elif defined(LAYOUT_HAS_SPLIT)
  return !isLandscape();
#else
  return false;
#endif
}

bool isDisplayForceRedraw() { return forceRedraw; }

// ---------------------------------------------------------------------------
//  Init
// ---------------------------------------------------------------------------
void initDisplay() {

#if defined(BOARD_IS_M5_STOPWATCH)
  // M5Stack StopWatch power & reset sequence (matches M5GFX stopwatch_power_on):
  //   - M5PM1  @0x6E on internal I2C (SDA=47, SCL=48, 100 kHz): keep awake,
  //     disable watchdog, enable power rails.
  //   - M5IOE1 @0x4F on the same bus (boots up to ~700 ms after cold start):
  //     keep awake, enable AMOLED 3V3_L3B rail (IO8), pulse TP_RST (IO4) and
  //     OLED_RST (IO5), leave USB mux (IO1) untouched, keep SPK_EN (IO10) off.
  {
    constexpr uint8_t PM1_ADDR  = 0x6E;
    constexpr uint8_t IOE1_ADDR = 0x4F;

    auto i2cWrite8 = [](uint8_t addr, uint8_t reg, uint8_t val) -> bool {
      for (int attempt = 0; attempt < 3; attempt++) {
        Wire.beginTransmission(addr);
        Wire.write(reg);
        Wire.write(val);
        if (Wire.endTransmission(true) == 0) return true;
        delay(2);
      }
      return false;
    };
    auto i2cRead8 = [](uint8_t addr, uint8_t reg, uint8_t& val) -> bool {
      for (int attempt = 0; attempt < 3; attempt++) {
        Wire.beginTransmission(addr);
        Wire.write(reg);
        if (Wire.endTransmission(false) == 0 &&
            Wire.requestFrom(addr, (uint8_t)1) == 1) {
          val = Wire.read();
          return true;
        }
        delay(2);
      }
      return false;
    };
    auto i2cBitOn = [&](uint8_t addr, uint8_t reg, uint8_t mask) -> bool {
      uint8_t v = 0;
      return i2cRead8(addr, reg, v) && i2cWrite8(addr, reg, (uint8_t)(v | mask));
    };
    auto i2cBitOff = [&](uint8_t addr, uint8_t reg, uint8_t mask) -> bool {
      uint8_t v = 0;
      return i2cRead8(addr, reg, v) && i2cWrite8(addr, reg, (uint8_t)(v & ~mask));
    };

    Wire.begin(STOPWATCH_I2C_SDA, STOPWATCH_I2C_SCL);
    Wire.setClock(100000);

    bool pmOk = i2cWrite8(PM1_ADDR, 0x09, 0x00) &&
                i2cWrite8(PM1_ADDR, 0x0A, 0x00) &&
                i2cBitOn(PM1_ADDR, 0x06, 0x17);
    Serial.printf("StopWatch: M5PM1 init %s\n", pmOk ? "OK" : "FAILED");

    pinMode(39, OUTPUT);
    digitalWrite(39, HIGH);  // OLED_CS deselected while powering up
    pinMode(38, INPUT_PULLUP);  // OLED_TE

    uint32_t t0 = millis();
    bool ioeReady = false;
    while (millis() - t0 < 2000) {
      Wire.beginTransmission(IOE1_ADDR);
      if (Wire.endTransmission(true) == 0) { ioeReady = true; break; }
      delay(5);
    }
    Serial.printf("StopWatch: M5IOE1 %s (%lums)\n",
                  ioeReady ? "ready" : "TIMEOUT",
                  (unsigned long)(millis() - t0));

    if (ioeReady) {
      i2cWrite8(IOE1_ADDR, 0x23, 0x00);      // REG_I2C_CFG: disable sleep
      i2cBitOff(IOE1_ADDR, 0x13, 0x9C);      // IO3/4/5/8 push-pull
      i2cBitOn(IOE1_ADDR,  0x03, 0x9C);      // IO3/4/5/8 output
      i2cBitOn(IOE1_ADDR,  0x05, 0x98);      // IO8(L3B_EN)+IO5(OLED_RST)+IO4(TP_RST) HIGH
      delay(10);
      i2cBitOff(IOE1_ADDR, 0x05, 0x18);      // assert OLED_RST + TP_RST LOW
      delay(8);
      i2cBitOn(IOE1_ADDR,  0x05, 0x18);      // release OLED_RST + TP_RST HIGH
      delay(50);                             // allow panel + touch IC to settle
      i2cBitOff(IOE1_ADDR, 0x14, 0x02);      // IO10(SPK_EN) push-pull
      i2cBitOn(IOE1_ADDR,  0x04, 0x02);      // IO10 output
      i2cBitOff(IOE1_ADDR, 0x06, 0x02);      // IO10 LOW (amp off)
    }
  }
#endif
#if defined(BOARD_IS_WS28C)
  // LCD reset, LCD CS and the touch reset all hang off a TCA9554 @0x20 whose
  // output register is written as a whole byte - so everything goes through
  // the shared shadow in io_expander_tca9554.cpp, never a raw write.
  {
    ioExpanderBegin(WS28C_EXP_ADDR, WS28C_I2C_SDA, WS28C_I2C_SCL, 400000,
                    WS28C_EXP_IDLE);

    // GT911 samples INT while reset is released to choose its I2C address:
    // low = 0x5D, high = 0x14. This MUST happen here and not in touchInit(),
    // which runs ~2 s later from handleSplashPhase() - by then the reset is
    // long over and the address is already latched.
    pinMode(GT911_INT, OUTPUT);
    digitalWrite(GT911_INT, LOW);
    ioExpanderSet(WS28C_EXP_TP_RST, false);
    delay(10);
    ioExpanderSet(WS28C_EXP_TP_RST, true);
    delay(200);                       // GT911 boot, INT held low throughout
    digitalWrite(GT911_INT, HIGH);
    pinMode(GT911_INT, INPUT);

    // ST7701 reset, then hold CS low across the SPI init commands. The panel
    // class sets pin_cs = -1, so LovyanGFX never touches CS itself.
    ioExpanderSet(WS28C_EXP_LCD_RST, false);
    delay(10);
    ioExpanderSet(WS28C_EXP_LCD_RST, true);
    delay(120);
    ioExpanderSet(WS28C_EXP_LCD_CS, false);
    delay(1);
  }
#endif
#if defined(BOARD_IS_WS350)
  // The ST7796 reset line is not on a GPIO - it is driven by the TCA9554 I2C
  // IO expander (@0x20, expander P1). Bring up the shared I2C bus (also used
  // by the FT6336 touch controller) and pulse reset before tft.init(), exactly
  // as the Waveshare demo's lcd_reset() does. The panel class sets pin_rst=-1
  // so LovyanGFX never tries to toggle a (nonexistent) reset GPIO itself.
  {
    const uint8_t  TCA_ADDR    = 0x20;
    const uint8_t  TCA_RST_BIT = 1;       // expander P1 = LCD reset
    const uint8_t  TCA_REG_OUT = 0x01;    // TCA9554 Output Port register
    const uint8_t  TCA_REG_CFG = 0x03;    // TCA9554 Configuration register (1=in, 0=out)
    Wire.begin(8 /*SDA*/, 7 /*SCL*/);
    Wire.setClock(400000);
    auto tcaWrite = [&](uint8_t reg, uint8_t val) {
      Wire.beginTransmission(TCA_ADDR);
      Wire.write(reg);
      Wire.write(val);
      Wire.endTransmission();
    };
    // Drive only P1 as an output; leave every other expander pin as an input
    // (high-Z), matching the demo which only touches P1.
    tcaWrite(TCA_REG_CFG, (uint8_t)~(1 << TCA_RST_BIT));
    tcaWrite(TCA_REG_OUT, (1 << TCA_RST_BIT));   // high
    delay(10);
    tcaWrite(TCA_REG_OUT, 0);                    // low
    delay(10);
    tcaWrite(TCA_REG_OUT, (1 << TCA_RST_BIT));   // high
    delay(200);                                  // ST7796 settle after reset
  }
#endif
#if defined(BOARD_IS_SENSECAP)
  // Initialize PCA9535PW I2C IO expander before display init.
  // The SenseCAP Indicator routes display CS and RESET through this expander
  // since they can't be connected directly to ESP32-S3 GPIOs.
  Wire.begin(PCA9535_I2C_SDA, PCA9535_I2C_SCL, 400000);

  // Configure expander pins: P04 (DISP_CS), P05 (DISP_RST), P07 (TOUCH_RST) as outputs
  // P06 (TOUCH_INT) stays as input. Write 0xBF to config register (bit 6 = 1 = input)
  // PCA9535 register map: 0x06=Configuration Port 0, 0x02=Output Port 0
  Wire.beginTransmission(PCA9535_ADDR);
  Wire.write(0x06);  // Configuration register (port 0)
  Wire.write(0x40);  // P06=input, rest=output
  Wire.endTransmission();

  // Start with CS HIGH (deselected), RST HIGH (not in reset), TOUCH_RST HIGH
  Wire.beginTransmission(PCA9535_ADDR);
  Wire.write(0x02);  // Output register (port 0)
  Wire.write((1 << PCA9535_PIN_DISP_CS) | (1 << PCA9535_PIN_DISP_RST) | (1 << PCA9535_PIN_TOUCH_RST));
  Wire.endTransmission();
  delay(10);

  // Hardware reset: pull RST LOW for 10ms then HIGH
  Wire.beginTransmission(PCA9535_ADDR);
  Wire.write(0x02);  // Output register (port 0)
  Wire.write((1 << PCA9535_PIN_DISP_CS) | (1 << PCA9535_PIN_TOUCH_RST));  // RST LOW
  Wire.endTransmission();
  delay(10);
  Wire.beginTransmission(PCA9535_ADDR);
  Wire.write(0x02);  // Output register (port 0)
  Wire.write((1 << PCA9535_PIN_DISP_CS) | (1 << PCA9535_PIN_DISP_RST) | (1 << PCA9535_PIN_TOUCH_RST));  // RST HIGH
  Wire.endTransmission();
  delay(120);  // ST7701S needs time after reset

  // Pull CS LOW for SPI init commands. LovyanGFX uses IO_EXPANDER-aware GPIO
  // for pin_cs=(4|IO_EXPANDER) when USE_ARDUINO_HAL_GPIO is defined.
  Wire.beginTransmission(PCA9535_ADDR);
  Wire.write(0x02);  // Output register (port 0)
  Wire.write((0 << PCA9535_PIN_DISP_CS) | (1 << PCA9535_PIN_DISP_RST) | (1 << PCA9535_PIN_TOUCH_RST));  // CS LOW
  Wire.endTransmission();
  delay(1);
#else
  Serial.println("Display: pre-init delay...");
  delay(500);
#endif
#if defined(DISPLAY_CYD)
  // Pick CYD panel variant based on loaded settings. Default static-init
  // already constructed V2; swap to Classic if user selected it.
  if (dispSettings.cydPanelClassic) {
    _tft_storage.v2.~LGFX_CYD_V2();
    new (&_tft_storage.classic) LGFX_CYD_Classic();
    Serial.println("Display: CYD panel variant = Classic (Panel_ILI9341)");
  } else {
    Serial.println("Display: CYD panel variant = V2 (Panel_ILI9341_2)");
  }
  // _tft_instance reference + tft_ptr already point at the same storage.
#endif
  Serial.println("Display: calling _tft_instance.init()...");
#if HAS_UI_LVGL
  if (!_tft_instance.init()) {
    // Without its canvas nothing can draw; a restart beats a write through null rows.
    Serial.println("Display: no PSRAM for the canvas, restarting");
    delay(5000);
    compatRestart();
  }
  if (!uiLvglBegin()) Serial.println("Display: LVGL frontend did not start");
#else
  _tft_instance.init();  // LovyanGFX configures SPI from the board class above
#endif
  applyPanelInversion();
#if defined(BOARD_IS_WS28C)
  ioExpanderSet(WS28C_EXP_LCD_CS, true);   // init commands done
#endif
#if defined(BOARD_IS_SENSECAP)
  // ST7701S IPS inversion already handled by default Panel_ST7701 init (0x21 command).
  // Release SPI CS HIGH now that init commands are done
  Wire.beginTransmission(PCA9535_ADDR);
  Wire.write(0x02);  // Output register (port 0)
  Wire.write((1 << PCA9535_PIN_DISP_CS) | (1 << PCA9535_PIN_DISP_RST) | (1 << PCA9535_PIN_TOUCH_RST));  // CS HIGH
  Wire.endTransmission();
#endif
  Serial.println("Display: tft.init() done");
#if defined(DISPLAY_240x320)
  // Clear entire GRAM at rotation 0 first (guarantees all 240x320 pixels
  // are addressed). Without this, rotations 1/3 leave 80px of uninitialized
  // VRAM visible as garbage noise on the extra screen edge.
  tft.setRotation(0);
  tft.fillScreen(TFT_BLACK);
#endif
#if PANEL_HAS_FRAME_SPRITE
  // Panel MADCTL stays at 0 forever — RASET-skip + LSB-first byte-order
  // invariants in pushRawPixels depend on native orientation (and the CO5300
  // pushFrame streams native rows). User-facing rotation is applied to the
  // PSRAM sprite after tft_ptr is redirected.
  tft.setRotation(0);
#else
  tft.setRotation(dispSettings.rotation);
#endif
  applyPanelInversion();
  Serial.println("Display: setRotation done");
  tft.fillScreen(CLR_BG);
  Serial.println("Display: fillScreen done");

#if PANEL_HAS_FRAME_SPRITE
  // Allocate the native-size 16bpp PSRAM sprite (JC 320x480 = 300 KB, AMOLED
  // 466x466 = 424 KB) and redirect tft_ptr so all subsequent draws (splash,
  // UI, refreshes) render into the sprite buffer. The panel cannot take
  // arbitrary draws — instead we flush the whole sprite to the panel once per
  // loop tick via flushFrame().
  _frame_sprite.setPsram(true);
  _frame_sprite.setColorDepth(16);
  if (_frame_sprite.createSprite(FRAME_W, FRAME_H)) {
    _frame_sprite.setTextDatum(MC_DATUM);  // match the tft defaults used below
    tft_ptr = &_frame_sprite;
    Serial.printf("Display: frame sprite %dx%d allocated in PSRAM, free=%u\n",
                  FRAME_W, FRAME_H,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    tft.setRotation(sanitizeRotation(dispSettings.rotation));
    tft.fillScreen(CLR_BG);
    flushFrame();  // push cleared sprite so panel shows CLR_BG during splash
  } else {
    Serial.println("Display: frame sprite alloc FAILED — will draw direct to panel (expect artifacts)");
  }
#endif


#if defined(TOUCH_CS) && !defined(USE_XPT2046)
  // LovyanGFX touch calibration
  uint16_t calData[8] = {0, 0, 0, 65535, 0, 65535, 65535, 65535};
  displayDevice().setTouchCalibrate(calData);
  Serial.println("Display: touch calibration set");
#endif

#if PANEL_BRIGHTNESS_DCS
  setBacklight(200);
#else
  if (activeBacklightPin() >= 0) {
    pinMode(activeBacklightPin(), OUTPUT);
    setBacklight(200);
  }
#endif

  memset(&prevState, 0, sizeof(prevState));
  resetBatteryRedrawCache();

#if !HAS_UI_LVGL
  // Splash screen — center on actual canvas (rotation-aware for 240x320)
  {
    const int16_t sw = uiW();
    const int16_t sh = uiH();
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(CLR_GREEN, CLR_BG);
    setFont(tft, LY_F_LARGE);
    tft.drawString("BambuHelper", sw / 2, sh / 2 + LY_SPLASH_TITLE_DY);
    setFont(tft, LY_F_BODY);
    tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
    tft.drawString("Printer Monitor", sw / 2, sh / 2 + LY_SPLASH_SUB_DY);
    setFont(tft, LY_F_SMALL);
    tft.drawString(FW_VERSION, sw / 2, sh / 2 + LY_SPLASH_VER_DY);
  }
#endif
}

// Repaint helper: the clock and the pong screensaver each keep a private
// digit/frame cache and deliberately ignore forceRedraw. So any site that
// fillScreen()s the panel while the clock is on screen must also drop that
// cache, or the clock paints blank until its next digit/colon roll. Centralized
// here so every screen-clear path stays correct without copy-pasting the
// SCREEN_CLOCK block (and so a future clear site can't forget it).
static void resetActiveClockCache() {
  if (currentScreen != SCREEN_CLOCK) return;
#if DISPLAY_IS_ROUND
  // Round never renders pong (rectangular walls don't fit the circle) and
  // always draws the watch-face clock, so drop that cache regardless of the
  // pongClock setting or the real clock repaints blank after a screen clear.
  resetClock();
#else
  if (dispSettings.pongClock) resetPongClock();
  else resetClock();
#endif
}

void applyDisplaySettings() {
#if defined(DISPLAY_240x320)
  // Pre-clear entire GRAM at rotation 0 to prevent garbage on edges
  tft.setRotation(0);
  tft.fillScreen(TFT_BLACK);
#endif
#if PANEL_REQUIRES_AXS_FRAME_SPRITE
  // Sprite path: panel MADCTL stays at 0, but the 320x480 PSRAM sprite has
  // stale pixels at the "extra" edge when flipping between portrait and
  // landscape. Wipe the whole sprite at the current rotation before applying
  // the new one so no garbage survives the flip.
  tft.fillScreen(TFT_BLACK);
  markFrameDirty();
#endif
  tft.setRotation(sanitizeRotation(dispSettings.rotation));
  applyPanelInversion();
  tft.fillScreen(dispSettings.bgColor);
  markFrameDirty();
  forceRedraw = true;
  lastDisplayUpdate = 0;  // bypass throttle so redraw is immediate after fillScreen
  // Reset clock/pong so they redraw fully after fillScreen cleared everything
  resetActiveClockCache();
}

void triggerDisplayTransition() {
  // Clear previous state so everything redraws for the new printer
  memset(&prevState, 0, sizeof(prevState));
  resetBatteryRedrawCache();
  smoothInited = false;  // snap gauges to new printer's values
  resetGaugeTextCache();
  tft.fillScreen(dispSettings.bgColor);
  markFrameDirty();
  forceRedraw = true;
#if HAS_TOUCH_ZONES
  touchZonesClear();   // also called mid-frame (Cards -> classic), past the usual clear
#endif
  // If the clock is on screen (e.g. a non-displayed printer hit its FINISH edge
  // while idle), the fillScreen above wiped it; reset its private cache so it
  // repaints whole instead of leaving a single stale digit on a blank screen.
  resetActiveClockCache();
}

// Card print-screen style (HAS_CARD_SKIN). cardShownLast: the previous display
// tick rendered Card, so the top LED bar / shimmer stay off and a renderer
// coming back to its classic layout repaints from scratch.
static bool cardShownLast = false;
static bool cardShownNow  = false;

bool cardOnScreen() { return cardShownLast; }

static bool tryCard(bool (*draw)(PrinterSlot&, bool), PrinterSlot& p) {
  if (cardSkinActive() && draw(p, forceRedraw || !cardShownLast)) {
    cardShownNow = true;
    gaugesAnimating = false;
    return true;
  }
  if (cardShownLast) {
    cardShownLast = false;
    triggerDisplayTransition();   // classic screen repaints whole this tick
  }
  return false;
}

// Clock on demand (#213): lit like a live screen. Cleared when the clock goes.
static bool clockFullBright = false;

void setScreenState(ScreenState state) {
  if (state != SCREEN_CLOCK) clockFullBright = false;
  currentScreen = state;
}

void setClockFullBright(bool on) {
  if (clockFullBright == on) return;
  clockFullBright = on;
  if (currentScreen == SCREEN_CLOCK) setBacklight(getEffectiveBrightness());
}

ScreenState getScreenState() {
  return currentScreen;
}

// ---------------------------------------------------------------------------
//  Nozzle label helper (dual nozzle H2D/H2C)
// ---------------------------------------------------------------------------
// Nozzle label honoring custom overrides. side: 'R', 'L', or 0 (single/combined).
// Per-side override wins; else the combined "Nozzle" override (or default) plus
// the R/L suffix. Returns a static buffer (synchronous draw, one label at a time).
const char* nozzleSideLabel(char side) {
  static char buf[GAUGE_LABEL_LEN + 4];
  const char* base = gaugeLabelOr(gaugeLabels.nozzle, "Nozzle");
  if (side == 'R') {
    if (gaugeLabels.nozzleRight[0]) { strlcpy(buf, gaugeLabels.nozzleRight, sizeof(buf)); return buf; }
    snprintf(buf, sizeof(buf), "%s R", base); return buf;
  }
  if (side == 'L') {
    if (gaugeLabels.nozzleLeft[0]) { strlcpy(buf, gaugeLabels.nozzleLeft, sizeof(buf)); return buf; }
    snprintf(buf, sizeof(buf), "%s L", base); return buf;
  }
  strlcpy(buf, base, sizeof(buf));
  return buf;
}

const char* nozzleLabel(const BambuState& s) {
  if (!s.dualNozzle) return nozzleSideLabel(0);
  return nozzleSideLabel(s.activeNozzle == 0 ? 'R' : 'L');
}

// ---------------------------------------------------------------------------
//  Speed level name helper
// ---------------------------------------------------------------------------
static const char* speedLevelName(uint8_t level) {
  switch (level) {
    case 1: return "Silent";
    case 2: return "Std";
    case 3: return "Sport";
    case 4: return "Ludicr";
    default: return "---";
  }
}

uint16_t speedLevelColor(uint8_t level) {
  switch (level) {
    case 1: return CLR_BLUE;
    case 2: return CLR_GREEN;
    case 3: return CLR_ORANGE;
    case 4: return CLR_RED;
    default: return CLR_TEXT_DIM;
  }
}

// Why the last connect failed, "" when it did not (see diagnoseStaFailure).
void wifiFailText(char* hint, size_t n) {
  hint[0] = '\0';
  const WifiFailInfo& fail = getWifiFailInfo();
  switch (fail.kind) {
    case WIFI_FAIL_NOT_FOUND:     strlcpy(hint, "WiFi not found", n); break;
    case WIFI_FAIL_NAME_MISMATCH: strlcpy(hint, "WiFi name mismatch", n); break;
    case WIFI_FAIL_WEAK:          snprintf(hint, n, "Weak WiFi %d dBm", fail.rssi); break;
    case WIFI_FAIL_PASS_SHORT:    strlcpy(hint, "Password too short", n); break;
    case WIFI_FAIL_BAD_PASS:      strlcpy(hint, "Wrong password?", n); break;
    case WIFI_FAIL_ENTERPRISE:    strlcpy(hint, "Unsupported WiFi", n); break;
    case WIFI_FAIL_NO_IP:         strlcpy(hint, "No IP from router", n); break;
    case WIFI_FAIL_OTHER:
      if (fail.reason) snprintf(hint, n, "WiFi failed (%u)", fail.reason);
      else strlcpy(hint, "WiFi failed", n);
      break;
    default: break;
  }
}

// ---------------------------------------------------------------------------
//  Screen: AP Mode
// ---------------------------------------------------------------------------
static void drawAPMode() {
  // Called only when forceRedraw is set by the switch gate; any paint below
  // is a real change.
  markFrameDirty();
  const int16_t cx = uiW() / 2;
  tft.setTextDatum(MC_DATUM);

#if defined(LAYOUT_HAS_LANDSCAPE)
  const bool apLand   = isLandscape();
  const int16_t apTitleY    = apLand ? LY_LAND_AP_TITLE_Y    : LY_AP_TITLE_Y;
  const int16_t apSsidLblY  = apLand ? LY_LAND_AP_SSID_LBL_Y : LY_AP_SSID_LBL_Y;
  const int16_t apSsidY     = apLand ? LY_LAND_AP_SSID_Y     : LY_AP_SSID_Y;
  const int16_t apPassLblY  = apLand ? LY_LAND_AP_PASS_LBL_Y : LY_AP_PASS_LBL_Y;
  const int16_t apPassY     = apLand ? LY_LAND_AP_PASS_Y     : LY_AP_PASS_Y;
  const int16_t apOpenY     = apLand ? LY_LAND_AP_OPEN_Y     : LY_AP_OPEN_Y;
  const int16_t apIpY       = apLand ? LY_LAND_AP_IP_Y       : LY_AP_IP_Y;
#else
  const int16_t apTitleY    = LY_AP_TITLE_Y;
  const int16_t apSsidLblY  = LY_AP_SSID_LBL_Y;
  const int16_t apSsidY     = LY_AP_SSID_Y;
  const int16_t apPassLblY  = LY_AP_PASS_LBL_Y;
  const int16_t apPassY     = LY_AP_PASS_Y;
  const int16_t apOpenY     = LY_AP_OPEN_Y;
  const int16_t apIpY       = LY_AP_IP_Y;
#endif

  // Title - or, after a failed connect, why it failed (see diagnoseStaFailure)
  char hint[32];
  wifiFailText(hint, sizeof(hint));
  if (hint[0]) {
#if DISPLAY_IS_ROUND
    const int16_t hintMaxW = LY_SC(170);   // rim-safe chord at the title row
#else
    const int16_t hintMaxW = uiW() - 12;
#endif
    char clipped[40];
    tft.setTextColor(CLR_RED, CLR_BG);
    setFont(tft, LY_F_BODY);
    tft.drawString(ellipsizeToWidth(tft, hint, hintMaxW, clipped, sizeof(clipped)),
                   cx, apTitleY);
  } else {
    tft.setTextColor(CLR_GREEN, CLR_BG);
    setFont(tft, LY_F_LARGE);
    tft.drawString("WiFi Setup", cx, apTitleY);
  }

  // Instructions
  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT, CLR_BG);
  tft.drawString("Connect to WiFi:", cx, apSsidLblY);

  // AP SSID
  tft.setTextColor(CLR_CYAN, CLR_BG);
  setFont(tft, LY_F_LARGE);
  char ssid[32];
  uint32_t mac = (uint32_t)(ESP.getEfuseMac() & 0xFFFF);
  snprintf(ssid, sizeof(ssid), "%s%04X", WIFI_AP_PREFIX, mac);
  tft.drawString(ssid, cx, apSsidY);

  // Password
  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  tft.drawString("Password:", cx, apPassLblY);
  tft.setTextColor(CLR_TEXT, CLR_BG);
  tft.drawString(WIFI_AP_PASSWORD, cx, apPassY);

  // IP
  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  tft.drawString("Then open:", cx, apOpenY);
  tft.setTextColor(CLR_ORANGE, CLR_BG);
  setFont(tft, LY_F_LARGE);
  tft.drawString("192.168.4.1", cx, apIpY);
}

// ---------------------------------------------------------------------------
//  Screen: Connecting WiFi
// ---------------------------------------------------------------------------
static void drawConnectingWiFi() {
  // Always animates (dots + slide bar) — mark dirty every frame.
  markFrameDirty();
  const int16_t sw = uiW();
  const int16_t sh = uiH();
  const int16_t cx = sw / 2;
  const int16_t cy = sh / 2;
  tft.setTextDatum(MC_DATUM);

  // Title
  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT, CLR_BG);
  tft.drawString("Connecting to WiFi", cx, cy - LY_SC(20));

  int16_t tw = tft.textWidth("Connecting to WiFi");
  drawAnimDots(tft, cx + tw / 2, cy - LY_SC(26), CLR_TEXT);

  // Slide bar
  const int16_t barW = LY_SC(180);
  const int16_t barH = LY_SC(8);
  drawSlideBar(tft, (sw - barW) / 2, cy + LY_SC(4),
               barW, barH, CLR_BLUE, CLR_TRACK);
}

// ---------------------------------------------------------------------------
//  Screen: WiFi Connected (show IP)
// ---------------------------------------------------------------------------
static void drawWiFiConnected() {
  if (!forceRedraw) return;
  markFrameDirty();

  const int16_t sw = uiW();
  const int16_t midX = sw / 2;
  const int16_t midY = uiH() / 2;
  tft.setTextDatum(MC_DATUM);

  // Checkmark circle with tick
  int cx = midX;
  int cy = midY - LY_SC(40);
  tft.fillCircle(cx, cy, LY_SC(25), CLR_GREEN);
  // Tick stroke stays 3 physical px on every profile (raster width, not
  // layout), so only the leg coordinates scale.
  for (int i = -1; i <= 1; i++) {
    tft.drawLine(cx - LY_SC(12), cy + i,
                 cx - LY_SC(4),  cy + LY_SC(8) + i, CLR_BG);  // short leg
    tft.drawLine(cx - LY_SC(4),  cy + LY_SC(8) + i,
                 cx + LY_SC(12), cy - LY_SC(6) + i, CLR_BG);  // long leg
  }

  tft.setTextColor(CLR_GREEN, CLR_BG);
  setFont(tft, LY_F_LARGE);
  tft.drawString("WiFi Connected", midX, midY + LY_SC(10));

  tft.setTextColor(CLR_TEXT, CLR_BG);
  setFont(tft, LY_F_BODY);
  tft.drawString(WiFi.localIP().toString().c_str(), midX, midY + LY_SC(40));
}

// ---------------------------------------------------------------------------
//  Screen: OTA firmware update in progress
// ---------------------------------------------------------------------------
#include "web_server.h"
static void drawOtaUpdate() {
  // Progress updates every frame during OTA — mark dirty every frame.
  markFrameDirty();
  const int16_t sw = uiW();
  const int16_t cx = sw / 2;
  const int16_t cy = uiH() / 2;
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(CLR_TEXT, CLR_BG);

  // Title
  setFont(tft, LY_F_LARGE);
  tft.drawString("Updating", cx, cy - LY_SC(60));
  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  tft.drawString("BambuHelper firmware", cx, cy - LY_SC(36));

  // Progress bar
  int pct = getOtaAutoProgress();
  const int16_t barX = LY_SC(20), barY = cy - LY_SC(10);
  const int16_t barW = sw - LY_SC(40), barH = LY_SC(14);
  tft.fillRoundRect(barX, barY, barW, barH, LY_SC(4), CLR_TRACK);
  if (pct > 0) {
    int16_t fill = (int16_t)((pct / 100.0f) * barW);
    // The one progress bar in the tree that ignored progressBarColor (#163).
    tft.fillRoundRect(barX, barY, fill, barH, LY_SC(4), dispSettings.progressBarColor);
  }

  // Percentage
  char pctBuf[8];
  snprintf(pctBuf, sizeof(pctBuf), "%d%%", pct);
  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT, CLR_BG);
  tft.drawString(pctBuf, cx, cy + LY_SC(14));

  // Status
  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  tft.drawString(getOtaAutoStatus(), cx, cy + LY_SC(34));

  // Warning
  tft.setTextColor(CLR_ORANGE, CLR_BG);
  tft.drawString("Do not power off", cx, cy + LY_SC(58));
}

// ---------------------------------------------------------------------------
//  #177 Printer-off overlay (render-only). When the displayed printer's smart
//  plug reports OFF, the idle / printing / connecting renderers paint this
//  instead of stale data - no new ScreenState. Content is static: the caller
//  clears the screen on the mode transition and passes fullRedraw so this
//  repaints once. A stale/offline plug yields POM_NORMAL (fail-safe: never
//  seizes the screen).
// ---------------------------------------------------------------------------
enum PrinterOffMode { POM_NORMAL, POM_OFF, POM_STARTING };

static PrinterOffMode printerOffModeFor(uint8_t slot, const BambuState& s,
                                        const PrinterConfig& cfg) {
  if (tasmotaPrinterOffForSlot(slot)) return POM_OFF;
  // Cloud only: LAN off->on already flows through a real CONNECTING_MQTT spinner.
  if (isCloudMode(cfg.mode) && tasmotaPlugStartingForSlot(slot, s.lastPrintDataMs))
    return POM_STARTING;
  return POM_NORMAL;
}

bool displayedPrinterOff() {
  PrinterSlot& p = displayedPrinter();
  return printerOffModeFor(rotState.displayIndex, p.state, p.config) != POM_NORMAL;
}

static void drawPrinterOffOverlay(PrinterSlot& p, uint8_t slot, PrinterOffMode mode,
                                  bool fullRedraw) {
  if (!fullRedraw) return;   // static, already on screen
#if HAS_TOUCH_ZONES
  touchZonesClear();         // the covered screen's tap targets
#endif
  markFrameDirty();
  const int16_t cx = uiW() / 2;
  const int16_t cy = uiH() / 2;
  tft.setTextDatum(MC_DATUM);

  if (mode == POM_STARTING) {
    setFont(tft, LY_F_BODY);
    tft.setTextColor(CLR_TEXT, CLR_BG);
    tft.drawString("Printer starting...", cx, cy);
    return;
  }

  // POM_OFF
  setFont(tft, LY_F_LARGE);
  tft.setTextColor(CLR_ORANGE, CLR_BG);
  tft.drawString("Printer Off", cx, cy - LY_SC(24));

  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  char infoBuf[40];
  if (isCloudMode(p.config.mode))
    snprintf(infoBuf, sizeof(infoBuf), "[Cloud] %s",
             strlen(p.config.serial) > 0 ? p.config.serial : "no serial!");
  else
    snprintf(infoBuf, sizeof(infoBuf), "[LAN] %s",
             strlen(p.config.ip) > 0 ? p.config.ip : "no IP!");
  tft.drawString(infoBuf, cx, cy + LY_SC(6));

  // Power-on hint - only when the button gesture can actually turn it on. Match
  // powerControlAvailableForSlot's condition (buttonPowerControl + a control
  // plug); do NOT gate on buttonType, which would hide it on a board whose
  // built-in button works but whose configured/touch button is disabled.
  if (dispSettings.buttonPowerControl && tasmotaControlPlugForSlot(slot) != 0xFF) {
    setFont(tft, LY_F_SMALL);
    tft.setTextColor(CLR_TEXT_DARK, CLR_BG);
    char hint[40];
    tft.drawString(ellipsizeToWidth(tft, "Hold to power on",
                                    uiW() - LY_SC(12), hint, sizeof(hint)),
                   cx, cy + LY_SC(34));
  }
}

// ---------------------------------------------------------------------------
//  Screen: Connecting MQTT
// ---------------------------------------------------------------------------
static void drawConnectingMQTT() {
  // #177: plug reports the printer off -> paint the off overlay instead of the
  // spinner. This screen never fillScreen()s on a plug on/off toggle (only on a
  // ScreenState change), so clear once on the transition to wipe spinner pixels.
  {
    PrinterSlot& pp = displayedPrinter();
    const uint8_t slot = rotState.displayIndex;
    PrinterOffMode offMode = printerOffModeFor(slot, pp.state, pp.config);
    static PrinterOffMode connPrevMode = POM_NORMAL;
    if (offMode != POM_NORMAL) {
      // forceRedraw covers a printer toggle (triggerDisplayTransition clears the
      // panel): the new slot can share the old slot's mode, so a bare mode-delta
      // would skip the repaint and leave a blank screen.
      bool ch = (offMode != connPrevMode) || forceRedraw;
      connPrevMode = offMode;
      if (ch) { tft.fillScreen(dispSettings.bgColor); markFrameDirty(); }
      drawPrinterOffOverlay(pp, slot, offMode, ch);
      return;
    }
    if (connPrevMode != POM_NORMAL) {       // was off, resume spinner: clear once
      connPrevMode = POM_NORMAL;
      tft.fillScreen(dispSettings.bgColor);
      connectScreenStart = millis();
    }
  }
  // Always animates (dots + slide bar + elapsed counter) — mark dirty every frame.
  markFrameDirty();
  const int16_t sw = uiW();
  const int16_t cx = sw / 2;
  const int16_t cy = uiH() / 2;
  tft.setTextDatum(MC_DATUM);

  // Title
  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT, CLR_BG);
  tft.drawString("Connecting to Printer", cx, cy - LY_SC(40));

  int16_t tw = tft.textWidth("Connecting to Printer");
  drawAnimDots(tft, cx + tw / 2, cy - LY_SC(46), CLR_TEXT);
  tft.setTextDatum(MC_DATUM);

  // Slide bar
  const int16_t barW = LY_SC(180);
  const int16_t barH = LY_SC(8);
  drawSlideBar(tft, (sw - barW) / 2, cy - LY_SC(14),
               barW, barH, CLR_ORANGE, CLR_TRACK);

  // Connection mode + printer info
  PrinterSlot& p = displayedPrinter();
  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  setFont(tft, LY_F_BODY);

  const char* modeStr = isCloudMode(p.config.mode) ? "Cloud" : "LAN";
  char infoBuf[40];
  if (isCloudMode(p.config.mode)) {
    snprintf(infoBuf, sizeof(infoBuf), "[%s] %s", modeStr,
             strlen(p.config.serial) > 0 ? p.config.serial : "no serial!");
  } else {
    snprintf(infoBuf, sizeof(infoBuf), "[%s] %s",  modeStr,
             strlen(p.config.ip) > 0 ? p.config.ip : "no IP!");
  }
  tft.drawString(infoBuf, cx, cy + LY_SC(10));

  // Elapsed time
  if (connectScreenStart > 0) {
    unsigned long elapsed = (millis() - connectScreenStart) / 1000;
    char elBuf[16];
    snprintf(elBuf, sizeof(elBuf), "%lus", elapsed);
    tft.fillRect(cx - LY_SC(30), cy + LY_SC(22), LY_SC(60), LY_SC(16), CLR_BG);
    tft.drawString(elBuf, cx, cy + LY_SC(30));
  }

  // Diagnostics (only after first attempt)
  const MqttDiag& d = getMqttDiag(rotState.displayIndex);
  if (d.attempts + d.probes > 0) {
    setFont(tft, LY_F_SMALL);
    tft.setTextDatum(MC_DATUM);

    char buf[40];
    snprintf(buf, sizeof(buf), "Attempt: %u", d.attempts + d.probes);
    tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
    tft.drawString(buf, cx, cy + LY_SC(50));

    if (d.lastRc != 0) {
      bool cloudAuthErr = isCloudMode(p.config.mode) &&
                          (d.lastRc == 4 || d.lastRc == 5);
      tft.setTextColor(CLR_RED, CLR_BG);
      if (cloudAuthErr) {
        // Cloud token rejected - server-side TTL is 90 days. May also be
        // invalidated earlier if the user does "log out everywhere" or
        // changes their password. The cookie in the browser may still look
        // valid; the server is the source of truth.
        tft.drawString("Token rejected", cx, cy + LY_SC(62));
        tft.drawString("Re-paste in web setup", cx, cy + LY_SC(74));
      } else {
        snprintf(buf, sizeof(buf), "Err: %s", mqttRcToString(d.lastRc));
        tft.drawString(buf, cx, cy + LY_SC(62));
      }
    }
  }
}

// Forward declaration (defined after CYD section)
static void drawWifiSignalIndicator(const BambuState& s, int16_t wifiY);
static int16_t drawBatteryPrefix(int16_t y);

// ---------------------------------------------------------------------------
//  Screen: Idle (connected, not printing)
// ---------------------------------------------------------------------------
static void drawIdleNoPrinter() {
  if (!forceRedraw) return;
  markFrameDirty();

  const int16_t cx = uiW() / 2;
  tft.setTextDatum(MC_DATUM);

#if defined(LAYOUT_HAS_LANDSCAPE)
  const bool npLand = isLandscape();
  const int16_t npTitleY = npLand ? LY_LAND_IDLE_NP_TITLE_Y : LY_IDLE_NP_TITLE_Y;
  const int16_t npWifiY  = npLand ? LY_LAND_IDLE_NP_WIFI_Y  : LY_IDLE_NP_WIFI_Y;
  const int16_t npDotY   = npLand ? LY_LAND_IDLE_NP_DOT_Y   : LY_IDLE_NP_DOT_Y;
  const int16_t npMsgY   = npLand ? LY_LAND_IDLE_NP_MSG_Y   : LY_IDLE_NP_MSG_Y;
  const int16_t npOpenY  = npLand ? LY_LAND_IDLE_NP_OPEN_Y  : LY_IDLE_NP_OPEN_Y;
  const int16_t npIpY    = npLand ? LY_LAND_IDLE_NP_IP_Y    : LY_IDLE_NP_IP_Y;
#else
  const int16_t npTitleY = LY_IDLE_NP_TITLE_Y;
  const int16_t npWifiY  = LY_IDLE_NP_WIFI_Y;
  const int16_t npDotY   = LY_IDLE_NP_DOT_Y;
  const int16_t npMsgY   = LY_IDLE_NP_MSG_Y;
  const int16_t npOpenY  = LY_IDLE_NP_OPEN_Y;
  const int16_t npIpY    = LY_IDLE_NP_IP_Y;
#endif

  tft.setTextColor(CLR_GREEN, CLR_BG);
  setFont(tft, LY_F_LARGE);
  tft.drawString("BambuHelper", cx, npTitleY);

  tft.setTextColor(CLR_TEXT, CLR_BG);
  setFont(tft, LY_F_BODY);
  tft.drawString("WiFi Connected", cx, npWifiY);

  tft.fillCircle(cx, npDotY, LY_SC(5), dispSettings.statusOkColor);   // connected indicator

  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  setFont(tft, LY_F_BODY);
  tft.drawString("No printer configured", cx, npMsgY);
  tft.drawString("Open in browser:", cx, npOpenY);

  tft.setTextColor(CLR_ORANGE, CLR_BG);
  setFont(tft, LY_F_LARGE);
  tft.drawString(WiFi.localIP().toString().c_str(), cx, npIpY);
}

// ---------------------------------------------------------------------------
//  Screen: Idle Drying (AMS drying active while printer idle)
//  Shows ONE drying AMS at a time, rotating between drying units - every 60s on
//  the idle screen, faster inside a drying peek (see dryRotateIntervalMs()).
//  Layout: progress bar, header, large temp, time remaining, humidity, ETA.
// ---------------------------------------------------------------------------
static bool wasDrying = false;
static uint8_t dryDisplayIdx = 0;           // which drying unit we're showing
static unsigned long dryRotateMs = 0;       // last rotation timestamp
static const unsigned long DRY_ROTATE_MS = 60000;  // 60s rotation interval

// A drying peek (#150) is far shorter than the idle screen's 60s dwell, so it
// steps units at DRY_PEEK_DWELL_MS instead - otherwise a tap on a 3-AMS setup
// would only ever show one unit and the user would have to wait out a full
// idle-screen rotation between taps to see the others. main.cpp sizes the peek
// window from the same constant so every unit gets its turn before it closes.
static inline unsigned long dryRotateIntervalMs() {
  return (currentScreen == SCREEN_DRY_PEEK) ? DRY_PEEK_DWELL_MS : DRY_ROTATE_MS;
}

void resetDryingRotation() {
  dryDisplayIdx = 0;
  dryRotateMs = millis();
}

// A tap moved dryDisplayIdx (#203): repaint from the renderer on the next frame.
static bool dryTapRepaint = false;

// Unit rotation shared by both drying renderers.
static void tickDryingRotation(uint8_t dryCount) {
  bool dwellOver = dryCount > 1 && millis() - dryRotateMs >= dryRotateIntervalMs();
  if (dwellOver) dryDisplayIdx = (dryDisplayIdx + 1) % dryCount;
  if (dwellOver || dryTapRepaint) {
    dryTapRepaint = false;
    dryRotateMs = millis();
    forceRedraw = true;
    tft.fillScreen(CLR_BG);
    markFrameDirty();
    resetGaugeTextCache();
  }
  // Index is shared across printers and a unit can finish mid-rotation.
  if (dryDisplayIdx >= dryCount) dryDisplayIdx = 0;
}

// Draw a string left-aligned, hard-truncating at character boundary if it
// doesn't fit maxW. No ellipsis.
// Assumes font and text color are already configured by the caller.
static void drawStringClipped(const char* s, int16_t x, int16_t y, int16_t maxW) {
  if (!s || !*s) return;
  if (maxW <= 0) return;
  if (tft.textWidth(s) <= maxW) {
    tft.drawString(s, x, y);
    return;
  }
  char buf[96];   // 300 px of narrow glyphs is ~75 bytes
  size_t n = strlen(s);
  if (n >= sizeof(buf)) n = sizeof(buf) - 1;
  memcpy(buf, s, n);
  buf[n] = '\0';
  utf8TrimPartial(buf);          // the length cut above may have split a char
  n = strlen(buf);
  while (n > 0 && tft.textWidth(buf) > maxW) {
    // drop one whole UTF-8 char (continuation bytes, then the lead)
    uint8_t removed;
    do { removed = (uint8_t)buf[n - 1]; buf[--n] = '\0'; }
    while (n > 0 && (removed & 0xC0) == 0x80);
  }
  if (n > 0) tft.drawString(buf, x, y);
}

// Pixel length of a +/-halfDeg clear sector measured at the glyph-center radius.
// Curved text longer than this paints outside the band drawCurvedString() clears.
static inline int16_t arcBudgetPx(int16_t r, int16_t halfDeg) {
  return (int16_t)(2.0f * (float)halfDeg * 3.14159265f / 180.0f * (float)r);
}

static void drawCelsiusUnit(int16_t x, int16_t y, uint16_t color) {
  setFont(tft, LY_F_LARGE);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(color, CLR_BG);
  tft.drawString("C", x + LY_SC(12), y);
  tft.drawCircle(x + LY_SC(4), y - LY_SC(8), LY_SC(3), color);
  tft.drawCircle(x + LY_SC(4), y - LY_SC(8), LY_SC(2), color);
}

// Find the N-th actively drying unit (or first if idx out of range)
static int8_t findDryingUnit(AmsState& ams, uint8_t idx) {
  uint8_t found = 0;
  for (uint8_t i = 0; i < ams.unitCount && i < AMS_MAX_UNITS; i++) {
    if (ams.units[i].dryRemainMin > 0) {
      if (found == idx) return i;
      found++;
    }
  }
  // Wrap around: return first drying unit
  for (uint8_t i = 0; i < ams.unitCount && i < AMS_MAX_UNITS; i++) {
    if (ams.units[i].dryRemainMin > 0) return i;
  }
  return -1;
}

static uint8_t countDryingUnits(const AmsState& ams) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < ams.unitCount && i < AMS_MAX_UNITS; i++)
    if (ams.units[i].dryRemainMin > 0) n++;
  return n;
}

// Public wrapper: main.cpp sizes the drying peek (#150) from this so a peek on
// a multi-AMS printer lasts long enough for every unit to come around.
uint8_t dryingUnitCount(const AmsState& ams) { return countDryingUnits(ams); }

bool dryingTapNextUnit() {
  if (currentScreen != SCREEN_IDLE || !wasDrying) return false;
  uint8_t dryCount = countDryingUnits(displayedPrinter().state.ams);
  if (dryCount < 2) return false;
  bool pastLast = dryDisplayIdx + 1 >= dryCount;
  dryDisplayIdx = pastLast ? 0 : dryDisplayIdx + 1;
  dryTapRepaint = true;
  return !pastLast;
}

#if DISPLAY_IS_ROUND
// Round (GC9A01) drying screen: rim ring = drying progress, centered text
// stack (title, remaining time, AMS temp, humidity). The square layout's
// bars/columns don't fit the inscribed circle.
static void drawIdleDryingRound(PrinterSlot& p) {
  BambuState& s = p.state;
  const int16_t cx = SCREEN_W / 2;

  uint8_t dryCount = countDryingUnits(s.ams);
  tickDryingRotation(dryCount);

  int8_t ui = findDryingUnit(s.ams, dryDisplayIdx);
  if (ui < 0) return;
  AmsUnit& u = s.ams.units[ui];

  static int8_t   prevUnit  = -1;
  static uint8_t  prevCount = 0xFF;
  static uint16_t prevMin   = 0xFFFF;
  static int16_t  prevTemp  = -32768;
  static uint8_t  prevHum   = 0xFF;
  static uint8_t  prevProg  = 0xFF;
  static uint8_t  prevHumLvl = 0xFF;

  int16_t tempShown = (int16_t)((u.temp >= 0.0f) ? (u.temp + 0.5f) : (u.temp - 0.5f));
  bool unitChanged = forceRedraw || ui != prevUnit || dryCount != prevCount;

  uint8_t dryProgress = 0;
  if (u.dryTotalMin > 0 && u.dryRemainMin <= u.dryTotalMin)
    dryProgress = 100 - (uint8_t)((uint32_t)u.dryRemainMin * 100 / u.dryTotalMin);

  tft.setTextDatum(MC_DATUM);

  // Rim ring = drying progress (track the derived percentage, not the raw
  // minutes: dryTotalMin can change mid-session and shift the ring too)
  if (unitChanged || dryProgress != prevProg) {
    markFrameDirty();
    // Follows the Progress gauge arc colour - this ring IS a progress arc, and
    // hardcoding green left it as the one progress indicator a theme could not
    // reach.
    drawRimRing(tft, cx, cx, LY_RND_RING_R, LY_RND_RING_T,
                dryProgress, dispSettings.progress.arc, forceRedraw || unitChanged);
  }

  // Title: "Drying" (+ rotation index with several units), curved on top
  if (unitChanged) {
    markFrameDirty();
    char title[24];
    if (dryCount > 1)
      snprintf(title, sizeof(title), "Drying  (%u/%u)", dryDisplayIdx + 1, dryCount);
    else
      snprintf(title, sizeof(title), "Drying");
    drawCurvedString(tft, title, cx, cx, LY_RND_ARC_R, false,
                     CLR_TEXT_DIM, LY_F_BODY, LY_RND_ARC_STATUS_HDEG);
  }

  // Remaining time, big and centered
  if (unitChanged || u.dryRemainMin != prevMin) {
    markFrameDirty();
    tft.fillRect(cx - LY_SC(70), LY_RND_PCT_Y - LY_SC(20),
                 LY_SC(140), LY_SC(40), CLR_BG);
    char buf[16];
    snprintf(buf, sizeof(buf), "%uh %02um", u.dryRemainMin / 60, u.dryRemainMin % 60);
    setFont(tft, LY_F_LARGE);
    tft.setTextColor(CLR_TEXT, CLR_BG);
    tft.drawString(buf, cx, LY_RND_PCT_Y);
  }

  // AMS temperature
  if (unitChanged || tempShown != prevTemp) {
    markFrameDirty();
    tft.fillRect(cx - LY_SC(60), LY_RND_G_Y - LY_SC(26),
                 LY_SC(120), LY_SC(26), CLR_BG);
    char buf[12];
    snprintf(buf, sizeof(buf), "%d", (int)tempShown);
    setFont(tft, LY_F_LARGE);
    tft.setTextColor(CLR_ORANGE, CLR_BG);
    tft.setTextDatum(MR_DATUM);
    tft.drawString(buf, cx + LY_SC(2), LY_RND_G_Y - LY_SC(13));
    drawCelsiusUnit(cx + LY_SC(6), LY_RND_G_Y - LY_SC(13), CLR_ORANGE);
    tft.setTextDatum(MC_DATUM);
  }

  // Humidity (colored like the AMS humidity gauge). The color also depends on
  // the legacy 0-5 level (used when no raw RH is reported), so track both.
  if (unitChanged || u.humidityRaw != prevHum || u.humidity != prevHumLvl) {
    markFrameDirty();
    tft.fillRect(cx - LY_SC(60), LY_RND_G_Y + LY_SC(4),
                 LY_SC(120), LY_SC(24), CLR_BG);
    char buf[16];
    if (u.humidityRaw > 0)
      snprintf(buf, sizeof(buf), "RH %u%%", u.humidityRaw);
    else
      snprintf(buf, sizeof(buf), "RH -");
    setFont(tft, LY_F_BODY);
    tft.setTextColor(amsHumidityColor(u.humidityRaw, u.humidity, true), CLR_BG);
    tft.drawString(buf, cx, LY_RND_G_Y + LY_SC(16));
  }

  // Finish time curved along the bottom rim. The square drying screens have
  // carried this line all along; the round one never did, so the "show
  // remaining instead of ETA" setting looked ignored here (#152). Pinned to the
  // clock form for the same reason as the square layouts - the big line above
  // is already the remaining duration.
  if (unitChanged || u.dryRemainMin != prevMin) {
    markFrameDirty();
    char etaBuf[40];
    setFont(tft, LY_F_BODY);
    uint16_t etaClr = formatEtaLine(u.dryRemainMin, /*mode=*/0,
                                    /*labelRemaining=*/true,
                                    arcBudgetPx(LY_RND_ARC_R, LY_RND_ARC_ETA_HDEG),
                                    etaBuf, sizeof(etaBuf));
    drawCurvedString(tft, etaBuf, cx, cx, LY_RND_ARC_R, true, etaClr,
                     LY_F_BODY, LY_RND_ARC_ETA_HDEG);
    tft.setTextDatum(MC_DATUM);
  }

  prevUnit  = ui;
  prevCount = dryCount;
  prevMin   = u.dryRemainMin;
  prevTemp  = tempShown;
  prevHum   = u.humidityRaw;
  prevProg  = dryProgress;
  prevHumLvl = u.humidity;
}
#endif // DISPLAY_IS_ROUND

static void drawIdleDrying(PrinterSlot& p) {
#if DISPLAY_IS_ROUND
  drawIdleDryingRound(p);
}
#else
  BambuState& s = p.state;
  const bool land = isLandscape();
  const int16_t scrW = uiW();
  const int16_t cx = scrW / 2;

  // Count drying units and handle rotation
  uint8_t dryCount = countDryingUnits(s.ams);
  tickDryingRotation(dryCount);

  int8_t ui = findDryingUnit(s.ams, dryDisplayIdx);
  if (ui < 0) return;  // no drying unit found (shouldn't happen)
  AmsUnit& u = s.ams.units[ui];

  // Change detection: keep fields independent so temperature/humidity updates
  // do not erase the whole drying screen.
  static int8_t   prevDryUnitIndex = -1;
  static uint8_t  prevDryCount = 0xFF;
  static uint16_t prevDryMin = 0xFFFF;
  static uint8_t  prevHumidity = 0xFF;
  static uint8_t  prevHumRaw = 0xFF;
  static int16_t  prevTempShown = -32768;
  static uint8_t  prevDryProgress = 0xFF;

  int16_t tempShown = (int16_t)((u.temp >= 0.0f) ? (u.temp + 0.5f) : (u.temp - 0.5f));
  bool unitChanged = forceRedraw ||
                     ui != prevDryUnitIndex ||
                     dryCount != prevDryCount;
  bool tempChanged = unitChanged || tempShown != prevTempShown;
  bool remainChanged = unitChanged || u.dryRemainMin != prevDryMin;
  bool humidityChanged = unitChanged ||
                         u.humidity != prevHumidity ||
                         u.humidityRaw != prevHumRaw;

  // === Progress bar (top, y=0-5) ===
  uint8_t dryProgress = 0;
  if (u.dryTotalMin > 0 && u.dryRemainMin <= u.dryTotalMin)
    dryProgress = 100 - (uint8_t)((uint32_t)u.dryRemainMin * 100 / u.dryTotalMin);
  bool progressChanged = unitChanged || dryProgress != prevDryProgress;
  if (progressChanged) {
    markFrameDirty();
    drawLedProgressBar(tft, 0, dryProgress);
  }

  // === Header bar ===
#if defined(LAYOUT_HAS_LANDSCAPE)
  const int16_t dryHdrY    = land ? LY_LAND_HDR_Y     : LY_HDR_Y;
  const int16_t dryHdrH    = land ? LY_LAND_HDR_H     : LY_HDR_H;
  const int16_t dryHdrCY   = land ? LY_LAND_HDR_CY    : LY_HDR_CY;
  const int16_t dryHdrDotCY = land ? LY_LAND_HDR_DOT_CY : LY_HDR_DOT_CY;
#else
  const int16_t dryHdrY    = LY_HDR_Y;
  const int16_t dryHdrH    = LY_HDR_H;
  const int16_t dryHdrCY   = LY_HDR_CY;
  const int16_t dryHdrDotCY = LY_HDR_DOT_CY;
#endif
  if (forceRedraw) {
    markFrameDirty();
    tft.fillRect(0, dryHdrY, scrW, dryHdrH, CLR_BG);

    // Printer name (left)
    tft.setTextDatum(ML_DATUM);
    setFont(tft, FONT_BODY);
    tft.setTextColor(dispSettings.printerNameColor, CLR_BG);
    const char* name = (p.config.name[0] != '\0') ? p.config.name : "Bambu";
    tft.drawString(name, LY_HDR_NAME_X, dryHdrCY);

    // "DRYING" badge (right, orange)
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(CLR_ORANGE, CLR_BG);
    const char* badge = "DRYING";
    tft.fillCircle(scrW - LY_HDR_BADGE_RX - tft.textWidth(badge) - 10, dryHdrCY, 4, CLR_ORANGE);
    tft.drawString(badge, scrW - LY_HDR_BADGE_RX, dryHdrCY);

    // Multi-printer dots
    if (getActiveConnCount() > 1) drawPrinterDots(cx, dryHdrDotCY);
  }

  // === AMS unit name (below header) ===
  if (unitChanged) {
    bool isHT = (u.id >= 128);
    uint8_t displayNum = isHT ? (u.id - 128 + 1) : (u.id + 1);
    char unitName[64];
    formatAmsDryName(unitName, sizeof(unitName), isHT, displayNum, dryDisplayIdx, dryCount);

    tft.fillRect(0, 30, scrW, 20, CLR_BG);
    tft.setTextDatum(MC_DATUM);
    setFont(tft, FONT_BODY);
    tft.setTextColor(CLR_ORANGE, CLR_BG);
    char eb[40];
    ellipsizeToWidth(tft, unitName, scrW - 4, eb, sizeof(eb));
    tft.drawString(eb, cx, 40);
  }

#if defined(LAYOUT_HAS_LANDSCAPE)
  if (land) {
    // === Landscape: temp left, drying facts right, ETA above bottom ===
    // X positions are scrW-proportional so CYD/ws_lcd_200 (320 wide) stays
    // pixel-identical (tempCx=88, infoCx=238) while JC3248W535 (480 wide)
    // gets a balanced layout (tempCx=128, infoCx=358).
    const int16_t halfW = scrW / 2;
    const int16_t tempCx = scrW / 4 + 8;
    const int16_t infoCx = scrW * 3 / 4 - 2;

    if (unitChanged) {
      tft.fillRect(0, 55, scrW, LY_LAND_ETA_Y - 55, CLR_BG);
    }

    if (tempChanged) {
      if (!unitChanged) tft.fillRect(0, 70, halfW, 72, CLR_BG);
      char tempBuf[14];
      snprintf(tempBuf, sizeof(tempBuf), "%d", tempShown);
      tft.setTextDatum(MC_DATUM);
      setFont(tft, FONT_7SEG);
      tft.setTextColor(CLR_ORANGE, CLR_BG);
      int16_t tempW = tft.textWidth(tempBuf);
      tft.drawString(tempBuf, tempCx - 10, 112);

      drawCelsiusUnit(tempCx - 10 + tempW / 2 + 2, 98, CLR_ORANGE);
    }

    if (remainChanged) {
      if (!unitChanged) tft.fillRect(halfW, 58, scrW - halfW, 54, CLR_BG);
      char timeBuf[16];
      uint16_t h = u.dryRemainMin / 60;
      uint16_t m = u.dryRemainMin % 60;
      if (h > 0)
        snprintf(timeBuf, sizeof(timeBuf), "%dh %02dm", h, m);
      else
        snprintf(timeBuf, sizeof(timeBuf), "%dm", m);

      tft.setTextDatum(MC_DATUM);
      setFont(tft, FONT_BODY);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString("Remaining", infoCx, 72);
      setFont(tft, FONT_LARGE);
      tft.setTextColor(CLR_YELLOW, CLR_BG);
      tft.drawString(timeBuf, infoCx, 96);
    }

    if (humidityChanged) {
      if (!unitChanged) tft.fillRect(halfW, 114, scrW - halfW, 54, CLR_BG);
      char humBuf[8];
      snprintf(humBuf, sizeof(humBuf), "%d%%", u.humidityRaw);

      tft.setTextDatum(MC_DATUM);
      setFont(tft, FONT_BODY);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString("Humidity", infoCx, 128);
      setFont(tft, FONT_LARGE);
      tft.setTextColor(amsHumidityColor(u.humidityRaw, u.humidity, u.present), CLR_BG);
      tft.drawString(humBuf, infoCx, 152);
    }
  } else {
    // === 240x320 portrait: Centered large temp + remaining + humidity ===
    // Vertically centered between unit name (y~50) and ETA (y=260)
    if (tempChanged) {
      tft.fillRect(0, 55, SCREEN_W, 75, CLR_BG);

      char tempBuf[14];
      snprintf(tempBuf, sizeof(tempBuf), "%d", tempShown);
      tft.setTextDatum(MC_DATUM);
      setFont(tft, FONT_7SEG);
      tft.setTextColor(CLR_ORANGE, CLR_BG);
      int16_t tempW = tft.textWidth(tempBuf);
      tft.drawString(tempBuf, cx - 10, 100);

      drawCelsiusUnit(cx - 10 + tempW / 2 + 2, 86, CLR_ORANGE);
    }

    // === Remaining time ===
    if (remainChanged) {
      const int16_t timeY = 160;
      tft.fillRect(0, timeY - 14, SCREEN_W, 30, CLR_BG);
      char timeBuf[20];
      uint16_t h = u.dryRemainMin / 60;
      uint16_t m = u.dryRemainMin % 60;
      if (h > 0)
        snprintf(timeBuf, sizeof(timeBuf), "%dh %02dm remaining", h, m);
      else
        snprintf(timeBuf, sizeof(timeBuf), "%dm remaining", m);

      tft.setTextDatum(MC_DATUM);
      setFont(tft, FONT_LARGE);
      tft.setTextColor(CLR_YELLOW, CLR_BG);
      tft.drawString(timeBuf, cx, timeY);
    }

    // === Humidity ===
    if (humidityChanged) {
      const int16_t humY = 200;
      tft.fillRect(0, humY - 14, SCREEN_W, 30, CLR_BG);
      char humBuf[24];
      snprintf(humBuf, sizeof(humBuf), "Humidity: %d%%", u.humidityRaw);

      tft.setTextDatum(MC_DATUM);
      setFont(tft, FONT_LARGE);
      tft.setTextColor(amsHumidityColor(u.humidityRaw, u.humidity, u.present), CLR_BG);
      tft.drawString(humBuf, cx, humY);
    }
  }
#else
  // === 240x240: Large temperature display (center) ===
  if (tempChanged) {
    tft.fillRect(0, 55, SCREEN_W, 65, CLR_BG);

    char tempBuf[14];
    snprintf(tempBuf, sizeof(tempBuf), "%d", tempShown);
    tft.setTextDatum(MC_DATUM);
    setFont(tft, FONT_7SEG);
    tft.setTextColor(CLR_ORANGE, CLR_BG);
    int16_t tempW = tft.textWidth(tempBuf);
    tft.drawString(tempBuf, cx - 10, 82);

    drawCelsiusUnit(cx - 10 + tempW / 2 + 2, 68, CLR_ORANGE);
  }

  // === Remaining time ===
  if (remainChanged) {
    tft.fillRect(0, 125, SCREEN_W, 30, CLR_BG);
    char timeBuf[20];
    uint16_t h = u.dryRemainMin / 60;
    uint16_t m = u.dryRemainMin % 60;
    if (h > 0)
      snprintf(timeBuf, sizeof(timeBuf), "%dh %02dm remaining", h, m);
    else
      snprintf(timeBuf, sizeof(timeBuf), "%dm remaining", m);

    tft.setTextDatum(MC_DATUM);
    setFont(tft, FONT_BODY);
    tft.setTextColor(CLR_YELLOW, CLR_BG);
    tft.drawString(timeBuf, cx, 140);
  }

  // === Humidity ===
  if (humidityChanged) {
    tft.fillRect(0, 158, SCREEN_W, 25, CLR_BG);
    char humBuf[24];
    snprintf(humBuf, sizeof(humBuf), "Humidity: %d%%", u.humidityRaw);

    tft.setTextDatum(MC_DATUM);
    setFont(tft, FONT_BODY);
    tft.setTextColor(amsHumidityColor(u.humidityRaw, u.humidity, u.present), CLR_BG);
    tft.drawString(humBuf, cx, 170);
  }
#endif

  // === ETA ===
  if (remainChanged) {
    markFrameDirty();
#if defined(LAYOUT_HAS_LANDSCAPE)
    const int16_t etaY = land ? LY_LAND_ETA_Y : LY_ETA_Y;
    const int16_t etaH = land ? LY_LAND_ETA_H : LY_ETA_H;
    const int16_t etaTextY = land ? LY_LAND_ETA_TEXT_Y : LY_ETA_TEXT_Y;
#else
    const int16_t etaY = LY_ETA_Y;
    const int16_t etaH = LY_ETA_H;
    const int16_t etaTextY = LY_ETA_TEXT_Y;
#endif
    tft.fillRect(0, etaY, scrW, etaH, CLR_BG);
    tft.setTextDatum(MC_DATUM);

    char etaBuf[40];
    // Placeholder colour by default; formatEtaLine() overwrites it with the
    // accent when there is an actual time to show. One rule everywhere: a
    // missing value is dim text, not an accent (the print screen's "ETA: ---"
    // and the split bands' "ETA: --" already read this way).
    uint16_t etaClr = CLR_TEXT_DIM;
    setFont(tft, FONT_LARGE);
    if (u.dryRemainMin > 0) {
      // Pinned to the clock form (mode 0) rather than following
      // dispSettings.timeDisplayMode: this screen already shows the remaining
      // duration on the line above, so honouring "remaining" here would just
      // print the same value twice. Falls back to the duration when NTP is
      // down, which is also what stops the old "ETA: 2h 05m" mislabel.
      etaClr = formatEtaLine(u.dryRemainMin, /*mode=*/0, /*labelRemaining=*/true,
                             scrW - 4, etaBuf, sizeof(etaBuf));
    } else {
      snprintf(etaBuf, sizeof(etaBuf), "---");
    }
    tft.setTextColor(etaClr, CLR_BG);
    tft.drawString(etaBuf, cx, etaTextY);
  }

  // === Bottom bar — connected indicator ===
  {
#if defined(LAYOUT_HAS_LANDSCAPE)
    const int16_t botY = land ? LY_LAND_BOT_Y : LY_BOT_Y;
    const int16_t botH = land ? LY_LAND_BOT_H : LY_BOT_H;
    const int16_t botCY = land ? LY_LAND_BOT_CY : LY_BOT_CY;
#else
    const int16_t botY = LY_BOT_Y;
    const int16_t botH = LY_BOT_H;
    const int16_t botCY = LY_BOT_CY;
#endif
    bool connChanged = forceRedraw || (s.connected != prevState.connected);
    if (connChanged) {
      markFrameDirty();
      tft.fillRect(0, botY, scrW, botH, CLR_BG);
      tft.fillCircle(cx, botCY, 4, s.connected ? dispSettings.statusOkColor : CLR_RED);
    }
  }

  prevDryUnitIndex = ui;
  prevDryCount = dryCount;
  prevDryMin = u.dryRemainMin;
  prevHumidity = u.humidity;
  prevHumRaw = u.humidityRaw;
  prevTempShown = tempShown;
  prevDryProgress = dryProgress;
}
#endif // !DISPLAY_IS_ROUND

static bool wasNoPrinter = false;

// Forward declarations for AMS-strip functions. Available on all builds that
// have a 240px-wide AMS layout (240x320 + 240x240). Excluded on the 480x480
// SenseCAP build whose layout has no LY_AMS_* constants.
#if !defined(DISPLAY_480x480)
static void drawAmsStrip(const AmsState& ams, int16_t zoneY, int16_t zoneH, int16_t barH,
                         int16_t barMaxW = LY_AMS_BAR_MAX_W,
                         bool showFilamentTypes = false);
static bool useEnhancedPortraitAms(const AmsState& ams);
#endif
#if defined(LAYOUT_HAS_AMS_STRIP)
static void drawAmsZone(const BambuState& s, bool force);
#endif
// Defined next to drawGaugeTile(), used by both the Ready and Print Complete
// screens - so it must sit outside every layout guard.
static bool drawIdlePairSlots(const PrinterConfig& cfg, const BambuState& s,
                              int16_t leftX, int16_t rightX, int16_t cy, int16_t r,
                              uint8_t* prevTypes, uint32_t* prevAirduct, bool fr,
                              bool* animatingOut);

// Helper macro for the 240x240-only AMS-view feature (replaces gauge row 2
// with an AMS strip). The HTML row, gauge gating, and dispatch are gated by
// this macro so layouts with a permanent AMS strip (LAYOUT_HAS_AMS_STRIP)
// and 480x480 (no LY_AMS_*) skip the new code path.
#if !defined(LAYOUT_HAS_AMS_STRIP) && !defined(DISPLAY_480x480)
  #define LAYOUT_240x240_AMS_VIEW 1
#endif

// Renders the print completion time into buf, "" when there is nothing to show
// (the user turned the timestamp off, or the print finished before NTP had a
// valid clock). Shared by the finished-screen headline and the idle status
// badge so both agree on the 12h/24h wording.
bool formatFinishClock(char* buf, size_t n, const BambuState& s) {
  buf[0] = '\0';
  if (!dpSettings.finishShowTime || s.finishEpoch == 0) return false;
  // localtime_r needs a real time_t; finishEpoch is stored as uint32_t so its
  // width does not depend on the toolchain.
  time_t stamp = (time_t)s.finishEpoch;
  struct tm ft;
  localtime_r(&stamp, &ft);
  int hour = ft.tm_hour;
  if (netSettings.use24h) {
    snprintf(buf, n, "%02d:%02d", hour, ft.tm_min);
  } else {
    // Uppercase AM/PM to match every other 12h renderer (clock screen, ETA line)
    const char* ampm = hour < 12 ? "AM" : "PM";
    hour %= 12;
    if (hour == 0) hour = 12;
    snprintf(buf, n, "%d:%02d %s", hour, ft.tm_min, ampm);
  }
  return true;
}

// Idle-screen wording for a printer still sitting in GCODE_FINISH. Steps down
// until it fits maxW: full wording with the time -> short wording with the time
// -> wording alone. The caller has already selected the badge font.
static const char* formatIdleFinishBadge(char* buf, size_t n, const BambuState& s,
                                         int16_t maxW) {
  char clock[16];
  if (!formatFinishClock(clock, sizeof(clock), s)) {
    strlcpy(buf, "Print Complete", n);
    return buf;
  }
  snprintf(buf, n, "Print Complete @ %s", clock);
  if (maxW > 0 && tft.textWidth(buf) > maxW) {
    snprintf(buf, n, "Complete @ %s", clock);
    if (tft.textWidth(buf) > maxW) strlcpy(buf, "Print Complete", n);
  }
  return buf;
}

static void drawIdle() {
  if (!isAnyPrinterConfigured()) {
    wasNoPrinter = true;
    drawIdleNoPrinter();
    return;
  }

  // Transition from "no printer" to configured — clear stale screen
  if (wasNoPrinter) {
    wasNoPrinter = false;
    tft.fillScreen(dispSettings.bgColor);
    markFrameDirty();
    memset(&prevState, 0, sizeof(prevState));
    resetBatteryRedrawCache();
    forceRedraw = true;
  }

  PrinterSlot& p = displayedPrinter();
  BambuState& s = p.state;

  // #177: displayed printer's plug reports off -> paint the off overlay instead
  // of stale gauges. Checked BEFORE the drying branch so a stale anyDrying can't
  // keep drawIdleDrying() on screen over a powered-off printer.
  {
    static PrinterOffMode idlePrevMode = POM_NORMAL;
    PrinterOffMode offMode = printerOffModeFor(rotState.displayIndex, s, p.config);
    if (offMode != POM_NORMAL) {
      bool ch = (offMode != idlePrevMode) || forceRedraw;
      idlePrevMode = offMode;
      wasDrying = false;                       // don't resume a drying layout after off
      if (ch) { tft.fillScreen(dispSettings.bgColor); markFrameDirty(); }
      drawPrinterOffOverlay(p, rotState.displayIndex, offMode, ch);
      return;
    }
    if (idlePrevMode != POM_NORMAL) {          // was off, resume normal idle: full repaint
      idlePrevMode = POM_NORMAL;
      tft.fillScreen(dispSettings.bgColor);
      markFrameDirty();
      memset(&prevState, 0, sizeof(prevState));
      resetBatteryRedrawCache();
      forceRedraw = true;
    }
  }

  // AMS drying active — switch to dedicated drying layout
  // Grace period: stay on drying screen for 5s after anyDrying drops,
  // to avoid flashing back to idle during brief state transitions (PREPARE etc.)
  static unsigned long dryingDropMs = 0;
  if (s.ams.anyDrying) {
    dryingDropMs = 0;
    if (!wasDrying) {
      wasDrying = true;
      tft.fillScreen(dispSettings.bgColor);
      markFrameDirty();
      forceRedraw = true;
#if HAS_TOUCH_ZONES
      touchZonesClear();   // entered mid-frame: the Ready screen's tap targets are gone
#endif
    }
    drawIdleDrying(p);
    return;
  }
  if (wasDrying) {
    if (dryingDropMs == 0) dryingDropMs = millis();
    if (millis() - dryingDropMs < 5000) {
      drawIdleDrying(p);  // keep showing drying screen during grace
      return;
    }
    wasDrying = false;
    dryingDropMs = 0;
    tft.fillScreen(dispSettings.bgColor);
    markFrameDirty();
    memset(&prevState, 0, sizeof(prevState));
    resetBatteryRedrawCache();
    forceRedraw = true;
  }

  if (tryCard(drawCardIdle, p)) return;

  // Effective screen dimensions. In landscape, always reserve the right
  // column for the AMS sidebar even when no AMS is present yet — otherwise
  // cx flips between full-width centre and gauge-area centre the moment
  // MQTT data arrives, leaving ghost gauges at the previous position.
  // Matches the printing screen, which keeps the sidebar geometry fixed.
#if defined(LAYOUT_HAS_AMS_STRIP)
  const bool idleLandAmsSidebar = isLandscape();
  const int16_t fullW = (int16_t)tft.width();
  const int16_t scrW = idleLandAmsSidebar ? (int16_t)LY_LAND_GAUGE_W : fullW;
  const int16_t scrH = (int16_t)tft.height();
#else
  const int16_t scrW = SCREEN_W;
  const int16_t scrH = SCREEN_H;
#endif
  const int16_t cx = scrW / 2;

  // Landscape Y-coordinate selector (boards without LAYOUT_HAS_LANDSCAPE pin
  // these to portrait).
#if defined(LAYOUT_HAS_LANDSCAPE)
  const bool idleLand           = isLandscape();
  const int16_t lyIdleNameY     = idleLand ? LY_LAND_IDLE_NAME_Y    : LY_IDLE_NAME_Y;
  const int16_t lyIdleStateY    = idleLand ? LY_LAND_IDLE_STATE_Y   : LY_IDLE_STATE_Y;
  const int16_t lyIdleStateH    = idleLand ? LY_LAND_IDLE_STATE_H   : LY_IDLE_STATE_H;
  const int16_t lyIdleStateTy   = idleLand ? LY_LAND_IDLE_STATE_TY  : LY_IDLE_STATE_TY;
  const int16_t lyIdleDotY      = idleLand ? LY_LAND_IDLE_DOT_Y     : LY_IDLE_DOT_Y;
  const int16_t lyIdleGaugeR    = idleLand ? LY_LAND_IDLE_GAUGE_R   : LY_IDLE_GAUGE_R;
  const int16_t lyIdleGaugeY    = idleLand ? LY_LAND_IDLE_GAUGE_Y   : LY_IDLE_GAUGE_Y;
  const int16_t lyIdleGOffset   = idleLand ? LY_LAND_IDLE_G_OFFSET  : LY_IDLE_G_OFFSET;
#else
  const int16_t lyIdleNameY     = LY_IDLE_NAME_Y;
  const int16_t lyIdleStateY    = LY_IDLE_STATE_Y;
  const int16_t lyIdleStateH    = LY_IDLE_STATE_H;
  const int16_t lyIdleStateTy   = LY_IDLE_STATE_TY;
  const int16_t lyIdleDotY      = LY_IDLE_DOT_Y;
  const int16_t lyIdleGaugeR    = LY_IDLE_GAUGE_R;
  const int16_t lyIdleGaugeY    = LY_IDLE_GAUGE_Y;
  const int16_t lyIdleGOffset   = LY_IDLE_G_OFFSET;
#endif

  // Advances every smoother, which other screens rely on. gaugesAnimating is set
  // further down from the two slots actually on screen.
  tickGaugeSmooth(s, forceRedraw);
  bool stateChanged = forceRedraw ||
                      (s.gcodeStateId != prevState.gcodeStateId) ||
                      (strcmp(s.gcodeState, prevState.gcodeState) != 0) ||
                      // The completion stamp lands a loop iteration after the
                      // FINISH edge, so the badge has to repaint on it too.
                      (s.finishEpoch != prevState.finishEpoch) ||
                      // print_error lands a report after gcode_state goes
                      // FAILED, so ERROR -> CANCELED needs its own trigger.
                      (errorBadgeId(s) != errorBadgeId(prevState));
  bool connChanged = forceRedraw || (s.connected != prevState.connected);
  bool wifiChanged = forceRedraw || (s.wifiSignal != prevState.wifiSignal);

  tft.setTextDatum(MC_DATUM);

  // Printer name (only on forceRedraw — name doesn't change)
  if (forceRedraw) {
#if DISPLAY_IS_ROUND
    // Curved along the top rim. Drawn only after a full wipe, so no band
    // clear is needed (clearHalfDeg 0).
    char clipped[48];
    setFont(tft, LY_F_LARGE);
    const char* name = (p.config.name[0] != '\0') ? p.config.name : "Bambu P1S";
    drawCurvedString(tft,
                     ellipsizeToWidth(tft, name, LY_SC(190), clipped, sizeof(clipped)),
                     cx, SCREEN_H / 2, LY_RND_IDLE_NAME_R, false,
                     dispSettings.printerNameColor, LY_F_LARGE, 0);
    (void)lyIdleNameY;
#else
    tft.setTextColor(dispSettings.printerNameColor, CLR_BG);
    setFont(tft, FONT_LARGE);
    const char* name = (p.config.name[0] != '\0') ? p.config.name : "Bambu P1S";
    tft.drawString(name, cx, lyIdleNameY);
#endif
    markFrameDirty();
  }

  // Status badge — only redraw when state changes
  if (stateChanged) {
    markFrameDirty();
    setFont(tft, LY_F_BODY);
    uint16_t stateColor = CLR_TEXT_DIM;
    const char* stateStr = s.gcodeState;
    char finishBadge[40];
    if (s.gcodeStateId == GCODE_FAILED) {
      // Kept ahead of the shared override so the wording stays "ERROR" here:
      // this is a wide centred word, not a corner badge, and "ERR" reads like an
      // abbreviation for no reason. A cancel reports FAILED too, and calling
      // that an error sends people looking for a fault that does not exist.
      const bool canceled = printerWasCanceled(s);
      stateColor = canceled ? CLR_YELLOW : CLR_RED;
      stateStr   = canceled ? "CANCELED" : "ERROR";
    } else if (stateBadgeOverrideColor(s, stateColor)) {
      // An error standing while gcode_state reads IDLE / FINISH / UNKNOWN - the
      // ladder below would paint a green "Ready" straight over a live fault, and
      // this word is the only hint that a tap opens the error screen.
      stateStr = stateBadgeText(s);
    } else if (s.gcodeStateId == GCODE_IDLE) {
      stateColor = dispSettings.statusOkColor;
      stateStr = "Ready";
    } else if (s.gcodeStateId == GCODE_FINISH) {
      // The finished screen is one-shot: waking a slept display dismisses it
      // (finishDismissedByWake in main.cpp) and lands here instead. Carry the
      // completion wording and time on the badge so a print that finished while
      // nobody was watching is still readable on wake, rather than the raw
      // "FINISH" state word (#158).
      stateColor = dispSettings.statusOkColor;
#if DISPLAY_IS_ROUND
      const int16_t badgeMaxW = LY_SC(200);   // rim-safe chord at the badge row
#else
      const int16_t badgeMaxW = scrW - 8;
#endif
      stateStr = formatIdleFinishBadge(finishBadge, sizeof(finishBadge), s, badgeMaxW);
    } else if (s.gcodeStateId == GCODE_FAILED) {
      // A cancel reports FAILED too. Calling that an error sends people looking
      // for a fault that does not exist.
      const bool canceled = printerWasCanceled(s);
      stateColor = canceled ? CLR_YELLOW : CLR_RED;
      stateStr   = canceled ? "CANCELED" : "ERROR";
    } else if (s.gcodeStateId == GCODE_UNKNOWN) {
      stateStr = "Waiting...";
    }
    tft.fillRect(0, lyIdleStateY, scrW, lyIdleStateH, CLR_BG);
    tft.setTextColor(stateColor, CLR_BG);
    tft.drawString(stateStr, cx, lyIdleStateTy);
  }

  // Connected indicator
  if (connChanged) {
    tft.fillCircle(cx, lyIdleDotY, LY_SC(5),
                   s.connected ? dispSettings.statusOkColor : CLR_RED);
    markFrameDirty();
  }

  // "Press to refresh" hint for cloud printers stuck in UNKNOWN state
  {
    static unsigned long unknownSinceMs = 0;
    static bool hintShown = false;
    bool isUnknown = (s.gcodeStateId == GCODE_UNKNOWN);
    if (isUnknown && unknownSinceMs == 0) unknownSinceMs = millis();
    if (!isUnknown) unknownSinceMs = 0;
    bool showHint = isUnknown && unknownSinceMs > 0 &&
                    millis() - unknownSinceMs > 60000 &&
                    buttonType != BTN_DISABLED &&
                    isCloudMode(p.config.mode) && s.connected;
    if (stateChanged || showHint != hintShown) {
      markFrameDirty();
      const int16_t hintY = lyIdleDotY + LY_SC(15);
      tft.fillRect(0, hintY - LY_SC(6), scrW, LY_SC(14), CLR_BG);
      if (showHint) {
        setFont(tft, LY_F_SMALL);
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(CLR_TEXT_DARK, CLR_BG);
        tft.drawString("Press to refresh", cx, hintY);
      }
      hintShown = showHint;
    }
  }

  // The two configurable gauges (#158). Same pair as the Print Complete screen.
  {
    static uint8_t  prevIdleTypes[IDLE_SLOT_COUNT] = { 0xFF, 0xFF };
    static uint32_t prevIdleAirduct = 0;
    bool slotsAnim = false;
    if (drawIdlePairSlots(p.config, s, cx - lyIdleGOffset, cx + lyIdleGOffset,
                          lyIdleGaugeY, lyIdleGaugeR, prevIdleTypes,
                          &prevIdleAirduct, forceRedraw, &slotsAnim)) {
      markFrameDirty();
    }
    gaugesAnimating = slotsAnim;  // only the two shown gauges drive the tick rate
  }

  // AMS on idle (boards with permanent AMS strip)
  //  Portrait: horizontal strip below the gauges.
  //  Landscape: right-column vertical sidebar (drawAmsZone handles it).
#if defined(LAYOUT_HAS_AMS_STRIP)
  if (s.ams.present && s.ams.trayUnitCount > 0 && isLandscape()) {
    // Reuse the printing screen's landscape sidebar renderer. Its internal
    // caches gate the redraw, so this is a no-op when nothing changed.
    drawAmsZone(s, forceRedraw);
  } else if (s.ams.present && s.ams.trayUnitCount > 0 && !isLandscape()) {
    static uint8_t  prevIdleAmsCount = 0;
    static uint8_t  prevIdleAmsActive = 255;
    static uint16_t prevIdleAmsColors[AMS_MAX_TRAYS] = {0};
    static bool     prevIdleAmsPresent[AMS_MAX_TRAYS] = {false};
    static int8_t   prevIdleAmsRemain[AMS_MAX_TRAYS];
    static char     prevIdleAmsTypes[AMS_MAX_TRAYS][16] = {{0}};

    bool enhanced = useEnhancedPortraitAms(s.ams);
    bool amsChanged = forceRedraw ||
                      (s.ams.trayUnitCount != prevIdleAmsCount) ||
                      (s.ams.activeTray != prevIdleAmsActive);
    if (!amsChanged) {
      for (uint8_t i = 0; i < s.ams.trayUnitCount * AMS_TRAYS_PER_UNIT && !amsChanged; i++) {
        amsChanged = (s.ams.trays[i].present != prevIdleAmsPresent[i]) ||
                     (s.ams.trays[i].colorRgb565 != prevIdleAmsColors[i]) ||
                     (s.ams.trays[i].remain != prevIdleAmsRemain[i]);
        if (!amsChanged && enhanced) {
          amsChanged = strncmp(s.ams.trays[i].type, prevIdleAmsTypes[i], 16) != 0;
        }
      }
    }

    if (amsChanged) {
      prevIdleAmsCount = s.ams.trayUnitCount;
      prevIdleAmsActive = s.ams.activeTray;
      for (uint8_t i = 0; i < AMS_MAX_TRAYS; i++) {
        prevIdleAmsPresent[i] = s.ams.trays[i].present;
        prevIdleAmsColors[i]  = s.ams.trays[i].colorRgb565;
        prevIdleAmsRemain[i]  = s.ams.trays[i].remain;
        strncpy(prevIdleAmsTypes[i], s.ams.trays[i].type, 15);
        prevIdleAmsTypes[i][15] = '\0';
      }
      if (enhanced) {
        drawAmsStrip(s.ams, LY_IDLE_AMS_Y, LY_IDLE_AMS_H, LY_IDLE_AMS_BAR_H,
                     LY_AMS_BAR_MAX_W_EXTRAS, /*showFilamentTypes=*/true);
      } else {
        drawAmsStrip(s.ams, LY_IDLE_AMS_Y, LY_IDLE_AMS_H, LY_IDLE_AMS_BAR_H);
      }
      markFrameDirty();
    }
  }
#endif

  // Bottom status bar: Filament/WiFi | Power | Door
  static bool     idlePrevTasmotaOnline = false;
  static float    idlePrevWatts        = -2.0f;

  bool idleTasmotaOnline = tasmotaIsActiveForSlot(rotState.displayIndex);
  float idleCurWatts = tasmotaGetWattsForSlot(rotState.displayIndex);

  int16_t botCY = scrH - 9;
  bool batChanged = batteryStateChanged();
  bool bottomChanged = batChanged ||
                       wifiChanged ||
                       (s.ams.activeTray != prevState.ams.activeTray) ||
                       (s.doorOpen != prevState.doorOpen) ||
                       (s.doorSensorPresent != prevState.doorSensorPresent) ||
                       (idleTasmotaOnline != idlePrevTasmotaOnline) ||
                       (idleTasmotaOnline && idleCurWatts != idlePrevWatts);
  idlePrevTasmotaOnline  = idleTasmotaOnline;
  idlePrevWatts          = idleCurWatts;

  if (bottomChanged) {
    markFrameDirty();
#if DISPLAY_IS_ROUND
    // Round: the bottom corners are invisible — the filament/door items of the
    // square layout have no room. Show only the WiFi signal, pulled up toward
    // the center of the circle.
    tft.fillRect(cx - LY_SC(70), LY_RND_IDLE_WIFI_Y - LY_SC(12),
                 LY_SC(140), LY_SC(24), CLR_BG);
    setFont(tft, LY_F_BODY);
    drawWifiSignalIndicator(s, LY_RND_IDLE_WIFI_Y);
#else
    tft.fillRect(0, scrH - 18, scrW, 18, CLR_BG);
    setFont(tft, FONT_BODY);

    // Left: filament circle (if AMS active) or WiFi signal
    if (s.ams.present && s.ams.activeTray < AMS_MAX_TRAYS && s.ams.trays[s.ams.activeTray].present) {
      AmsTray& t = s.ams.trays[s.ams.activeTray];
      int16_t bx = drawBatteryPrefix(botCY);
      tft.drawCircle(10 + bx, botCY, 5, CLR_TEXT_DARK);
      tft.fillCircle(10 + bx, botCY, 4, t.colorRgb565);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString(t.type, 19 + bx, botCY);
    } else if (s.ams.activeTray == AMS_TRAY_OVERFLOW && s.ams.ovTray.present) {
      int16_t bx = drawBatteryPrefix(botCY);
      tft.drawCircle(10 + bx, botCY, 5, CLR_TEXT_DARK);
      tft.fillCircle(10 + bx, botCY, 4, s.ams.ovTray.colorRgb565);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString(s.ams.ovTray.type, 19 + bx, botCY);
    } else if (s.ams.vtPresent && s.ams.activeTray == 254) {
      int16_t bx = drawBatteryPrefix(botCY);
      tft.drawCircle(10 + bx, botCY, 5, CLR_TEXT_DARK);
      tft.fillCircle(10 + bx, botCY, 4, s.ams.vtColorRgb565);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString(s.ams.vtType, 19 + bx, botCY);
    } else {
      drawWifiSignalIndicator(s, botCY);
    }

    // Center: power watts (if Tasmota online)
    // Ready screen has no layer count, so always show power (no alternation)
    bool showPower = idleTasmotaOnline;
    if (showPower) {
      drawIcon16(tft, cx - 20, botCY - 8, icon_lightning, CLR_YELLOW);
      char wBuf[8];
      snprintf(wBuf, sizeof(wBuf), "%.0fW", idleCurWatts);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString(wBuf, cx - 2, botCY);
    }

    // Right: door status (if sensor present)
    if (s.doorSensorPresent) {
      uint16_t clr = s.doorOpen ? dispSettings.doorOpenColor : dispSettings.doorClosedColor;
      tft.setTextDatum(MR_DATUM);
      tft.setTextColor(clr, CLR_BG);
      if (gaugeLabels.door[0]) tft.drawString(gaugeLabels.door, scrW - 20, botCY);
      drawIcon16(tft, scrW - 18, botCY - 8,
                 s.doorOpen ? icon_unlock : icon_lock, clr);
    }
#endif // !DISPLAY_IS_ROUND
  }
}

// ---------------------------------------------------------------------------
//  AMS tray visualization (layouts with permanent AMS strip)
//  Portrait: horizontal strip between gauges and ETA
//  Landscape (CYD only): vertical strip on right side
// ---------------------------------------------------------------------------
#if defined(LAYOUT_HAS_AMS_STRIP)

static uint8_t  prevAmsUnitCount = 0;
static uint8_t  prevAmsActive    = 255;
static uint8_t  prevAmsUnitIds[AMS_TRAY_UNITS] = {0};
static uint8_t  prevAmsUnitTrayCounts[AMS_TRAY_UNITS] = {0};
static bool     prevAmsUnitPresent[AMS_TRAY_UNITS] = {false};
static uint16_t prevAmsTrayColors[AMS_MAX_TRAYS] = {0};
static bool     prevAmsTrayPresent[AMS_MAX_TRAYS] = {false};
static int8_t   prevAmsTrayRemain[AMS_MAX_TRAYS];  // init in drawAmsZone
static char     prevAmsTrayTypes[AMS_MAX_TRAYS][16] = {{0}};

#endif // LAYOUT_HAS_AMS_STRIP (prevAms* caches consumed only by drawAmsZone)

// The stateless AMS helpers below also compile on 240x240 builds, where the
// "AMS view" toggle reuses drawAmsStrip(). Excluded only on 480x480 (SenseCAP)
// because layout_480x480.h does not define LY_AMS_*.
#if !defined(DISPLAY_480x480)

// Extract a short display label from a filament type string.
// Takes the first space-delimited token, caps at maxChars, strips trailing
// separators (-,_). Examples:
//   "PLA Basic"  -> "PLA"
//   "PETG HF"    -> "PETG"
//   "PA-CF"      -> "PA-CF" (or "PA-C" at maxChars=4)
//   "PAHT-CF"    -> "PAHT"
static void shortFilamentType(const char* src, char* dst, size_t dstSize,
                              size_t maxChars) {
  size_t cap = (dstSize > 0) ? dstSize - 1 : 0;
  if (cap > maxChars) cap = maxChars;
  size_t i = 0;
  while (src[i] && src[i] != ' ' && i < cap) {
    dst[i] = src[i];
    i++;
  }
  while (i > 0 && (dst[i - 1] == '-' || dst[i - 1] == '_')) i--;
  dst[i] = '\0';
}

// Blend two RGB565 colors. alpha=0 -> a, alpha=255 -> b. Used to derive a
// subtle "white-shifted" highlight color from the tray filament color.
static inline uint16_t blendRgb565(uint16_t a, uint16_t b, uint8_t alpha) {
  uint16_t rA = (a >> 11) & 0x1F, rB = (b >> 11) & 0x1F;
  uint16_t gA = (a >>  5) & 0x3F, gB = (b >>  5) & 0x3F;
  uint16_t bA =  a        & 0x1F, bB =  b        & 0x1F;
  uint16_t r = (rA * (255 - alpha) + rB * alpha) / 255;
  uint16_t g = (gA * (255 - alpha) + gB * alpha) / 255;
  uint16_t bl= (bA * (255 - alpha) + bB * alpha) / 255;
  return (r << 11) | (g << 5) | bl;
}

// Rounded-tech portrait AMS tray. Differs from the legacy sharp-rect bar:
//   - outer rounded shell
//   - bottom-up remain% fill, empty portion uses track color
//   - subtle highlight at the top of the filled area (filament color blended
//     toward white) for a crisp, industrial - not glossy - feel
//   - active tray: 2px white border + small centered red rounded notch on top
//   - inactive tray: 1px dim border
//   - empty tray: rounded outline + diagonal cross
// Portrait path only; the landscape strip still uses the legacy flat bar.
static void drawAmsTrayBarRounded(int16_t x, int16_t y, int16_t w, int16_t h,
                                  const AmsTray& tray, bool isActive) {
  int16_t radius = (w >= 14 && h >= 14) ? 4 : (w >= 8 && h >= 8 ? 3 : 2);

  // Self-contained repaint: clear the 2px strip above the bar (where a stale
  // notch from a previously-active tray may live) so callers don't have to
  // wipe the surrounding area to switch the active marker without flicker.
  if (y >= 2) tft.fillRect(x, y - 2, w, 2, CLR_BG);

  if (!tray.present) {
    // Wipe the bar's interior so a previous color from this slot is gone.
    tft.fillRect(x, y, w, h, CLR_BG);
    tft.drawRoundRect(x, y, w, h, radius, CLR_TEXT_DARK);
    // Diagonal cross, inset so it does not clip the corner radius
    int16_t inset = radius;
    tft.drawLine(x + inset, y + inset, x + w - 1 - inset, y + h - 1 - inset, CLR_TEXT_DARK);
    tft.drawLine(x + w - 1 - inset, y + inset, x + inset, y + h - 1 - inset, CLR_TEXT_DARK);
    return;
  }

  // Fill empty portion with track color (outer shell), then overlay the
  // filled portion in the filament color.
  tft.fillRoundRect(x, y, w, h, radius, CLR_TRACK);

  bool partial = (tray.remain >= 0 && tray.remain < 100);
  int16_t innerH = h - 2;               // 1px insets for border + fill area
  if (innerH < 0) innerH = 0;
  int16_t fillH = partial ? ((int32_t)innerH * tray.remain / 100) : innerH;
  if (fillH < 0) fillH = 0;
  int16_t fillW = w - 2;
  if (fillW < 0) fillW = 0;

  if (fillH > 0 && fillW > 0) {
    int16_t fx = x + 1;
    int16_t fy = y + 1 + (innerH - fillH);
    // Full-width color bar; lets border strokes sit over it cleanly
    tft.fillRect(fx, fy, fillW, fillH, tray.colorRgb565);
    // Re-round the bottom corners (overpaint with track where the rounded
    // outer shell already gave us the right curve).
    if (radius >= 2) {
      int16_t bottomY = y + h - radius;
      // Only re-round if the fill reaches the bottom (it always does since
      // we paint the whole bottom-up slab)
      if (fy + fillH >= y + h - 1) {
        // Redraw the rounded-rect border later; for now ensure corner pixels
        // match the shell by re-applying fillRoundRect is expensive, so we
        // just rely on the outer border stroke to mask corner artifacts.
      }
    }
    // Subtle highlight at the top of the filled area, derived from the tray
    // color blended ~30% toward white. Crisp, not glossy.
    if (fillH >= 2 && fillW >= 3) {
      uint16_t hi = blendRgb565(tray.colorRgb565, TFT_WHITE, 80);
      tft.drawFastHLine(fx + 1, fy, fillW - 2, hi);
    }
  }

  // Border on top (last) so fill cannot overpaint it
  if (isActive) {
    tft.drawRoundRect(x,     y,     w,     h,     radius,                         TFT_WHITE);
    tft.drawRoundRect(x + 1, y + 1, w - 2, h - 2, radius > 1 ? radius - 1 : 1,    TFT_WHITE);
  } else {
    tft.drawRoundRect(x, y, w, h, radius, CLR_TEXT_DARK);
  }

  // Active notch: small centered rounded-red indicator on top edge
  if (isActive) {
    int16_t nw = w / 3;
    if (nw < 6) nw = (w >= 6 ? 6 : w - 2);
    if (nw > w - 6) nw = w - 6;
    if (nw < 3) nw = 3;
    int16_t nh = 3;
    int16_t nx = x + (w - nw) / 2;
    int16_t ny = y - 1;
    // Clear the two pixels above the tray so the notch reads cleanly, then
    // draw the notch sitting half inside the border.
    tft.fillRect(nx, ny, nw, nh, CLR_BG);
    tft.fillRoundRect(nx, ny, nw, nh, 1, CLR_RED);
  }
}

// Legacy sharp-rect AMS tray bar (landscape strip only).
// remain 0-99: color fills bottom portion, CLR_TRACK fills the rest.
// remain 100 or -1 (unknown): full color.
static void drawAmsTrayBar(int16_t x, int16_t y, int16_t w, int16_t h,
                           const AmsTray& tray, bool isActive) {
  if (tray.present) {
    int16_t border = isActive ? 2 : 1;
    uint16_t borderClr = isActive ? TFT_WHITE : CLR_TEXT_DARK;

    // Outer border
    if (isActive)
      tft.fillRect(x, y, w, h, borderClr);
    else
      tft.drawRect(x, y, w, h, borderClr);

    // Inner fill with optional partial remain%
    int16_t ix = x + border, iy = y + border;
    int16_t iw = w - 2 * border, ih = h - 2 * border;
    bool partialFill = (tray.remain >= 0 && tray.remain < 100);

    if (partialFill) {
      int16_t fillH = (int16_t)((int32_t)ih * tray.remain / 100);
      int16_t emptyH = ih - fillH;
      if (emptyH > 0) tft.fillRect(ix, iy, iw, emptyH, CLR_TRACK);
      if (fillH > 0)  tft.fillRect(ix, iy + emptyH, iw, fillH, tray.colorRgb565);
    } else {
      tft.fillRect(ix, iy, iw, ih, tray.colorRgb565);
    }

    // Active slot marker triangle
    if (isActive) {
      tft.fillTriangle(x, y, x + w / 2, y + 8, x + w, y, CLR_BG);
      tft.fillTriangle(x + 2, y + 2, x + w / 2, y + 6, x + w - 2, y + 2, TFT_RED);
    }
  } else {
    // Empty slot: outline + diagonal cross to distinguish from black filament
    tft.drawRect(x, y, w, h, CLR_TEXT_DARK);
    tft.drawLine(x, y, x + w - 1, y + h - 1, CLR_TEXT_DARK);
    tft.drawLine(x + w - 1, y, x, y + h - 1, CLR_TEXT_DARK);
  }
}

// Gauge-slot AMS visualization: one rounded vertical bar per loaded tray (same
// look as the landscape sidebar / portrait strip), no humidity. Bar count tracks
// the unit's actual trayCount, so an AMS HT (single slot) shows one centered bar
// instead of three empty ones. Centered in a square 2R x 2R region; "AMS N"
// label below at the standard gauge-label position.
// Exported (declared in display_ui.h) so the split renderer can reuse it. The
// helper drawAmsTrayBarRounded() it relies on stays private here because
// drawAmsStrip()/drawAmsZone() also use it.
void drawAmsBarsGauge(int16_t cx, int16_t cy, int16_t radius,
                      const AmsState& ams, uint8_t unitIndex,
                      bool forceRedraw) {
  uint16_t bg = dispSettings.bgColor;

  const bool unitPresent = ams.present
                        && unitIndex < AMS_TRAY_UNITS
                        && unitIndex < ams.trayUnitCount
                        && ams.units[unitIndex].present;

  // Number of bars = the unit's actual tray count, so an AMS HT (1 slot) draws
  // a single centered bar. Mirrors the standard AMS strip/sidebar (drawAmsZone),
  // which also centers `trayCount` bars. Fall back to the full count while the
  // unit isn't reporting yet (placeholder before AMS data arrives).
  uint8_t bars = unitPresent ? ams.units[unitIndex].trayCount : AMS_TRAYS_PER_UNIT;
  if (bars == 0 || bars > AMS_TRAYS_PER_UNIT) bars = AMS_TRAYS_PER_UNIT;

  // The bar count can shrink at runtime (4 placeholder bars before AMS HT data
  // arrives, then 1). That transition doesn't always come with forceRedraw, so
  // the leftover bars would ghost; track the last-drawn count per unit and wipe
  // the slot whenever it changes as well.
  static uint8_t prevBars[AMS_TRAY_UNITS] = { 0, 0, 0, 0 };
  bool clear = forceRedraw || (unitIndex < AMS_TRAY_UNITS && prevBars[unitIndex] != bars);
  if (unitIndex < AMS_TRAY_UNITS) prevBars[unitIndex] = bars;
  if (clear) {
    // Rect clear (not circle) - bars are top-anchored and reach into the
    // corners of the bounding square, where a circle of radius+2 would miss
    // a few pixels at every corner. Match the slot-type-change clear in
    // the printing-screen slot loop so behaviour stays consistent.
    const int16_t side = radius * 2 + 4;
    tft.fillRect(cx - radius - 2, cy - radius - 2, side, side, bg);
  }

  const int16_t innerSize = radius * 2;
  const int16_t barGap = 2;
  // Bar width is sized for the full 4-slot layout so a 1-tray HT unit shows a
  // single bar the same width as one bar in a 4-tray unit, just centered.
  int16_t barW = (innerSize - (AMS_TRAYS_PER_UNIT - 1) * barGap) / AMS_TRAYS_PER_UNIT;
  if (barW < 4) barW = 4;
  if (barW > 18) barW = 18;
  // Reserve top space for the active-tray notch and bottom space so the slot
  // label ("AMS N") sits below the bars without clipping into them. Bars are
  // top-anchored — the saved height becomes the breathing room above the label.
  const int16_t barTopMargin    = 2;
  const int16_t barLabelMargin  = 14;
  int16_t barH = innerSize - barTopMargin - barLabelMargin;
  if (barH < 10) barH = 10;
  const int16_t totalW = barW * bars + (bars - 1) * barGap;
  const int16_t startX = cx - totalW / 2;
  const int16_t startY = cy - innerSize / 2 + barTopMargin;

  AmsTray absent{};
  absent.present = false;

  for (uint8_t t = 0; t < bars; t++) {
    int16_t bx = startX + t * (barW + barGap);
    uint8_t trayIdx = unitIndex * AMS_TRAYS_PER_UNIT + t;
    bool active = unitPresent && (trayIdx == ams.activeTray);
    const AmsTray& tray = unitPresent ? ams.trays[trayIdx] : absent;
    drawAmsTrayBarRounded(bx, startY, barW, barH, tray, active);
  }

  char amsLabel[64];  // holds "<UTF-8 base> N" without slicing a multi-byte char
  formatAmsNumberLabel(amsLabel, sizeof(amsLabel), unitIndex);
  drawGaugeLabel(tft, cx, cy, radius, amsLabel, CLR_TEXT_DIM, bg);
}

// Portrait AMS strip: horizontal row of tray bars, usable from printing/idle/finished.
// Draws at (0, zoneY) full width, clears zoneH pixels, bars are barH tall.
// All groups get uniform width (based on AMS_TRAYS_PER_UNIT slots) so labels
// stay evenly spaced. Units with fewer trays (e.g. AMS HT = 1) center their
// bars within the full-width group.
static void drawAmsStrip(const AmsState& ams,
                         int16_t zoneY, int16_t zoneH, int16_t barH,
                         int16_t barMaxW,
                         bool showFilamentTypes) {
  uint8_t units = ams.trayUnitCount;
  // Font 2 is 16px tall but our AMS labels sit near the bottom edge of the
  // nominal zone, so their descender rows fall outside zoneH. Clear a few
  // extra rows so toggling between enhanced/default layouts doesn't leave
  // residue pixels below the new layout.
  tft.fillRect(0, zoneY, LY_W, zoneH + 7, CLR_BG);
#if HAS_TOUCH_ZONES
  touchZonesClearId(TZ_AMS_UNIT);
#endif
  if (units == 0 || units > AMS_TRAY_UNITS) return;

  // A lone AMS unit doesn't need an "AMS A" caption - drop it and grow the
  // bars into the reclaimed band (portrait only; landscape is drawAmsZone).
  const bool singleAms = (units == 1);

  const int16_t usableW = LY_W - 2 * LY_AMS_MARGIN;

  // For 1-AMS enhanced view there's ~114px of horizontal slack, so widen the
  // inter-bar gap to avoid a cramped look. 2-AMS extras already fills the row,
  // so stay at the default.
  int16_t barGap = (showFilamentTypes && units == 1) ? 6 : LY_AMS_BAR_GAP;

  // Uniform group width: every group sized for AMS_TRAYS_PER_UNIT bars
  int16_t barW = (usableW - (units - 1) * LY_AMS_GROUP_GAP
                  - units * (AMS_TRAYS_PER_UNIT - 1) * barGap)
                 / (units * AMS_TRAYS_PER_UNIT);
  if (barW > barMaxW) barW = barMaxW;
  if (barW < 4) barW = 4;

  int16_t groupW = barW * AMS_TRAYS_PER_UNIT + (AMS_TRAYS_PER_UNIT - 1) * barGap;
  int16_t totalW = groupW * units + (units - 1) * LY_AMS_GROUP_GAP;
  int16_t startX = (LY_W - totalW) / 2;

  // Layout paths:
  //   normal:   bars centered in zone with AMS label below (offset LY_AMS_LABEL_OFFY)
  //   extras:   bars anchored at zoneY; filament-type row (font1) 3px below
  //             bars; AMS label (font2, same as default) a couple pixels lower
  //             so it reads as "label" rather than "caption".
  int16_t barY, typeY = 0, labelY = 0;
  if (showFilamentTypes) {
    barY = zoneY;
    if (singleAms) {
      // Lone unit: no "AMS A" caption - bars + type row fill the zone.
      barH  = zoneH - 3 - 11;     // 3px gap + ~11px filament-type row
      typeY = barY + barH + 3;
    } else {
      typeY  = barY + barH + 3;   // 2px lower than before so names breathe off the bar
      labelY = typeY + 13;        // 8px font1 type row + 5px gap before font2 label
    }
  } else {
    if (singleAms) {
      // Lone unit: no "AMS A" caption - bars own the whole zone (2px top pad
      // leaves room for the active-tray notch).
      barY = zoneY + 2;
      barH = zoneH - 4;
    } else {
      barY   = zoneY + (zoneH - barH - LY_AMS_LABEL_OFFY - 8) / 2;
      labelY = barY + barH + LY_AMS_LABEL_OFFY;
    }
  }

  for (uint8_t u = 0; u < units; u++) {
    int16_t groupX = startX + u * (groupW + LY_AMS_GROUP_GAP);
#if HAS_TOUCH_ZONES
    // Whole strip height, widened by half the group gap on each side.
    touchZoneSet(TZ_AMS_UNIT, u, groupX - LY_AMS_GROUP_GAP / 2, zoneY,
                 groupW + LY_AMS_GROUP_GAP, zoneH + 7);
#endif

    uint8_t tc = ams.units[u].trayCount;
    if (tc == 0) tc = AMS_TRAYS_PER_UNIT;

    // Center actual bars within the uniform group slot
    int16_t barsW = tc * barW + (tc - 1) * barGap;
    int16_t barsX = groupX + (groupW - barsW) / 2;

    for (uint8_t t = 0; t < tc; t++) {
      uint8_t trayIdx = u * AMS_TRAYS_PER_UNIT + t;
      int16_t bx = barsX + t * (barW + barGap);
      drawAmsTrayBarRounded(bx, barY, barW, barH,
                            ams.trays[trayIdx], trayIdx == ams.activeTray);

      if (showFilamentTypes) {
        const AmsTray& tray = ams.trays[trayIdx];
        char typeBuf[6];
        if (tray.present && tray.type[0]) {
          // Cap at 4 chars to guarantee fit under the 26/25px bars
          shortFilamentType(tray.type, typeBuf, sizeof(typeBuf), 4);
        } else {
          typeBuf[0] = '\0';
        }
        tft.setTextDatum(TC_DATUM);
        setFont(tft, FONT_SMALL);
        tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
        if (typeBuf[0]) {
          tft.drawString(typeBuf, bx + barW / 2, typeY);
        }
      }
    }

    if (!singleAms) {
      char label[64];
      if (!formatAmsSplitLabel(label, sizeof(label), ams, u))
        formatAmsLetterLabel(label, sizeof(label), u);
      tft.setTextDatum(TC_DATUM);
      bool sm = dispSettings.smallLabels;
      setFont(tft, sm ? FONT_SMALL : FONT_BODY);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      // Draw the unit label in full (no ellipsis), matching pre-#124 behavior so
      // short labels like "AMS A" are never clipped to "AMS.." in narrow groups.
      tft.drawString(label, groupX + groupW / 2, labelY + (showFilamentTypes ? 0 : 2));
    }
  }
}

// ---------------------------------------------------------------------------
//  Enhanced portrait AMS layout
//    - enabled when per-printer extras flag is on AND 1 or 2 AMS units
//    - draws wider tray bars (rectangular, not square) and a filament-type
//      label under each tray. For 3+ AMS the bars are too narrow for text
//      to fit cleanly, so we fall back to the default compact layout.
// ---------------------------------------------------------------------------
// Enhanced portrait AMS is used when there is enough horizontal room for
// readable filament-type labels under each tray bar. Per-layout bar-width math:
//   240 wide (240x320): 4 trays * 3 AMS leaves ~16px per bar - labels collide
//   320 wide (320x480): 4 trays * 3 AMS leaves ~21px per bar - labels fit
// With 4+ units even 320 wide gets tight (<15px bars), so cap there.
static bool useEnhancedPortraitAms(const AmsState& ams) {
#if defined(DISPLAY_320x480)
  return ams.trayUnitCount >= 1 && ams.trayUnitCount <= 3;
#else
  return ams.trayUnitCount >= 1 && ams.trayUnitCount <= 2;
#endif
}

#else  // DISPLAY_480x480
// 480x480 (SenseCAP) does not implement the AMS bar visualizations (the helpers
// above are excluded). Provide a stub so the unguarded GAUGE_AMS_BARS call site
// in drawPrinting() and the exported declaration still link; AMS-bars simply
// isn't drawn on this profile. (This also fixes a pre-existing link break on
// main where the static drawAmsBarsGauge was referenced but never defined here.)
void drawAmsBarsGauge(int16_t, int16_t, int16_t, const AmsState&, uint8_t, bool) {}
#endif // !DISPLAY_480x480 (stateless AMS helpers)

#if defined(LAYOUT_HAS_AMS_STRIP)

static void drawAmsZone(const BambuState& s, bool force) {
  // --- Change detection ---
  bool landscape = isLandscape();
  bool enhanced = !landscape && useEnhancedPortraitAms(s.ams);

  // In landscape the right column also hosts the gcode-state badge — track
  // it so the badge refreshes on state transition even without a global
  // forceRedraw.
  static uint8_t  prevAmsGcodeStateId = 0xFF;
  static char     prevAmsGcodeStateText[16] = "";
  static uint32_t prevAmsErrorBadgeId = 0;
  // The error badge replaces the state word without gcode_state moving at all,
  // so its identity has to be part of this cache too.
  const uint32_t errorBadgeIdNow = errorBadgeId(s);
  bool badgeChanged = landscape && (prevAmsGcodeStateId != s.gcodeStateId ||
                                    prevAmsErrorBadgeId != errorBadgeIdNow ||
                                    strncmp(prevAmsGcodeStateText, s.gcodeState, 15) != 0);

  bool unitLayoutChanged = (s.ams.trayUnitCount != prevAmsUnitCount);
  for (uint8_t i = 0; i < AMS_TRAY_UNITS && !unitLayoutChanged; i++) {
    unitLayoutChanged = (s.ams.units[i].present != prevAmsUnitPresent[i]) ||
                        (s.ams.units[i].id != prevAmsUnitIds[i]) ||
                        (s.ams.units[i].trayCount != prevAmsUnitTrayCounts[i]);
  }

  bool amsChanged = force || badgeChanged || unitLayoutChanged;
  if (!amsChanged) {
    amsChanged = (s.ams.trayUnitCount != prevAmsUnitCount) ||
                 (s.ams.activeTray != prevAmsActive);
    if (!amsChanged) {
      for (uint8_t i = 0; i < s.ams.trayUnitCount * AMS_TRAYS_PER_UNIT && !amsChanged; i++) {
        amsChanged = (s.ams.trays[i].present != prevAmsTrayPresent[i]) ||
                     (s.ams.trays[i].colorRgb565 != prevAmsTrayColors[i]) ||
                     (s.ams.trays[i].remain != prevAmsTrayRemain[i]);
        if (!amsChanged && enhanced) {
          amsChanged = strncmp(s.ams.trays[i].type, prevAmsTrayTypes[i], 16) != 0;
        }
      }
    }
  }

  if (!amsChanged) return;
  markFrameDirty();

  prevAmsGcodeStateId = s.gcodeStateId;
  prevAmsErrorBadgeId = errorBadgeIdNow;
  strncpy(prevAmsGcodeStateText, s.gcodeState, 15);
  prevAmsGcodeStateText[15] = '\0';

  // Save state for next comparison (AMS trays)
  prevAmsUnitCount = s.ams.trayUnitCount;
  prevAmsActive    = s.ams.activeTray;
  for (uint8_t i = 0; i < AMS_TRAY_UNITS; i++) {
    prevAmsUnitPresent[i] = s.ams.units[i].present;
    prevAmsUnitIds[i] = s.ams.units[i].id;
    prevAmsUnitTrayCounts[i] = s.ams.units[i].trayCount;
  }
  for (uint8_t i = 0; i < AMS_MAX_TRAYS; i++) {
    prevAmsTrayPresent[i] = s.ams.trays[i].present;
    prevAmsTrayColors[i]  = s.ams.trays[i].colorRgb565;
    prevAmsTrayRemain[i]  = s.ams.trays[i].remain;
    strncpy(prevAmsTrayTypes[i], s.ams.trays[i].type, 15);
    prevAmsTrayTypes[i][15] = '\0';
  }

  uint8_t units = s.ams.trayUnitCount;

  if (landscape) {
    // =====================================================================
    //  LANDSCAPE: right column = status badge (top) + AMS strip (below)
    //  AMS groups stacked vertically, each group has VERTICAL bars
    //  side-by-side (same orientation as portrait / physical AMS).
    // =====================================================================
    // 0-2 AMS leaves room for the bottom bar to extend full 320px so the
    // AMS column ends higher (BOT_SHORT). 3-4 AMS keeps the bottom bar at
    // 240px and lets AMS run all the way down (BOT_FULL).
    const int16_t amsBot = landBottomBarFullWidth(units)
                           ? LY_LAND_AMS_BOT_SHORT
                           : LY_LAND_AMS_BOT_FULL;

    // --- Status badge (only when right column is active = units >= 1) ---
    // When units == 0 the header takes over the badge (right-aligned), so
    // skip drawing it here to avoid two badges colliding.
    if (units >= 1) {
      const uint16_t badgeColor = stateBadgeColor(s);
      const char*    badgeText  = stateBadgeText(s);

      const int16_t bx = LY_LAND_AMS_X - 4;
      const int16_t bw = LY_LAND_AMS_W + 8;
      tft.fillRect(bx, LY_LAND_BADGE_Y, bw, LY_LAND_BADGE_H, dispSettings.bgColor);

      tft.setTextColor(badgeColor, dispSettings.bgColor);
      // Dot + gap + label drawn as one group, centered in and clamped to the
      // cleared band. CANCELED overflows this column at FONT_BODY on 240x320,
      // and anything painted outside the band is never cleared again - it
      // strands over the gauge area on the next state change.
      const int16_t dotW = 6, gapW = 6;
      setFont(tft, FONT_BODY);
      int16_t tw = tft.textWidth(badgeText);
      if (tw + dotW + gapW > bw) {          // step down before truncating
        setFont(tft, FONT_SMALL);
        tw = tft.textWidth(badgeText);
      }
      char fit[24];
      const char* label = badgeText;
      if (tw + dotW + gapW > bw) {
        label = ellipsizeToWidth(tft, badgeText, bw - dotW - gapW, fit, sizeof(fit));
        tw = tft.textWidth(label);
      }
      const int16_t gx = LY_LAND_AMS_X + LY_LAND_AMS_W / 2 - (tw + dotW + gapW) / 2;
      tft.fillCircle(gx + dotW / 2, LY_LAND_BADGE_CY, dotW / 2, badgeColor);
      tft.setTextDatum(ML_DATUM);
      tft.drawString(label, gx + dotW + gapW, LY_LAND_BADGE_CY);
      tft.setTextDatum(MC_DATUM);           // restore what this block used to leave set
    }

    // --- AMS bars area ---
    // Only wipe the whole strip when the bar layout itself can have moved
    // (forced redraw or unit count changed). For same-layout updates each
    // tray repaints itself in-place without flicker.
    const bool layoutChanged = force || unitLayoutChanged;
    if (layoutChanged) {
      tft.fillRect(LY_LAND_AMS_X - 4, LY_LAND_AMS_TOP, LY_LAND_AMS_W + 8,
                   amsBot - LY_LAND_AMS_TOP, CLR_BG);
    }

#if HAS_TOUCH_ZONES
    if (units == 0 || units > AMS_TRAY_UNITS) touchZonesClearId(TZ_AMS_UNIT);
#endif
    if (units == 0 || units > AMS_TRAY_UNITS) return;

    const int16_t totalH = amsBot - LY_LAND_AMS_TOP;
    const int16_t groupGap = 6;
    const int16_t labelH = 16;  // font 2 label height below bars
    const int16_t barGap = 2;   // gap between bars

    // Find max tray count across units for bar width sizing
    uint8_t maxTC = 0;
    for (uint8_t u = 0; u < units; u++) {
      uint8_t tc = s.ams.units[u].trayCount;
      if (tc == 0) tc = AMS_TRAYS_PER_UNIT;
      if (tc > maxTC) maxTC = tc;
    }

    int16_t barW = (LY_LAND_AMS_W - (maxTC - 1) * barGap) / maxTC;
    if (barW > 16) barW = 16;
    if (barW < 4) barW = 4;

    // Calculate group height: bar height + label
    int16_t groupH = (totalH - (units - 1) * groupGap) / units;
    int16_t barH = groupH - labelH;
    if (barH > 50) barH = 50;
    if (barH < 10) barH = 10;

    // Vertical centering
    int16_t actualGroupH = barH + labelH;
    int16_t totalUsed = actualGroupH * units + (units - 1) * groupGap;
    int16_t startY = LY_LAND_AMS_TOP + (totalH - totalUsed) / 2;

#if HAS_TOUCH_ZONES
    // Tap targets: the column split evenly per unit - bigger than the bars.
    touchZonesClearId(TZ_AMS_UNIT);
    for (uint8_t u = 0; u < units; u++)
      touchZoneSet(TZ_AMS_UNIT, u, LY_LAND_AMS_X - 4, LY_LAND_AMS_TOP + u * totalH / units,
                   LY_LAND_AMS_W + 8, totalH / units);
#endif

    for (uint8_t u = 0; u < units; u++) {
      uint8_t tc = s.ams.units[u].trayCount;
      if (tc == 0) tc = AMS_TRAYS_PER_UNIT;

      int16_t actualGroupW = barW * tc + (tc - 1) * barGap;
      int16_t barsX = LY_LAND_AMS_X + (LY_LAND_AMS_W - actualGroupW) / 2;
      int16_t gy = startY + u * (actualGroupH + groupGap);

      for (uint8_t t = 0; t < tc; t++) {
        uint8_t trayIdx = u * AMS_TRAYS_PER_UNIT + t;
        int16_t bx = barsX + t * (barW + barGap);
        // Use the same rounded helper as the portrait refresh — rounded
        // shell, remain-fill, white outline + red notch on the active tray.
        drawAmsTrayBarRounded(bx, gy, barW, barH,
                              s.ams.trays[trayIdx], trayIdx == s.ams.activeTray);
      }

      // AMS label below bars
      char label[64];
      if (!formatAmsSplitLabel(label, sizeof(label), s.ams, u))
        formatAmsLetterLabel(label, sizeof(label), u);
      tft.setTextDatum(TC_DATUM);
      bool sm = dispSettings.smallLabels;
      setFont(tft, sm ? FONT_SMALL : FONT_BODY);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      // Full draw (no ellipsis), pre-#124 behavior - see drawAmsStrip note above.
      tft.drawString(label, LY_LAND_AMS_X + LY_LAND_AMS_W / 2, gy + barH + 1);
    }

  } else if (enhanced) {
    // Portrait enhanced layout: wider tray bars + filament-type labels.
    if (dispSettings.amsTrayTypes) {
      drawAmsStrip(s.ams, LY_AMS_Y, LY_AMS_H, LY_AMS_BAR_H,
                   LY_AMS_BAR_MAX_W_EXTRAS, /*showFilamentTypes=*/true);
    } else {
      // Labels off (user choice): reclaim the type-row height by growing the
      // bars to fill the zone, leaving room only for the AMS caption beneath.
      // Caption height is read from the active label font so this adapts across
      // layouts (240x320 / 320x480) and the smallLabels toggle. drawAmsStrip's
      // non-types path centers these taller bars and drops the caption below.
      setFont(tft, dispSettings.smallLabels ? FONT_SMALL : FONT_BODY);
      int16_t capH = tft.fontHeight();
      int16_t tallBarH = LY_AMS_H - LY_AMS_LABEL_OFFY - capH - 2;
      if (tallBarH < LY_AMS_BAR_H) tallBarH = LY_AMS_BAR_H;  // never shrink below default
      drawAmsStrip(s.ams, LY_AMS_Y, LY_AMS_H, tallBarH,
                   LY_AMS_BAR_MAX_W_EXTRAS, /*showFilamentTypes=*/false);
    }
  } else {
    drawAmsStrip(s.ams, LY_AMS_Y, LY_AMS_H, LY_AMS_BAR_H);
  }
}

#endif // LAYOUT_HAS_AMS_STRIP

// ---------------------------------------------------------------------------
//  Helper: draw battery icon (vertical) at (x, y) with fill from bottom.
//  Footprint is LY_BAT_W x LY_BAT_H - it used to be a hardcoded 8x16, which
//  left an unscaled glyph mis-centred in a 2x box on the 480 round profile.
//  At 1x the derived numbers reproduce the old drawing exactly.
// ---------------------------------------------------------------------------
static void drawBatteryIconOnly(int16_t x, int16_t y, uint8_t pct) {
  uint16_t fg;
  if (pct < 20) fg = CLR_RED;
  else if (pct < 50) fg = CLR_YELLOW;
  else fg = CLR_GREEN;

  bool blank = false;
  if (Battery::isCritical()) {
    blank = ((millis() / 500) & 1) != 0;
  }

  const int16_t w    = LY_BAT_W;
  const int16_t h    = LY_BAT_H;
  const int16_t nubH = h / 8;          // 2 at 1x
  const int16_t bw   = LY_SC(1);       // outline thickness
  const int16_t inX  = x + bw;
  const int16_t inY  = y + nubH + bw;
  const int16_t inW  = w - 2 * bw;
  const int16_t inH  = h - nubH - 2 * bw;

  uint16_t outline = blank ? CLR_BG : CLR_TEXT_DIM;
  tft.fillRect(x, y, w, h, CLR_BG);                       // clear footprint
  tft.fillRect(x + w / 4, y, w / 2, nubH, outline);       // top nub
  for (int16_t b = 0; b < bw; b++)                        // body outline
    tft.drawRect(x + b, y + nubH + b, w - 2 * b, h - nubH - 2 * b, outline);

  if (!blank) {
    int16_t levelH = (int16_t)(((uint16_t)inH * pct + 50) / 100);
    if (levelH > 0) {
      tft.fillRect(inX, inY + (inH - levelH), inW, levelH, fg);
    }
  }
}

// True when the battery icon should be rendered: hardware presence AND user
// has not disabled the indicator in the web UI.
static inline bool shouldShowBatteryIndicator() {
  return dispSettings.showBatteryIndicator && Battery::isPresent();
}

// ---------------------------------------------------------------------------
//  Helper: draw WiFi signal indicator OR battery indicator (replaces WiFi
//  on Waveshare boards when a battery is detected at boot).
// ---------------------------------------------------------------------------
static void drawWifiSignalIndicator(const BambuState& s, int16_t wifiY = LY_WIFI_Y) {
  if (shouldShowBatteryIndicator()) {
    int16_t iconY = wifiY - LY_BAT_H / 2;
    drawBatteryIconOnly(LY_WIFI_X, iconY, Battery::percent());
    char buf[8];
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)Battery::percent());
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
    tft.drawString(buf, LY_WIFI_X + LY_BAT_TEXT_X, wifiY);
    return;
  }
  drawIcon16(tft, LY_WIFI_X, wifiY - LY_ICON16 / 2, icon_wifi, CLR_TEXT_DIM);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  char wifiBuf[12];
  snprintf(wifiBuf, sizeof(wifiBuf), "%ddBm", s.wifiSignal);
  tft.drawString(wifiBuf, LY_WIFI_X + LY_ICON16 + LY_SC(2), wifiY);
}

// ---------------------------------------------------------------------------
//  Helper: draw battery icon as a prefix BEFORE swatch+filament name (on
//  Waveshare boards). Returns x-offset to apply to swatch and text positions.
// ---------------------------------------------------------------------------
static int16_t drawBatteryPrefix(int16_t y) {
  if (!shouldShowBatteryIndicator()) return 0;
  int16_t iconY = y - LY_BAT_H / 2;
  drawBatteryIconOnly(LY_WIFI_X, iconY, Battery::percent());
  return LY_BAT_SHIFT_X;
}

// ---------------------------------------------------------------------------
//  Helper: gauge slot grid descriptor.
//
//  drawPrinting() supports three slot layouts that draw from three INDEPENDENT
//  per-printer arrays so each physical position has its own gauge type:
//    - 2x3 standard  (6 slots, cfg.gaugeSlots[0..5])              every mode
//    - 2x4 landscape (+2 slots, cfg.landscapeExtras[0..1])        landscape8Slots
//    - 3x3 portrait  (+3 slots, cfg.portraitExtras[0..2])         portrait9Slots
//                                                       (LY_PORT9_GAUGE_R only)
//
//  computeSlotGrid resolves which array each visible slot pulls from for the
//  current mode, so the printing-screen body just reads grid.types[si] and
//  grid.x/y[si] without caring about the storage layout. To add a new mode:
//  add a new PrinterConfig extras array, a new branch here, and a web-UI
//  section - the slot loop stays untouched.
// ---------------------------------------------------------------------------
struct SlotGrid {
  int16_t x[GAUGE_SLOT_MAX];
  int16_t y[GAUGE_SLOT_MAX];
  uint8_t types[GAUGE_SLOT_MAX];  // resolved gauge type per visible slot
  int16_t r;                       // per-mode gauge radius
  uint8_t count;                   // 6, 8, or 9 - upper bound for the slot loop
};

static void computeSlotGrid(SlotGrid& g, const PrinterConfig& cfg, bool landscape) {
  const bool eight = landscape && dispSettings.landscape8Slots;
#if defined(LY_PORT9_GAUGE_R)
  const bool nine  = !landscape && dispSettings.portrait9Slots;
#else
  const bool nine  = false;
#endif

  // Zero everything first so unused slots resolve to (0, 0)/EMPTY and skip.
  for (uint8_t i = 0; i < GAUGE_SLOT_MAX; i++) {
    g.x[i] = 0; g.y[i] = 0; g.types[i] = GAUGE_EMPTY;
  }

  // Slots 0-5 always come from the standard array, regardless of mode.
  for (uint8_t i = 0; i < GAUGE_SLOT_COUNT; i++) g.types[i] = cfg.gaugeSlots[i];

  if (eight) {
#if defined(LAYOUT_HAS_LANDSCAPE) && defined(LY_LAND8_COL1)
    const int16_t cs[4] = { LY_LAND8_COL1, LY_LAND8_COL2, LY_LAND8_COL3, LY_LAND8_COL4 };
    const int16_t rs[2] = { LY_LAND_ROW1,  LY_LAND_ROW2 };
    g.r = LY_GAUGE_R; g.count = 8;
    for (uint8_t row = 0; row < 2; row++)
      for (uint8_t col = 0; col < 4; col++) {
        g.x[row * 4 + col] = cs[col];
        g.y[row * 4 + col] = rs[row];
      }
    g.types[6] = cfg.landscapeExtras[0];
    g.types[7] = cfg.landscapeExtras[1];
    return;
#endif
  }
#if defined(LY_PORT9_GAUGE_R)
  if (nine) {
    const int16_t cs[3] = { LY_COL1, LY_COL2, LY_COL3 };
    const int16_t rs[3] = { LY_PORT9_ROW1, LY_PORT9_ROW2, LY_PORT9_ROW3 };
    g.r = LY_PORT9_GAUGE_R; g.count = 9;
    for (uint8_t row = 0; row < 3; row++)
      for (uint8_t col = 0; col < 3; col++) {
        g.x[row * 3 + col] = cs[col];
        g.y[row * 3 + col] = rs[row];
      }
    g.types[6] = cfg.portraitExtras[0];
    g.types[7] = cfg.portraitExtras[1];
    g.types[8] = cfg.portraitExtras[2];
    return;
  }
#endif

  // Default: 2x3, columns + rows pick portrait/landscape variant.
#if defined(LAYOUT_HAS_LANDSCAPE)
  const int16_t c0 = landscape ? LY_LAND_COL1 : LY_COL1;
  const int16_t c1 = landscape ? LY_LAND_COL2 : LY_COL2;
  const int16_t c2 = landscape ? LY_LAND_COL3 : LY_COL3;
  const int16_t r0 = landscape ? LY_LAND_ROW1 : LY_ROW1;
  const int16_t r1 = landscape ? LY_LAND_ROW2 : LY_ROW2;
#else
  const int16_t c0 = LY_COL1, c1 = LY_COL2, c2 = LY_COL3;
  const int16_t r0 = LY_ROW1, r1 = LY_ROW2;
#endif
  g.r = LY_GAUGE_R; g.count = 6;
  g.x[0]=c0; g.x[1]=c1; g.x[2]=c2; g.x[3]=c0; g.x[4]=c1; g.x[5]=c2;
  g.y[0]=r0; g.y[1]=r0; g.y[2]=r0; g.y[3]=r1; g.y[4]=r1; g.y[5]=r1;
}

// ---------------------------------------------------------------------------
//  Screen: Printing (main dashboard)
//  Layout: LED bar | header | 2x3 gauge grid | info line
// ---------------------------------------------------------------------------
#if BOARD_HAS_CAMERA
// ===========================================================================
//  Camera (#120): thumbnail tile + fullscreen. Source = P1/A1 chamber image
//  (~1280x720, 16:9). Tile shows a periodic still; fullscreen is live.
// ===========================================================================
static const float         CAM_SRC_W = 1280.0f;
static const float         CAM_SRC_H = 720.0f;
static const unsigned long CAM_TILE_INTERVAL_MS = 3000;  // periodic-still cadence
static unsigned long s_camTileLastMs  = 0;
static uint32_t      s_camTileLastFid = 0xFFFFFFFFu;

// Tile wants a redraw when a new still is due (cadence-throttled).
static bool cameraTileNeedsRedraw() {
  if (!cameraActive()) return false;
  const uint8_t* b; size_t l; uint32_t fid;
  if (!cameraGetLatestFrame(&b, &l, &fid)) return false;
  if (fid == s_camTileLastFid) return false;
  return (millis() - s_camTileLastMs) >= CAM_TILE_INTERVAL_MS;
}

void drawCameraGauge(int16_t cx, int16_t cy, int16_t radius, bool forceRedraw) {
  const int16_t box = radius * 2;
  const int16_t x0 = cx - radius, y0 = cy - radius;
  if (forceRedraw) tft.fillRect(x0 - 2, y0 - 2, box + 4, box + 4, dispSettings.bgColor);

  const uint8_t* buf; size_t len; uint32_t fid;
  if (cameraActive() && cameraGetLatestFrame(&buf, &len, &fid)) {
    const float sc = (float)box / CAM_SRC_W;          // contain by width (16:9)
    const int dw = (int)(CAM_SRC_W * sc), dh = (int)(CAM_SRC_H * sc);
    tft.fillRect(x0, y0, box, box, TFT_BLACK);        // viewport letterbox
    tft.drawJpg(buf, (uint32_t)len, cx - dw / 2, cy - dh / 2, 0, 0, 0, 0, sc, sc);
    s_camTileLastMs = millis();
    s_camTileLastFid = fid;
  } else {
    tft.fillRect(x0, y0, box, box, dispSettings.bgColor);
    tft.drawRect(x0, y0, box, box, dispSettings.trackColor);
    setFont(tft, FONT_SMALL);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(CLR_TEXT, dispSettings.bgColor);  // bright CAM label (hardcoded)
    tft.drawString(cameraActive() ? "..." : "CAM", cx, cy);
  }

  const bool sm = dispSettings.smallLabels;
  setFont(tft, sm ? FONT_SMALL : FONT_BODY);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(CLR_TEXT, dispSettings.bgColor);  // bright CAM label (hardcoded)
  tft.drawString("CAM", cx, cy + radius + (sm ? 3 : -1));
}

// Fullscreen live view: rotation-aware contain-fit, redraw on new frame only.
static void drawCameraFullscreen() {
  static uint32_t lastFid = 0xFFFFFFFFu;
  const uint8_t* buf; size_t len; uint32_t fid;
  if (!cameraGetLatestFrame(&buf, &len, &fid)) return;
  if (fid == lastFid) return;
  lastFid = fid;
  const float sw = tft.width(), sh = tft.height();
  float sc = sw / CAM_SRC_W;
  if (sh / CAM_SRC_H < sc) sc = sh / CAM_SRC_H;  // contain = min(wfit, hfit)
  const int dw = (int)(CAM_SRC_W * sc), dh = (int)(CAM_SRC_H * sc);
  tft.fillScreen(TFT_BLACK);
  tft.drawJpg(buf, (uint32_t)len, ((int)sw - dw) / 2, ((int)sh - dh) / 2, 0, 0, 0, 0, sc, sc);
  markFrameDirty();
}
#else
void drawCameraGauge(int16_t, int16_t, int16_t, bool) {}
#endif

// ---------------------------------------------------------------------------
//  Plate preview tile: the cloud job's plate thumbnail (the Cards one) filling
//  the gauge box. Self-gated like the clock widget: it is asked every frame and
//  repaints only when the pixels, or whether there are any, change.
// ---------------------------------------------------------------------------
struct PlateTileCache { int16_t cx, cy; uint8_t slot; bool have; uint32_t gen; };
static PlateTileCache s_plateTiles[GAUGE_SLOT_MAX];

static void drawPlateGauge(int16_t cx, int16_t cy, int16_t radius, uint8_t slot, bool fr) {
  const int16_t box = radius * 2;
  const int16_t x0 = cx - radius, y0 = cy - radius;
  const uint16_t* px = nullptr;
  uint32_t gen = 0;
  const bool have = thumbGetSlot(slot, box, dispSettings.bgColor, &px, &gen);

  PlateTileCache* c = &s_plateTiles[0];     // keyed by position; (0,0) = unused
  for (auto& e : s_plateTiles) {
    if (e.cx == cx && e.cy == cy) { c = &e; break; }
    if (e.cx == 0 && e.cy == 0) { c = &e; break; }
  }
  const bool same = c->cx == cx && c->cy == cy && c->slot == slot && c->have == have &&
                    (!have || c->gen == gen);
  if (!fr && same) return;
  *c = {cx, cy, slot, have, gen};

  if (have) {
    tft.pushImage(x0, y0, box, box, (const lgfx::swap565_t*)px);
  } else {
    tft.fillRect(x0, y0, box, box, dispSettings.bgColor);
    tft.drawRect(x0, y0, box, box, dispSettings.trackColor);
    setFont(tft, FONT_SMALL);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(CLR_TEXT_DIM, dispSettings.bgColor);
    tft.drawString("--", cx, cy);
  }
  markFrameDirty();
  if (!fr) return;                          // the label only goes with a full tile draw

  const bool sm = dispSettings.smallLabels;
  setFont(tft, sm ? FONT_SMALL : FONT_BODY);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(CLR_TEXT, dispSettings.bgColor);
  tft.drawString("Plate", cx, cy + radius + (sm ? 3 : -1));
}

// ---------------------------------------------------------------------------
//  Shared configurable-slot tile dispatcher. Used by the split screen (both
//  bands, smooth=false - the global smooth floats can only track one printer)
//  and by the round Rim skin's mini gauges (smooth=true - they always render
//  the currently displayed printer). Mirrors the per-type change detection of
//  drawPrinting()'s slot loop; drawPrinting keeps its own inline copy because
//  it also owns airduct label invalidation and AMS-view slot skipping.
// ---------------------------------------------------------------------------
bool gaugeTileValueChanged(uint8_t gt, const BambuState& s, const BambuState& p) {
  switch (gt) {
    case GAUGE_PROGRESS:      return s.progress != p.progress || s.remainingMinutes != p.remainingMinutes;
    // Dual nozzle also flips this tile's label between "Nozzle R" and "Nozzle L",
    // so a side switch at a steady temperature still needs a repaint.
    case GAUGE_NOZZLE:        return s.nozzleTemp != p.nozzleTemp || s.nozzleTarget != p.nozzleTarget ||
                                     s.dualNozzle != p.dualNozzle || s.activeNozzle != p.activeNozzle;
    case GAUGE_NOZZLE_RIGHT:  return s.nozzleTempN[0] != p.nozzleTempN[0] || s.nozzleTargetN[0] != p.nozzleTargetN[0];
    case GAUGE_NOZZLE_LEFT:   return s.nozzleTempN[1] != p.nozzleTempN[1] || s.nozzleTargetN[1] != p.nozzleTargetN[1];
    case GAUGE_BED:           return s.bedTemp != p.bedTemp || s.bedTarget != p.bedTarget;
    case GAUGE_PART_FAN:      return s.coolingFanPct != p.coolingFanPct;
    case GAUGE_AUX_FAN:       return s.auxFanPct != p.auxFanPct;
    case GAUGE_AUX_FAN_RIGHT: return s.auxFanRightPct != p.auxFanRightPct;
    case GAUGE_CHAMBER_FAN:   return s.chamberFanPct != p.chamberFanPct;
    case GAUGE_EXHAUST_FAN:   return s.exhaustFanPct != p.exhaustFanPct;
    case GAUGE_CHAMBER_TEMP:  return s.chamberTemp != p.chamberTemp;
    case GAUGE_HEATBREAK:     return s.heatbreakFanPct != p.heatbreakFanPct;
    case GAUGE_CLOCK:         return true;   // text cache gates the actual redraw
    case GAUGE_POWER:         return true;   // watts live outside BambuState
    case GAUGE_CAMERA:        return false;  // tile draws on its own cadence, not per-value
    case GAUGE_PLATE:         return true;   // thumb lives outside BambuState; the tile gates itself
    case GAUGE_LAYER:         return s.layerNum != p.layerNum || s.totalLayers != p.totalLayers;
    default: break;
  }
  if (gt >= GAUGE_AMS_HUM_1 && gt <= GAUGE_AMS_HUM_4) {
    uint8_t ui = gt - GAUGE_AMS_HUM_1;
    const AmsUnit& cu = s.ams.units[ui]; const AmsUnit& pu = p.ams.units[ui];
    return cu.humidityRaw != pu.humidityRaw || cu.humidity != pu.humidity || cu.present != pu.present ||
           amsUnitDrying(s.ams, ui) != amsUnitDrying(p.ams, ui);
  }
  if (gt >= GAUGE_AMS_TEMP_1 && gt <= GAUGE_AMS_TEMP_4) {
    uint8_t ui = gt - GAUGE_AMS_TEMP_1;
    const AmsUnit& cu = s.ams.units[ui]; const AmsUnit& pu = p.ams.units[ui];
    return cu.temp != pu.temp || cu.present != pu.present;
  }
  if ((gt >= GAUGE_AMS_FILAMENT_1 && gt <= GAUGE_AMS_FILAMENT_4) ||
      (gt >= GAUGE_AMS_BARS_1 && gt <= GAUGE_AMS_BARS_4)) {
    const bool isBars = (gt >= GAUGE_AMS_BARS_1);
    uint8_t ui = isBars ? (gt - GAUGE_AMS_BARS_1) : (gt - GAUGE_AMS_FILAMENT_1);
    if (s.ams.present != p.ams.present || s.ams.trayUnitCount != p.ams.trayUnitCount) return true;
    const AmsUnit& cu = s.ams.units[ui]; const AmsUnit& pu = p.ams.units[ui];
    // humidityRaw as well as the legacy level: the filament tile tints its
    // humidity dot through amsHumidityColor(), which prefers the raw RH when
    // it is 1..100. A drift across a threshold (35/50/65) recolors the tile
    // while the coarse level stays put.
    if (cu.present != pu.present ||
        (!isBars && (cu.humidity != pu.humidity || cu.humidityRaw != pu.humidityRaw)) ||
        cu.trayCount != pu.trayCount) return true;
    if (isBars && s.ams.activeTray != p.ams.activeTray) return true;
    for (int tr = 0; tr < AMS_TRAYS_PER_UNIT; tr++) {
      int idx = ui * AMS_TRAYS_PER_UNIT + tr;
      const AmsTray& ct = s.ams.trays[idx]; const AmsTray& pt = p.ams.trays[idx];
      if (ct.present != pt.present || ct.colorRgb565 != pt.colorRgb565 ||
          ct.remain != pt.remain || ct.weightG != pt.weightG ||
          (!isBars && strcmp(ct.type, pt.type) != 0)) return true;
    }
    return false;
  }
  return false;
}

// True while this gauge type's own smoother is still interpolating. The Ready
// and Print Complete screens need this rather than tickGaugeSmooth()'s return
// value: that one aggregates every smoother, so a settling hidden fan would
// repaint a steady slot - and repaint an AMS bars tile at the animation tick.
static bool gaugeTypeAnimating(uint8_t gt, const BambuState& s) {
  // Not named EPS: xtensa's specreg.h defines that as a register number.
  const float ANIM_EPS = 0.01f;
  switch (gt) {
    case GAUGE_NOZZLE:        return fabsf(smoothNozzleTemp    - s.nozzleTemp)            > ANIM_EPS;
    case GAUGE_NOZZLE_RIGHT:  return fabsf(smoothNozzleTempN[0] - s.nozzleTempN[0])       > ANIM_EPS;
    case GAUGE_NOZZLE_LEFT:   return fabsf(smoothNozzleTempN[1] - s.nozzleTempN[1])       > ANIM_EPS;
    case GAUGE_BED:           return fabsf(smoothBedTemp       - s.bedTemp)               > ANIM_EPS;
    case GAUGE_CHAMBER_TEMP:  return fabsf(smoothChamberTemp   - s.chamberTemp)           > ANIM_EPS;
    case GAUGE_PART_FAN:      return fabsf(smoothPartFan     - (float)s.coolingFanPct)    > ANIM_EPS;
    case GAUGE_AUX_FAN:       return fabsf(smoothAuxFan      - (float)s.auxFanPct)        > ANIM_EPS;
    case GAUGE_AUX_FAN_RIGHT: return fabsf(smoothAuxRightFan - (float)s.auxFanRightPct)   > ANIM_EPS;
    case GAUGE_CHAMBER_FAN:   return fabsf(smoothChamberFan  - (float)s.chamberFanPct)    > ANIM_EPS;
    case GAUGE_EXHAUST_FAN:   return fabsf(smoothExhaustFan  - (float)s.exhaustFanPct)    > ANIM_EPS;
    case GAUGE_HEATBREAK:     return fabsf(smoothHeatbreakFan - (float)s.heatbreakFanPct) > ANIM_EPS;
    default: return false;   // every other type renders straight from the value
  }
}

// Draws the two configurable slots the Ready and Print Complete screens share.
// Handles the type-change wipe: a layout saved from the web UI does not force a
// redraw, so each screen keeps its own cache (0xFF = draw everything first time).
// The clear is a square plus the label band, not a circle - AMS bars and
// filament tiles paint into the corners of the slot box.
// Returns true when anything was painted, and reports through animatingOut
// whether either slot still needs the fast animation tick.
// prevAirduct is caller-owned for the same reason prevTypes is: the Ready and
// Print Complete screens each keep their own cache, and a file-scope static
// would let whichever screen ran first swallow the change.
static bool drawIdlePairSlots(const PrinterConfig& cfg, const BambuState& s,
                              int16_t leftX, int16_t rightX, int16_t cy, int16_t r,
                              uint8_t* prevTypes, uint32_t* prevAirduct, bool fr,
                              bool* animatingOut) {
  const int16_t xs[IDLE_SLOT_COUNT] = { leftX, rightX };
  bool drew = false, anim = false;
  // GAUGE_AUX_FAN and GAUGE_CHAMBER_FAN pick their default label from
  // s.airductFuncs (Aux vs L.Aux, Chamber vs Exhaust). The mask starts at 0 and
  // only fills in on the first pushall carrying device.airduct.parts, so a
  // label drawn on boot would stick: drawFanGauge repaints the label only
  // inside its gaugeTextChanged() guard, which watches the percentage, and an
  // idle chamber fan sits at 0 forever. Force those tiles through a full
  // redraw when the mask moves (once per session in practice). Mirrors the
  // printing grid's own invalidation.
  const bool airductChanged = (*prevAirduct != s.airductFuncs);
  *prevAirduct = s.airductFuncs;
  for (uint8_t i = 0; i < IDLE_SLOT_COUNT; i++) {
    uint8_t gt = cfg.idleSlots[i];
    if (gt >= GAUGE_TYPE_COUNT) gt = GAUGE_EMPTY;
    const bool labelStale = airductChanged &&
                            (gt == GAUGE_AUX_FAN || gt == GAUGE_CHAMBER_FAN);
    const bool typeChanged = (gt != prevTypes[i]);
    if (typeChanged) {
      if (!fr) {
        const int16_t clearSz = r * 2 + LY_SC(4);   // == drawGaugeLabel maxW
        tft.fillRect(xs[i] - r - LY_SC(2), cy - r - LY_SC(2), clearSz, clearSz,
                     dispSettings.bgColor);
        const bool sm = dispSettings.smallLabels;
        const int16_t labelY = cy + r + (sm ? LY_SC(3) : LY_SC(-1));
        const int16_t lh = sm ? LY_SC(18) : LY_SC(24);
        tft.fillRect(xs[i] - r - LY_SC(2), labelY - lh / 2, clearSz, lh,
                     dispSettings.bgColor);
      }
      prevTypes[i] = gt;
      drew = true;
    }
    const bool slotAnim = gaugeTypeAnimating(gt, s);
    if (slotAnim) anim = true;
    if (fr || typeChanged || labelStale || slotAnim ||
        gaugeTileValueChanged(gt, s, prevState)) {
      // labelStale forces the full-redraw path: drawGaugeLabel() clears its own
      // band, so no separate wipe is needed for the wider replacement string.
      drawGaugeTile(gt, s, rotState.displayIndex, xs[i], cy, r, LY_GAUGE_T,
                    fr || typeChanged || labelStale, true);
      drew = true;
    }
  }
  if (animatingOut) *animatingOut = anim;
  return drew;
}

// Reuses the shared gauge primitives. smooth=false: arcs snap to value (split -
// the global smooth floats cannot serve two printers). Power uses slotIndex so
// each caller reports its own plug.
void drawGaugeTile(uint8_t gt, const BambuState& s, uint8_t slotIndex,
                   int16_t cx, int16_t cy, int16_t r, int16_t t, bool fr,
                   bool smooth) {
  switch (gt) {
    case GAUGE_PROGRESS:
      drawProgressArc(tft, cx, cy, r, t, s.progress, s.progress, s.remainingMinutes, fr);
      break;
    case GAUGE_NOZZLE:
      drawTempGauge(tft, cx, cy, r, s.nozzleTemp, s.nozzleTarget, (float)dispSettings.nozzleScaleMax,
                    dispSettings.nozzle.arc, nozzleLabel(s), nullptr, fr,
                    &dispSettings.nozzle, smooth ? smoothNozzleTemp : -1.0f);
      break;
    case GAUGE_NOZZLE_RIGHT:
      drawTempGauge(tft, cx, cy, r, s.nozzleTempN[0], s.nozzleTargetN[0], (float)dispSettings.nozzleScaleMax,
                    dispSettings.nozzle.arc, nozzleSideLabel('R'), nullptr, fr,
                    &dispSettings.nozzle, smooth ? smoothNozzleTempN[0] : -1.0f);
      break;
    case GAUGE_NOZZLE_LEFT:
      drawTempGauge(tft, cx, cy, r, s.nozzleTempN[1], s.nozzleTargetN[1], (float)dispSettings.nozzleScaleMax,
                    dispSettings.nozzle.arc, nozzleSideLabel('L'), nullptr, fr,
                    &dispSettings.nozzle, smooth ? smoothNozzleTempN[1] : -1.0f);
      break;
    case GAUGE_BED:
      drawTempGauge(tft, cx, cy, r, s.bedTemp, s.bedTarget, (float)dispSettings.bedScaleMax,
                    dispSettings.bed.arc, gaugeLabelOr(gaugeLabels.bed, "Bed"), nullptr, fr,
                    &dispSettings.bed, smooth ? smoothBedTemp : -1.0f);
      break;
    case GAUGE_PART_FAN:
      drawFanGauge(tft, cx, cy, r, s.coolingFanPct, dispSettings.partFan.arc,
                   gaugeLabelOr(gaugeLabels.partFan, "Part"), fr,
                   &dispSettings.partFan, smooth ? smoothPartFan : -1.0f);
      break;
    case GAUGE_AUX_FAN:
      drawFanGauge(tft, cx, cy, r, s.auxFanPct, dispSettings.auxFan.arc,
                   gaugeLabelOr(gaugeLabels.auxFan, (s.airductFuncs & (1u << 6)) ? "L.Aux" : "Aux"), fr,
                   &dispSettings.auxFan, smooth ? smoothAuxFan : -1.0f);
      break;
    case GAUGE_AUX_FAN_RIGHT:
      drawFanGauge(tft, cx, cy, r, s.auxFanRightPct, dispSettings.auxFanRight.arc,
                   gaugeLabelOr(gaugeLabels.auxFanRight, "R.Aux"), fr,
                   &dispSettings.auxFanRight, smooth ? smoothAuxRightFan : -1.0f);
      break;
    case GAUGE_CHAMBER_FAN:
      drawFanGauge(tft, cx, cy, r, s.chamberFanPct, dispSettings.chamberFan.arc,
                   gaugeLabelOr(gaugeLabels.chamberFan, chamberFanDefaultLabel(s)), fr,
                   &dispSettings.chamberFan, smooth ? smoothChamberFan : -1.0f);
      break;
    case GAUGE_EXHAUST_FAN:
      drawFanGauge(tft, cx, cy, r, s.exhaustFanPct, dispSettings.exhaustFan.arc,
                   gaugeLabelOr(gaugeLabels.exhaustFan, "Exhaust"), fr,
                   &dispSettings.exhaustFan, smooth ? smoothExhaustFan : -1.0f);
      break;
    case GAUGE_CHAMBER_TEMP:
      drawTempGauge(tft, cx, cy, r, s.chamberTemp, 0.0f, (float)dispSettings.chamberScaleMax,
                    dispSettings.chamberTemp.arc, gaugeLabelOr(gaugeLabels.chamberTemp, "Chamber"), nullptr, fr,
                    &dispSettings.chamberTemp, smooth ? smoothChamberTemp : -1.0f);
      break;
    case GAUGE_HEATBREAK:
      drawFanGauge(tft, cx, cy, r, s.heatbreakFanPct, dispSettings.heatbreak.arc,
                   gaugeLabelOr(gaugeLabels.heatbreak, "HBreak"), fr,
                   &dispSettings.heatbreak, smooth ? smoothHeatbreakFan : -1.0f);
      break;
    case GAUGE_CLOCK:
      drawClockWidget(tft, cx, cy, r, t, fr);
      break;
    case GAUGE_LAYER:
      drawLayerGauge(tft, cx, cy, r, t, s.layerNum, s.totalLayers, fr);
      break;
    case GAUGE_POWER:
      drawPowerGauge(tft, cx, cy, r, tasmotaGetWattsForSlot(slotIndex),
                     tasmotaIsActiveForSlot(slotIndex), gaugeLabelOr(gaugeLabels.power, "Power"), fr);
      break;
    case GAUGE_CAMERA:
      drawCameraGauge(cx, cy, r, fr);  // inert placeholder when not streaming
      break;
    case GAUGE_PLATE:
      drawPlateGauge(cx, cy, r, slotIndex, fr);
      break;
    case GAUGE_EMPTY:
      if (fr) tft.fillCircle(cx, cy, r + 2, CLR_BG);
      break;
    default: {
#if HAS_TOUCH_ZONES
      if (fr) touchZoneAmsGauge(gt, cx, cy, r);
#endif
      char amsLbl[64];
      if (gt >= GAUGE_AMS_HUM_1 && gt <= GAUGE_AMS_HUM_4) {
        uint8_t ui = gt - GAUGE_AMS_HUM_1;
        const AmsUnit& u = s.ams.units[ui];
        formatAmsNumberLabel(amsLbl, sizeof(amsLbl), ui);
        drawHumidityGauge(tft, cx, cy, r, u.humidityRaw, u.humidity, u.present,
                          amsUnitDrying(s.ams, ui), amsLbl, fr);
      } else if (gt >= GAUGE_AMS_TEMP_1 && gt <= GAUGE_AMS_TEMP_4) {
        uint8_t ui = gt - GAUGE_AMS_TEMP_1;
        const AmsUnit& u = s.ams.units[ui];
        formatAmsNumberLabel(amsLbl, sizeof(amsLbl), ui);
        drawTempGauge(tft, cx, cy, r, u.present ? u.temp : 0, 0, (float)dispSettings.chamberScaleMax,
                      dispSettings.chamberTemp.arc, amsLbl, nullptr, fr, &dispSettings.chamberTemp);
      } else if (gt >= GAUGE_AMS_FILAMENT_1 && gt <= GAUGE_AMS_FILAMENT_4) {
        uint8_t ui = gt - GAUGE_AMS_FILAMENT_1;
        drawAmsFilamentAllGauge(tft, cx, cy, r, t, s.ams, ui, fr);
      } else if (gt >= GAUGE_AMS_BARS_1 && gt <= GAUGE_AMS_BARS_4) {
        uint8_t ui = gt - GAUGE_AMS_BARS_1;
        drawAmsBarsGauge(cx, cy, r, s.ams, ui, fr);
      } else if (fr) {
        tft.fillCircle(cx, cy, r + 2, CLR_BG);
      }
    } break;
  }
}

// ---------------------------------------------------------------------------
//  Shared finish-time line
// ---------------------------------------------------------------------------
//  Used by the printing screen, the split bands, the round print skins and the
//  drying screen, so it MUST live outside the DISPLAY_IS_ROUND block below -
//  square builds and display_split.cpp link against it too.
// ---------------------------------------------------------------------------
uint16_t formatEtaLine(uint16_t remainingMin, uint8_t mode, bool labelRemaining,
                       int16_t maxW, char* buf, size_t n) {
  // Use time() directly - avoids the getLocalTime() race with timeout 0. Once
  // NTP syncs the RTC keeps running, so latch it: a momentary dip must not flip
  // the whole UI back to durations.
  static bool ntpSynced = false;
  time_t nowEpoch = time(nullptr);
  struct tm now;
  localtime_r(&nowEpoch, &now);
  if (now.tm_year > (2020 - 1900)) ntpSynced = true;

  const uint16_t h = remainingMin / 60;
  const uint16_t m = remainingMin % 60;

  // Duration form, and the terminal fallback of every step-down path below.
  // The width fit-down lives INSIDE it on purpose: tight sectors (round Speedo,
  // ~130 px at FONT_BODY) cannot take the labelled form ("Remaining: 2h 05m" is
  // 146 px), and dropping the word is better than painting outside the band
  // drawCurvedString() clears. Every route to a duration must get that check -
  // the pre-NTP path most of all, since that is the state right after boot.
  //
  // Every form returns dispSettings.etaColor (#163). One knob for the whole
  // line on purpose: the duration is the same fact in a different notation, and
  // a color that only appears in one of the three timeDisplayMode settings
  // looks broken to anyone who is not using that mode.
  auto duration = [&]() -> uint16_t {
    if (labelRemaining) snprintf(buf, n, "Remaining: %dh %02dm", h, m);
    else                snprintf(buf, n, "%dh %02dm", h, m);
    if (maxW > 0 && labelRemaining && tft.textWidth(buf) > maxW)
      snprintf(buf, n, "%dh %02dm", h, m);
    return dispSettings.etaColor;
  };

  if (!ntpSynced) return duration();
  if (mode == 1)  return duration();

  time_t etaEpoch = nowEpoch + (time_t)remainingMin * 60;
  struct tm e;
  localtime_r(&etaEpoch, &e);
  const bool crossDay = (e.tm_yday != now.tm_yday) || (e.tm_year != now.tm_year);

  int eh = e.tm_hour;
  const char* ampm = "";
  if (!netSettings.use24h) {
    ampm = eh < 12 ? "AM" : "PM";
    eh %= 12;
    if (eh == 0) eh = 12;
  }

  auto clockOnly = [&]() -> uint16_t {
    if (crossDay) {
      if (netSettings.use24h)
        snprintf(buf, n, "ETA: %02d.%02d. %02d:%02d",
                 e.tm_mday, e.tm_mon + 1, eh, e.tm_min);
      else
        snprintf(buf, n, "ETA: %02d/%02d %d:%02d%s",
                 e.tm_mon + 1, e.tm_mday, eh, e.tm_min, ampm);
    } else {
      if (netSettings.use24h) snprintf(buf, n, "ETA: %02d:%02d", eh, e.tm_min);
      else                    snprintf(buf, n, "ETA: %d:%02d %s", eh, e.tm_min, ampm);
    }
    return dispSettings.etaColor;
  };

  // Both values on one line. The "ETA:" prefix is dropped - a clock time sitting
  // next to a duration needs no label, and the width buys the second value.
  // Separator is U+00B7 MIDDLE DOT, which the bundled VLW pack carries.
  auto both = [&]() -> uint16_t {
    char t[24];
    if (crossDay) {
      if (netSettings.use24h)
        snprintf(t, sizeof(t), "%02d.%02d. %02d:%02d",
                 e.tm_mday, e.tm_mon + 1, eh, e.tm_min);
      else
        snprintf(t, sizeof(t), "%02d/%02d %d:%02d%s",
                 e.tm_mon + 1, e.tm_mday, eh, e.tm_min, ampm);
    } else {
      if (netSettings.use24h) snprintf(t, sizeof(t), "%02d:%02d", eh, e.tm_min);
      else                    snprintf(t, sizeof(t), "%d:%02d%s", eh, e.tm_min, ampm);
    }
    snprintf(buf, n, "%s \xC2\xB7 %dh%02dm", t, h, m);
    return dispSettings.etaColor;
  };

  uint16_t clr = (mode == 2) ? both() : clockOnly();
  if (maxW > 0 && tft.textWidth(buf) > maxW) {
    // Step down to the most compact form that fits: both -> clock -> duration.
    if (mode == 2) {
      clr = clockOnly();
      if (tft.textWidth(buf) <= maxW) return clr;
    }
    clr = duration();   // strips its own label when even that overflows
  }
  return clr;
}

// ---------------------------------------------------------------------------
//  Finished screen headline
// ---------------------------------------------------------------------------
//  Sits beside formatEtaLine() - outside the DISPLAY_IS_ROUND block below - so
//  the round finished screen links against it too.
// ---------------------------------------------------------------------------
void drawFinishHeadline(int16_t cx, int16_t y, int16_t maxW, const BambuState& s) {
  static const char* kMsg = "Print Complete!";
  // Shorter wording, used only when the full headline plus the timestamp still
  // overflows the budget at the small font (the round 240 screen in 12h mode:
  // 213 px vs a 190 px rim-safe span). Keeping the time is worth more there
  // than the longer phrasing, and it is the last step before the time is cut.
  static const char* kMsgShort = "Completed";

  // Empty when the user turned the timestamp off, or when the print finished
  // before NTP had a valid clock.
  char clock[16];
  formatFinishClock(clock, sizeof(clock), s);

  char buf[40];
  if (clock[0] == '\0') {
    setFont(tft, LY_F_LARGE);
    tft.drawString(kMsg, cx, y);
    return;
  }

  // Step down until it fits: full wording large -> full wording small ->
  // short wording small -> no time, back to the full wording at full size.
  // The message itself always renders on every layout profile.
  snprintf(buf, sizeof(buf), "%s @ %s", kMsg, clock);
  setFont(tft, LY_F_LARGE);
  if (maxW > 0 && tft.textWidth(buf) > maxW) {
    setFont(tft, LY_F_BODY);
    if (tft.textWidth(buf) > maxW) {
      snprintf(buf, sizeof(buf), "%s @ %s", kMsgShort, clock);
      if (tft.textWidth(buf) > maxW) {
        strlcpy(buf, kMsg, sizeof(buf));
        setFont(tft, LY_F_LARGE);
      }
    }
  }
  tft.drawString(buf, cx, y);
}

#if DISPLAY_IS_ROUND
// ===========================================================================
//  Round display (GC9A01): printing screen. Three skins selectable from the
//  web UI (dispSettings.roundSkin): Rim (default), Speedo, Rings. All are
//  fixed layouts — no header, LED bar, AMS strip, bottom bar or configurable
//  slot grid; those all live outside the inscribed circle.
// ===========================================================================

// Compose the ETA / Remaining / alert line shared by the round skins.
// Returns the text color. Logic matches the square printing screen's ETA zone.
//
// maxW is the caller's clear-band width and measureFont the widest font it may
// end up drawing with. The curved skins need this because drawCurvedString()
// clears a fixed sector but lays glyphs out over the string's full width with no
// clamp, so anything longer paints outside the cleared band and leaves ghosts -
// Speedo's sector is only ~131px, which the labelled "Remaining: 2h 05m" form
// (146px at FONT_BODY) already overflows today. Rings draws straight but into a
// fixed 116px rect, so it passes its own budget at its FONT_SMALL fallback.
// showError: Rings has no rim status line, so its alert line is the only place
// an active error can appear on that skin (§5.3). Speedo and Rim already carry
// ERR on their curved status line and keep a usable ETA here instead - an HMS
// can stand while the print runs on perfectly well.
static uint16_t buildRoundEtaLine(BambuState& s, char* buf, size_t bufLen,
                                  int16_t maxW, FontID measureFont,
                                  bool showError = false) {
  if (s.gcodeStateId == GCODE_PAUSE)  { strlcpy(buf, "PAUSED", bufLen); return CLR_YELLOW; }
  if (showError) {
    const ErrorBadge eb = errorBadgeFor(s);
    if (eb.active) {
      strlcpy(buf, ERROR_BADGE_TEXT, bufLen);
      return errorSeverityColor(eb.severity);
    }
  }
  if (printerWasCanceled(s))          { strlcpy(buf, "CANCELED", bufLen); return CLR_YELLOW; }
  if (s.gcodeStateId == GCODE_FAILED) { strlcpy(buf, "ERROR!", bufLen); return CLR_RED; }
  if (const char* stage = runningStageLabel(s)) {   // prep / mid-print substage
    strlcpy(buf, stage, bufLen);
    return dispSettings.statusOkColor;
  }
  if (s.remainingMinutes == 0) { strlcpy(buf, "ETA: ---", bufLen); return CLR_TEXT_DIM; }

  setFont(tft, measureFont);   // the fit check lies if the font doesn't match
  return formatEtaLine(s.remainingMinutes, dispSettings.timeDisplayMode,
                       /*labelRemaining=*/true, maxW, buf, bufLen);
}

// Compact temperature readout for the Speedo / Rings skins: colored marker
// (dot = nozzle, square = bed), the value in FONT_BODY, and a degree mark.
// While a target is set and the reading is >2 deg away from it, a small
// trend arrow appears after the degree mark (orange up = heating, blue
// down = cooling) — the round readouts have no room for the square
// dashboard's "current/target" form.
static void drawTempReadout(int16_t x, int16_t y, float temp, float target,
                            uint16_t color, bool squareMarker) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%d", (int)(temp + 0.5f));
  setFont(tft, LY_F_BODY);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(color, CLR_BG);
  tft.drawString(buf, x, y);
  const int16_t tw = (int16_t)tft.textWidth(buf);
  if (squareMarker) tft.fillRect(x - tw / 2 - LY_SC(15), y - LY_SC(4),
                                 LY_SC(8), LY_SC(8), color);
  else              tft.fillCircle(x - tw / 2 - LY_SC(11), y, LY_SC(4), color);
  tft.drawCircle(x + tw / 2 + LY_SC(5), y - LY_SC(5), LY_SC(2), color);
  if (target > 0.5f) {
    const int16_t ax = x + tw / 2 + LY_SC(10);
    if (temp < target - 2.0f)
      tft.fillTriangle(ax, y + LY_SC(4), ax + LY_SC(8), y + LY_SC(4),
                       ax + LY_SC(4), y - LY_SC(4), CLR_ORANGE);
    else if (temp > target + 2.0f)
      tft.fillTriangle(ax, y - LY_SC(4), ax + LY_SC(8), y - LY_SC(4),
                       ax + LY_SC(4), y + LY_SC(4), CLR_BLUE);
  }
}

// Progress-arc color for the round skins. Honors the Per-gauge "Progress" arc
// color (dispSettings.progress.arc, same setting the square Progress gauge
// uses) instead of a hardcoded hue, with pause/fail status overrides. Shared
// by all three skins and the shimmer so the sweep tint always matches the ring.
static uint16_t roundProgressColor(const BambuState& s) {
  uint16_t c = dispSettings.progress.arc;
  if (s.gcodeStateId == GCODE_PAUSE)       c = CLR_YELLOW;
  else if (printerWasCanceled(s))          c = CLR_YELLOW;   // stopped on purpose
  else if (s.gcodeStateId == GCODE_FAILED) c = CLR_RED;
  return c;
}

// Round "layer n / total" line that swaps to wattage when a power plug is
// active for the shown slot - matches the square dashboard's layer/power
// alternation. displayMode: 0 = alternate layers/power every 4 s, 1 = always
// power, 2 = always layer count (power lives on a gauge). Owns its change
// detection; no-ops the panel when nothing changed. Shared by the Rim and
// Speedo skins (only one is active at a time, so the statics don't collide).
static void drawRoundLayerOrPower(BambuState& s, int16_t cx, int16_t y,
                                  bool forceRedraw, bool layerChanged) {
  static bool     altShowPower = false;
  static uint32_t altFlipMs    = 0;
  static bool     prevAlt = false, prevOnline = false;
  static uint8_t  prevDm = 0xFF;
  static float    prevWatts = -2.0f;

  bool    online = tasmotaIsActiveForSlot(rotState.displayIndex);
  uint8_t dm     = tasmotaDisplayModeForSlot(rotState.displayIndex);
  float   watts  = tasmotaGetWattsForSlot(rotState.displayIndex);

  if (online && dm == 0) {
    if (millis() - altFlipMs > 4000) { altShowPower = !altShowPower; altFlipMs = millis(); }
  } else { altShowPower = false; altFlipMs = 0; }
  bool showPower = online && (dm == 1 || altShowPower);  // dm 2 -> always layer

  // prevDm in the change set so flipping the mode in the web UI repaints at
  // once, even when the layer/watt numbers themselves did not change.
  bool changed = forceRedraw || layerChanged || (altShowPower != prevAlt) ||
                 (online != prevOnline) || (dm != prevDm) ||
                 (online && watts != prevWatts);
  prevAlt = altShowPower; prevOnline = online; prevDm = dm; prevWatts = watts;
  if (!changed) return;

  markFrameDirty();
  tft.fillRect(cx - LY_SC(70), y - LY_SC(11), LY_SC(140), LY_SC(22), CLR_BG);
  tft.setTextDatum(MC_DATUM);
  if (showPower) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%.0f W", watts);
    setFont(tft, LY_F_BODY);
    int16_t tw = (int16_t)tft.textWidth(buf);
    int16_t total = LY_ICON16 + LY_SC(2) + tw;   // icon + gap + text
    int16_t x0 = cx - total / 2;
    drawIcon16(tft, x0, y - LY_ICON16 / 2, icon_lightning, CLR_YELLOW);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
    tft.drawString(buf, x0 + LY_ICON16 + LY_SC(2), y);
  } else if (s.totalLayers > 0) {
    char buf[24];
    snprintf(buf, sizeof(buf), "layer %u / %u", s.layerNum, s.totalLayers);
    setFont(tft, LY_F_BODY);
    tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
    tft.drawString(buf, cx, y);
  }
}

// Resolve the filament currently feeding: returns the material type (nullptr
// when none) and fills color. Mirrors the square view's tray sources: regular
// tray, overflow tray (5+ AMS units) and the external spool.
static const char* roundActiveFilamentType(BambuState& s, uint16_t& color) {
  if (s.ams.present && s.ams.activeTray < AMS_MAX_TRAYS &&
      s.ams.trays[s.ams.activeTray].present) {
    color = s.ams.trays[s.ams.activeTray].colorRgb565;
    return s.ams.trays[s.ams.activeTray].type;
  }
  if (s.ams.activeTray == AMS_TRAY_OVERFLOW && s.ams.ovTray.present) {
    color = s.ams.ovTray.colorRgb565;
    return s.ams.ovTray.type;
  }
  if (s.ams.vtPresent && s.ams.activeTray == 254) {
    color = s.ams.vtColorRgb565;
    return s.ams.vtType;
  }
  return nullptr;
}

// Active-filament line for the Speedo / Rings skins: color swatch dot +
// material type, centered at (cx, y) — the info the square dashboard's bottom
// bar carries and round v1 dropped. Owns its change detection; the band
// (+/-40 x +/-8) fits the Rings center disc. Shared statics are safe: only
// one skin is active at a time and every skin or printer switch passes
// forceRedraw.
static void drawRoundFilament(BambuState& s, int16_t cx, int16_t y,
                              bool forceRedraw) {
  static uint8_t  prevTray  = 0xFE;
  static uint16_t prevColor = 0;
  static char     prevType[16] = "";

  uint16_t color = 0;
  const char* type = roundActiveFilamentType(s, color);

  const uint8_t tray = type ? s.ams.activeTray : 0xFF;
  bool changed = forceRedraw || tray != prevTray ||
                 (type && (color != prevColor ||
                           strncmp(type, prevType, sizeof(prevType)) != 0));
  if (!changed) return;
  prevTray  = tray;
  prevColor = color;
  strlcpy(prevType, type ? type : "", sizeof(prevType));

  markFrameDirty();
  tft.fillRect(cx - LY_SC(40), y - LY_SC(8), LY_SC(80), LY_SC(16), CLR_BG);
  if (!type) return;

  setFont(tft, LY_F_SMALL);
  char clipped[16];
  const char* txt = ellipsizeToWidth(tft, type, LY_SC(62), clipped, sizeof(clipped));
  const int16_t tw = (int16_t)tft.textWidth(txt);
  const int16_t x0 = cx - (LY_SC(13) + tw) / 2;   // dot (9) + gap (4) + text
  tft.drawCircle(x0 + LY_SC(4), y, LY_SC(5), CLR_TEXT_DARK);
  tft.fillCircle(x0 + LY_SC(4), y, LY_SC(4), color);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
  tft.drawString(txt, x0 + LY_SC(13), y);
  tft.setTextDatum(MC_DATUM);
}

// Rim-skin variant: swatch + type curved along the upper-left rim, reading
// clockwise into the printer name. Every straight row on this skin is taken
// (labels under the mini gauges, curved ETA at the bottom), but the left rim
// sector between the status arc and the nozzle gauge is free. The dot sits at
// the sector's lower end, the type text centered in the rest.
static void drawRimFilamentCurved(BambuState& s, int16_t cx, bool forceRedraw) {
  static uint8_t  prevTray  = 0xFE;
  static uint16_t prevColor = 0;
  static char     prevType[16] = "";

  uint16_t color = 0;
  const char* type = roundActiveFilamentType(s, color);

  const uint8_t tray = type ? s.ams.activeTray : 0xFF;
  bool changed = forceRedraw || tray != prevTray ||
                 (type && (color != prevColor ||
                           strncmp(type, prevType, sizeof(prevType)) != 0));
  if (!changed) return;
  prevTray  = tray;
  prevColor = color;
  strlcpy(prevType, type ? type : "", sizeof(prevType));

  markFrameDirty();
  // Wipe the whole sector first (empty string = band clear only) so a
  // shrinking or disappearing type leaves no ghost, then draw the text
  // centered in its sub-sector above the dot.
  drawCurvedStringSector(tft, "", cx, cx, LY_RND_ARC_R, LY_RND_FIL_CLR_CAA,
                         CLR_TEXT_DIM, LY_F_SMALL, LY_RND_FIL_CLR_HDEG);
  if (!type) return;

  setFont(tft, LY_F_SMALL);
  char clipped[16];
  const char* txt = ellipsizeToWidth(tft, type, LY_RND_FIL_TXT_MAXW,
                                     clipped, sizeof(clipped));
  drawCurvedStringSector(tft, txt, cx, cx, LY_RND_ARC_R, LY_RND_FIL_TXT_CAA,
                         CLR_TEXT_DIM, LY_F_SMALL, 0);

  // Swatch dot at the sector's lower end (drawArcAA -> screen angle is +90).
  const float a = (LY_RND_FIL_DOT_AA + 90.0f) * 0.0174532925f;
  const int16_t dx = cx + (int16_t)lroundf(LY_RND_ARC_R * cosf(a));
  const int16_t dy = cx + (int16_t)lroundf(LY_RND_ARC_R * sinf(a));
  tft.drawCircle(dx, dy, LY_SC(5), CLR_TEXT_DARK);
  tft.fillCircle(dx, dy, LY_SC(4), color);
}

// Right-rim mirror of the filament sector: door state when the printer has a
// sensor (square bottom-bar priority), else speed mode. Colored dot at the
// sector's lower end matches the swatch dot on the left. Door renders the
// user-renameable gauge label (like the square bottom bar) — the open/closed
// state lives in the color: green closed, orange open. An emptied label
// leaves just the dot, matching the square view's icon-only fallback.
static void drawRimRightStatus(BambuState& s, int16_t cx, bool forceRedraw) {
  static uint8_t prevKey = 0xFF;
  static char    prevTxt[16] = "";

  const uint8_t key = s.doorSensorPresent
                      ? (uint8_t)(0x80 | (s.doorOpen ? 1 : 0))
                      : s.speedLevel;
  const char* txt;
  uint16_t clr;
  if (s.doorSensorPresent) {
    txt = gaugeLabels.door;
    clr = s.doorOpen ? dispSettings.doorOpenColor : dispSettings.doorClosedColor;
  } else {
    txt = speedLevelName(s.speedLevel);
    clr = speedLevelColor(s.speedLevel);
  }
  if (!forceRedraw && key == prevKey &&
      strncmp(txt, prevTxt, sizeof(prevTxt)) == 0)
    return;
  prevKey = key;
  strlcpy(prevTxt, txt, sizeof(prevTxt));

  markFrameDirty();
  drawCurvedStringSector(tft, "", cx, cx, LY_RND_ARC_R, LY_RND_RSTAT_CLR_CAA,
                         CLR_TEXT_DIM, LY_F_SMALL, LY_RND_RSTAT_CLR_HDEG);

  setFont(tft, LY_F_SMALL);
  char clipped[16];
  const char* t = ellipsizeToWidth(tft, txt, LY_RND_RSTAT_TXT_MAXW,
                                   clipped, sizeof(clipped));
  drawCurvedStringSector(tft, t, cx, cx, LY_RND_ARC_R, LY_RND_RSTAT_TXT_CAA,
                         clr, LY_F_SMALL, 0);

  const float a = (LY_RND_RSTAT_DOT_AA + 90.0f) * 0.0174532925f;
  const int16_t dx = cx + (int16_t)lroundf(LY_RND_ARC_R * cosf(a));
  const int16_t dy = cx + (int16_t)lroundf(LY_RND_ARC_R * sinf(a));
  tft.fillCircle(dx, dy, LY_SC(4), clr);
}

// Big 7-seg figure shared by all three skins: digits (built-in 48px font,
// zero flash cost, scaled) + an optional Inter suffix ("%" / "h") bottom-
// aligned with them, centered as a block on (cx, y). halfH = scaled digit
// height / 2. Clears its own band, sized to the widest form ("100%" or
// "8:88"): the block is re-centered per value, so a fixed narrower clear
// left slivers of the old suffix behind when the value shrank.
static void drawRound7segValue(const char* digits, const char* suffix,
                               int16_t cx, int16_t y, float scale, int16_t halfH) {
  setFont(tft, FONT_7SEG);
  tft.setTextSize(scale);
  int16_t numW  = (int16_t)tft.textWidth(digits);
  int16_t w100  = (int16_t)tft.textWidth("100");
  int16_t wTime = (int16_t)tft.textWidth("8:88");
  tft.setTextSize(1);
  setFont(tft, LY_F_LARGE);
  int16_t sufW  = suffix[0] ? (int16_t)tft.textWidth(suffix) : 0;
  int16_t pctW  = (int16_t)tft.textWidth("%");
  int16_t pctH  = (int16_t)tft.fontHeight();
  int16_t bandW = w100 + LY_SC(4) + pctW + LY_SC(2);
  if (wTime + LY_SC(2) > bandW) bandW = wTime + LY_SC(2);
  int16_t top   = y - halfH;
  if (y + halfH - pctH < top) top = y + halfH - pctH;  // suffix cell taller than digits
  tft.fillRect(cx - bandW / 2, top, bandW, y + halfH - top, CLR_BG);
  int16_t gap = sufW ? LY_SC(4) : 0;
  int16_t x0 = cx - (numW + gap + sufW) / 2;
  tft.setTextColor(CLR_TEXT, CLR_BG);
  setFont(tft, FONT_7SEG);
  tft.setTextSize(scale);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(digits, x0, y - halfH);
  tft.setTextSize(1);
  if (sufW) {
    setFont(tft, LY_F_LARGE);
    tft.setTextDatum(BL_DATUM);
    tft.drawString(suffix, x0 + numW + gap, y + halfH);
  }
  tft.setTextDatum(MC_DATUM);
}

// Big number per the "Big number" setting: progress % or time left
// ("2:05", "12h" from 10 h up). Falls back to % while the time is unknown.
static void drawRoundBigNum(const BambuState& s, int16_t cx, int16_t y,
                            float scale, int16_t halfH) {
  char buf[8];
  const uint16_t m = s.remainingMinutes;
  if (dispSettings.roundBigNum == 1 && m > 0) {
    if (m < 600) {
      snprintf(buf, sizeof(buf), "%u:%02u", (unsigned)(m / 60), (unsigned)(m % 60));
      drawRound7segValue(buf, "", cx, y, scale, halfH);
    } else {
      snprintf(buf, sizeof(buf), "%u", (unsigned)min(m / 60, 999));
      drawRound7segValue(buf, "h", cx, y, scale, halfH);
    }
    return;
  }
  snprintf(buf, sizeof(buf), "%u", (unsigned)s.progress);
  drawRound7segValue(buf, "%", cx, y, scale, halfH);
}

// ---------------------------------------------------------------------------
//  Skin 1 "Speedo": the classic 240-degree gauge arc scaled up to the whole
//  screen; the arc's bottom gap holds the temperature readouts, the ETA line
//  curves along the bottom rim inside the gap.
// ---------------------------------------------------------------------------
static void drawPrintingSpeedo() {
  PrinterSlot& p = displayedPrinter();
  BambuState& s = p.state;

  tickGaugeSmooth(s, forceRedraw);
  gaugesAnimating = false;  // no smoothed arcs on this skin
  bool progChanged  = forceRedraw || (s.progress != prevState.progress);
  bool etaChanged   = forceRedraw ||
                      (s.remainingMinutes != prevState.remainingMinutes);
  bool stateChanged = forceRedraw ||
                      (s.gcodeStateId != prevState.gcodeStateId) ||
                      (strcmp(s.gcodeState, prevState.gcodeState) != 0) ||
                      // Substage swaps the ETA line while gcode_state sits on
                      // RUNNING, so it needs its own repaint trigger.
                      (s.stgCur != prevState.stgCur) ||
                      // An error appears and clears with gcode_state parked on
                      // RUNNING, so the badge needs its own identity here.
                      (errorBadgeId(s) != errorBadgeId(prevState));
  bool layerChanged = forceRedraw ||
                      (s.layerNum != prevState.layerNum) ||
                      (s.totalLayers != prevState.totalLayers);
  bool tempChanged  = forceRedraw ||
                      ((int)s.nozzleTemp != (int)prevState.nozzleTemp) ||
                      ((int)s.bedTemp != (int)prevState.bedTemp) ||
                      ((int)s.nozzleTarget != (int)prevState.nozzleTarget) ||
                      ((int)s.bedTarget != (int)prevState.bedTarget);

  const int16_t cx = SCREEN_W / 2;
  tft.setTextDatum(MC_DATUM);

  // === Scale ticks at 0/25/50/75/100%, radially outside the arc ===
  // Static decoration: nothing else draws out there (arc full redraw clears
  // only r <= 109, curved text bands sit far inside), so forceRedraw is the
  // only trigger. Angle space matches drawArcFill: 0 = 6 o'clock, clockwise.
  if (forceRedraw) {
    markFrameDirty();
    for (uint8_t k = 0; k <= 4; k++) {
      const float a  = (60.0f + 60.0f * k) * 0.0174532925f;
      const float sa = -sinf(a), ca = cosf(a);
      tft.drawLine(cx + (int16_t)(sa * LY_RND_SPD_TICK_RI),
                   cx + (int16_t)(ca * LY_RND_SPD_TICK_RI),
                   cx + (int16_t)(sa * LY_RND_SPD_TICK_RO),
                   cx + (int16_t)(ca * LY_RND_SPD_TICK_RO), CLR_TEXT_DIM);
    }
  }

  // === Big progress arc (redrawn in full on color change) ===
  if (progChanged || stateChanged) {
    markFrameDirty();
    uint16_t arcColor = roundProgressColor(s);
    uint16_t fillEnd = 60 + (uint16_t)s.progress * 240 / 100;
    drawArcFill(tft, cx, cx, LY_RND_SPD_R, LY_RND_SPD_T, fillEnd, arcColor,
                forceRedraw);
  }

  // === Status line curved along the top rim, inside the big arc ===
  if (stateChanged) {
    markFrameDirty();
    setFont(tft, LY_F_BODY);
    // The round skins have no badge slot, so the rim status line carries the
    // state word - including the error word and its severity colour (§5.3).
    // It used to run a private copy of the ladder that left every healthy state
    // dim, which put the same word in two different colours depending on the
    // board shape and made the Status OK accent look broken on round.
    const uint16_t stColor = stateBadgeColor(s);
    const char* name = (p.config.name[0] != '\0') ? p.config.name : "Printer";
    drawCurvedStringPair(tft, name, stateBadgeText(s), cx, cx,
                         LY_RND_SPD_STATUS_R, false,
                         dispSettings.printerNameColor, stColor, LY_F_BODY,
                         LY_RND_SPD_STATUS_HDEG, /*maxW=*/LY_SC(150));
    tft.fillRect(cx - LY_SC(30), LY_RND_SPD_DOTS_Y - LY_SC(5),
                 LY_SC(60), LY_SC(10), CLR_BG);
    if (getActiveConnCount() > 1) drawPrinterDots(cx, LY_RND_SPD_DOTS_Y);
  }

  // === Big number (progress % or time left) + layer line ===
  if (progChanged || (dispSettings.roundBigNum && etaChanged)) {
    markFrameDirty();
    drawRoundBigNum(s, cx, LY_RND_SPD_PCT_Y,
                    LY_RND_7SEG_BG_SCALE, LY_RND_7SEG_BG_HALFH);
  }
  drawRoundLayerOrPower(s, cx, LY_RND_SPD_LAYER_Y, forceRedraw, layerChanged);

  // === Active filament line between the layer line and the temps ===
  drawRoundFilament(s, cx, LY_RND_SPD_FIL_Y, forceRedraw);

  // === Nozzle / bed readouts in the arc's bottom gap ===
  if (tempChanged) {
    markFrameDirty();
    tft.fillRect(cx - LY_SC(66), LY_RND_SPD_TEMP_Y - LY_SC(11),
                 LY_SC(132), LY_SC(22), CLR_BG);
    drawTempReadout(LY_RND_SPD_NOZ_X, LY_RND_SPD_TEMP_Y, s.nozzleTemp,
                    s.nozzleTarget, dispSettings.nozzle.arc, false);
    drawTempReadout(LY_RND_SPD_BED_X, LY_RND_SPD_TEMP_Y, s.bedTemp,
                    s.bedTarget, dispSettings.bed.arc, true);
    tft.setTextDatum(MC_DATUM);
  }

  // === ETA curved along the bottom rim, inside the arc gap ===
  if (etaChanged || stateChanged) {
    markFrameDirty();
    char buf[32];
    uint16_t clr = buildRoundEtaLine(
        s, buf, sizeof(buf),
        arcBudgetPx(LY_RND_SPD_ETA_R, LY_RND_SPD_ETA_HDEG), LY_F_BODY);
    drawCurvedString(tft, buf, cx, cx, LY_RND_SPD_ETA_R, true, clr,
                     LY_F_BODY, LY_RND_SPD_ETA_HDEG);
  }
}

// ---------------------------------------------------------------------------
//  Skin 2 "Rings": three concentric full-circle rings — progress (outer),
//  nozzle and bed (activity-watch style) — with a compact center stack.
// ---------------------------------------------------------------------------
static void drawPrintingRings() {
  PrinterSlot& p = displayedPrinter();
  BambuState& s = p.state;

  bool animating = tickGaugeSmooth(s, forceRedraw);
  gaugesAnimating = animating;
  bool progChanged  = forceRedraw || (s.progress != prevState.progress);
  bool etaChanged   = forceRedraw ||
                      (s.remainingMinutes != prevState.remainingMinutes);
  bool stateChanged = forceRedraw ||
                      (s.gcodeStateId != prevState.gcodeStateId) ||
                      (strcmp(s.gcodeState, prevState.gcodeState) != 0) ||
                      // Substage swaps the ETA line while gcode_state sits on
                      // RUNNING, so it needs its own repaint trigger.
                      (s.stgCur != prevState.stgCur) ||
                      // An error appears and clears with gcode_state parked on
                      // RUNNING, so the badge needs its own identity here.
                      (errorBadgeId(s) != errorBadgeId(prevState));
  bool tempChanged  = forceRedraw || animating ||
                      (s.nozzleTemp != prevState.nozzleTemp) ||
                      (s.bedTemp != prevState.bedTemp);

  const int16_t cx = SCREEN_W / 2;
  tft.setTextDatum(MC_DATUM);

  // === Outer ring: progress ===
  if (progChanged || stateChanged) {
    markFrameDirty();
    uint16_t ringColor = roundProgressColor(s);
    drawRimRing(tft, cx, cx, LY_RND_RGS_R1, LY_RND_RGS_T,
                s.progress, ringColor, forceRedraw, 0);
  }

  // === Middle + inner rings: nozzle / bed vs their gauge full-scales ===
  if (tempChanged) {
    markFrameDirty();
    float nozRatio = (dispSettings.nozzleScaleMax > 0)
                     ? smoothNozzleTemp / (float)dispSettings.nozzleScaleMax : 0.0f;
    float bedRatio = (dispSettings.bedScaleMax > 0)
                     ? smoothBedTemp / (float)dispSettings.bedScaleMax : 0.0f;
    uint8_t nozPct = (uint8_t)constrain(nozRatio * 100.0f, 0.0f, 100.0f);
    uint8_t bedPct = (uint8_t)constrain(bedRatio * 100.0f, 0.0f, 100.0f);
    drawRimRing(tft, cx, cx, LY_RND_RGS_R2, LY_RND_RGS_T,
                nozPct, dispSettings.nozzle.arc, forceRedraw, 1);
    drawRimRing(tft, cx, cx, LY_RND_RGS_R3, LY_RND_RGS_T,
                bedPct, dispSettings.bed.arc, forceRedraw, 2);
  }

  // Temp readout text: gate on the displayed integer, not on tempChanged —
  // that fires at the 12 Hz smoothing cadence while the rings animate and
  // made the numbers visibly flash (erase + redraw with unchanged digits).
  {
    static int16_t prevNozShown = -32768, prevBedShown = -32768;
    static int16_t prevNozTgt = -32768, prevBedTgt = -32768;
    int16_t nozShown = (int16_t)(s.nozzleTemp + 0.5f);
    int16_t bedShown = (int16_t)(s.bedTemp + 0.5f);
    int16_t nozTgt = (int16_t)s.nozzleTarget;
    int16_t bedTgt = (int16_t)s.bedTarget;
    if (forceRedraw || nozShown != prevNozShown || bedShown != prevBedShown ||
        nozTgt != prevNozTgt || bedTgt != prevBedTgt) {
      markFrameDirty();
      tft.fillRect(cx - LY_SC(70), LY_RND_RGS_TEMP_Y - LY_SC(11),
                   LY_SC(140), LY_SC(22), CLR_BG);
      drawTempReadout(LY_RND_RGS_NOZ_X, LY_RND_RGS_TEMP_Y, s.nozzleTemp,
                      s.nozzleTarget, dispSettings.nozzle.arc, false);
      drawTempReadout(LY_RND_RGS_BED_X, LY_RND_RGS_TEMP_Y, s.bedTemp,
                      s.bedTarget, dispSettings.bed.arc, true);
      tft.setTextDatum(MC_DATUM);
      prevNozShown = nozShown;
      prevBedShown = bedShown;
      prevNozTgt = nozTgt;
      prevBedTgt = bedTgt;
    }
  }

  // === Big number (progress % or time left) ===
  // Small 7-seg composite like the Rim skin; the band corners (48, 45 off
  // center -> dist 66 at 1x) stay inside the center disc.
  if (progChanged || (dispSettings.roundBigNum && etaChanged)) {
    markFrameDirty();
    drawRoundBigNum(s, cx, LY_RND_RGS_PCT_Y,
                    LY_RND_7SEG_SM_SCALE, LY_RND_7SEG_SM_HALFH);
  }

  // === ETA / alert line + multi-printer dots ===
  if (etaChanged || stateChanged) {
    markFrameDirty();
    char buf[32];
    // Straight text into a fixed 116px rect. Budget is measured at FONT_SMALL -
    // the widest form this skin can still render - so the font fallback below
    // stays the first line of defence and the string only shortens when even
    // FONT_SMALL would spill (mode 2 with a cross-day date).
    uint16_t clr = buildRoundEtaLine(s, buf, sizeof(buf), LY_SC(116), LY_F_SMALL,
                                     /*showError=*/true);
    tft.fillRect(cx - LY_SC(58), LY_RND_RGS_ETA_Y - LY_SC(11),
                 LY_SC(116), LY_SC(22), CLR_BG);
    // Body face when it fits the chord; the long date+time ETA form drops
    // a tier instead of clipping.
    setFont(tft, LY_F_BODY);
    if (tft.textWidth(buf) > LY_SC(112)) setFont(tft, LY_F_SMALL);
    tft.setTextColor(clr, CLR_BG);
    tft.drawString(buf, cx, LY_RND_RGS_ETA_Y);
    // Dots clear kept narrow: at y=186 the corner distance of a +/-16 x +/-5
    // band is 73, just inside the r=74 center disc (the bed ring starts
    // there). Max 2 dots on round (16 px wide), so the band still covers.
    tft.fillRect(cx - LY_SC(16), LY_RND_RGS_DOTS_Y - LY_SC(5),
                 LY_SC(32), LY_SC(10), CLR_BG);
    if (getActiveConnCount() > 1) drawPrinterDots(cx, LY_RND_RGS_DOTS_Y);
  }

  // === Active filament line between the ETA and the dots row ===
  drawRoundFilament(s, cx, LY_RND_RGS_FIL_Y, forceRedraw);
}
static void drawPrintingRound() {
  PrinterSlot& p = displayedPrinter();
  BambuState& s = p.state;

  bool animating = tickGaugeSmooth(s, forceRedraw);
  gaugesAnimating = animating;
  bool progChanged  = forceRedraw || (s.progress != prevState.progress);
  bool etaChanged   = forceRedraw ||
                      (s.remainingMinutes != prevState.remainingMinutes);
  bool stateChanged = forceRedraw ||
                      (s.gcodeStateId != prevState.gcodeStateId) ||
                      (strcmp(s.gcodeState, prevState.gcodeState) != 0) ||
                      // Substage swaps the ETA line while gcode_state sits on
                      // RUNNING, so it needs its own repaint trigger.
                      (s.stgCur != prevState.stgCur) ||
                      // An error appears and clears with gcode_state parked on
                      // RUNNING, so the badge needs its own identity here.
                      (errorBadgeId(s) != errorBadgeId(prevState));
  bool layerChanged = forceRedraw ||
                      (s.layerNum != prevState.layerNum) ||
                      (s.totalLayers != prevState.totalLayers);

  const int16_t cx = SCREEN_W / 2;
  tft.setTextDatum(MC_DATUM);

  // === Rim progress ring (replaces the LED bar; gold when nearly done) ===
  if (progChanged || stateChanged) {
    markFrameDirty();
    uint16_t ringColor = roundProgressColor(s);
    drawRimRing(tft, cx, cx, LY_RND_RING_R, LY_RND_RING_T,
                s.progress, ringColor, forceRedraw);
  }

  // === Status line: printer name + state, curved along the top rim ===
  if (stateChanged) {
    markFrameDirty();
    setFont(tft, LY_F_BODY);
    // The round skins have no badge slot, so the rim status line carries the
    // state word - including the error word and its severity colour (§5.3).
    // It used to run a private copy of the ladder that left every healthy state
    // dim, which put the same word in two different colours depending on the
    // board shape and made the Status OK accent look broken on round.
    const uint16_t stColor = stateBadgeColor(s);
    const char* name = (p.config.name[0] != '\0') ? p.config.name : "Printer";
    drawCurvedStringPair(tft, name, stateBadgeText(s), cx, cx, LY_RND_ARC_R,
                         false, dispSettings.printerNameColor, stColor,
                         LY_F_BODY, LY_RND_ARC_STATUS_HDEG,
                         /*maxW=*/LY_RND_ARC_STATUS_MAXW);
    tft.fillRect(cx - LY_SC(30), LY_RND_DOTS_Y - LY_SC(5),
                 LY_SC(60), LY_SC(10), CLR_BG);
    if (getActiveConnCount() > 1) drawPrinterDots(cx, LY_RND_DOTS_Y);
  }

  // === Big number (progress % or time left) ===
  // Small 7-seg composite. Full-size digits don't fit here: the wider clear
  // band they need would reach into the status text annulus.
  if (progChanged || (dispSettings.roundBigNum && etaChanged)) {
    markFrameDirty();
    drawRoundBigNum(s, cx, LY_RND_PRINT_PCT_Y,
                    LY_RND_7SEG_SM_SCALE, LY_RND_7SEG_SM_HALFH);
  }

  // === Layer line (or power, when a plug is active) ===
  drawRoundLayerOrPower(s, cx, LY_RND_LAYER_Y, forceRedraw, layerChanged);

  // === Mini gauges: user-configurable (web UI "Gauge Layout", slots 1-3;
  //     defaults nozzle / bed / part fan) ===
  {
    static const int16_t miniX[3] = { LY_RND_G_X1, LY_RND_G_X2, LY_RND_G_X3 };
    static uint8_t prevMiniTypes[3] = { 0xFF, 0xFF, 0xFF };
    static uint32_t prevAirduct = 0;
    for (uint8_t i = 0; i < 3; i++) {
      uint8_t gt = p.config.gaugeSlots[i];
      if (gt >= GAUGE_TYPE_COUNT) gt = GAUGE_EMPTY;
      bool typeChanged = (gt != prevMiniTypes[i]);
      if (typeChanged) {
        // Square clear like the grid slot loop: AMS bars/filament tiles reach
        // the corners of the slot bounding box, so a circular clear ghosts.
        const int16_t clearSz = LY_RND_G_R * 2 + LY_SC(4);   // == drawGaugeLabel maxW
        tft.fillRect(miniX[i] - LY_RND_G_R - LY_SC(2),
                     LY_RND_G_Y - LY_RND_G_R - LY_SC(2),
                     clearSz, clearSz, CLR_BG);
        bool sm = dispSettings.smallLabels;
        int16_t labelY = LY_RND_G_Y + LY_RND_G_R + (sm ? LY_SC(3) : LY_SC(-1));
        int16_t lh     = sm ? LY_SC(18) : LY_SC(24);
        tft.fillRect(miniX[i] - LY_RND_G_R - LY_SC(2), labelY - lh / 2,
                     clearSz, lh, CLR_BG);
        prevMiniTypes[i] = gt;
      }
      // Smoothed arc types must also redraw while the lerp is animating,
      // even when the raw MQTT value is unchanged.
      bool smoothed;
      switch (gt) {
        case GAUGE_NOZZLE: case GAUGE_NOZZLE_RIGHT: case GAUGE_NOZZLE_LEFT:
        case GAUGE_BED: case GAUGE_PART_FAN: case GAUGE_AUX_FAN:
        case GAUGE_AUX_FAN_RIGHT: case GAUGE_CHAMBER_FAN: case GAUGE_EXHAUST_FAN:
        case GAUGE_CHAMBER_TEMP: case GAUGE_HEATBREAK:
          smoothed = true; break;
        default:
          smoothed = false; break;
      }
      bool needDraw = forceRedraw || typeChanged || (animating && smoothed) ||
                      gaugeTileValueChanged(gt, s, prevState);
      // Chamber/Exhaust + Aux/L.Aux labels depend on the airduct mask, which
      // starts 0 and gets bits OR'd in on the first pushall.
      if (!needDraw && (gt == GAUGE_CHAMBER_FAN || gt == GAUGE_AUX_FAN) &&
          prevAirduct != s.airductFuncs)
        needDraw = true;
      if (!needDraw) continue;
      markFrameDirty();
      drawGaugeTile(gt, s, rotState.displayIndex, miniX[i], LY_RND_G_Y,
                    LY_RND_G_R, LY_RND_G_T, forceRedraw || typeChanged, true);
    }
    prevAirduct = s.airductFuncs;
  }

  // === ETA / remaining — or PAUSED / ERROR alert — curved along the bottom rim ===
  if (etaChanged || stateChanged) {
    markFrameDirty();
    char buf[32];
    uint16_t clr = buildRoundEtaLine(
        s, buf, sizeof(buf),
        arcBudgetPx(LY_RND_ARC_R, LY_RND_ARC_ETA_HDEG), LY_F_BODY);
    drawCurvedString(tft, buf, cx, cx, LY_RND_ARC_R, true, clr,
                     LY_F_BODY, LY_RND_ARC_ETA_HDEG);
  }

  // === Active filament: swatch + type curved on the upper-left rim ===
  drawRimFilamentCurved(s, cx, forceRedraw);

  // === Door / speed mode curved on the upper-right rim (square parity) ===
  drawRimRightStatus(s, cx, forceRedraw);
}

static void drawPrinting() {
  // #177: plug reports the printer off -> off overlay instead of the print skin.
  {
    PrinterSlot& pp = displayedPrinter();
    static PrinterOffMode printPrevModeR = POM_NORMAL;
    PrinterOffMode offMode = printerOffModeFor(rotState.displayIndex, pp.state, pp.config);
    if (offMode != POM_NORMAL) {
      bool ch = (offMode != printPrevModeR) || forceRedraw;
      printPrevModeR = offMode;
      if (ch) { tft.fillScreen(dispSettings.bgColor); markFrameDirty(); }
      drawPrinterOffOverlay(pp, rotState.displayIndex, offMode, ch);
      return;
    }
    if (printPrevModeR != POM_NORMAL) {         // was off, resume skin: full repaint
      printPrevModeR = POM_NORMAL;
      tft.fillScreen(dispSettings.bgColor);
      markFrameDirty();
      forceRedraw = true;
    }
  }
  switch (dispSettings.roundSkin) {
    case 1:  drawPrintingSpeedo(); break;
    case 2:  drawPrintingRings();  break;
    default: drawPrintingRound();  break;
  }
}
#else
static void drawPrinting() {
  PrinterSlot& p = displayedPrinter();
  BambuState& s = p.state;

  // #177: plug reports the printer off -> off overlay instead of the (possibly
  // stale) print dashboard. Covers keepPrintScreen-idle-on-PRINTING and a
  // mid-print power-cut. The screen still won't auto-sleep (no state change).
  {
    static PrinterOffMode printPrevMode = POM_NORMAL;
    PrinterOffMode offMode = printerOffModeFor(rotState.displayIndex, s, p.config);
    if (offMode != POM_NORMAL) {
      bool ch = (offMode != printPrevMode) || forceRedraw;
      printPrevMode = offMode;
      if (ch) { tft.fillScreen(dispSettings.bgColor); markFrameDirty(); }
      drawPrinterOffOverlay(p, rotState.displayIndex, offMode, ch);
      return;
    }
    if (printPrevMode != POM_NORMAL) {          // was off, resume dashboard: full repaint
      printPrevMode = POM_NORMAL;
      tft.fillScreen(dispSettings.bgColor);
      markFrameDirty();
      memset(&prevState, 0, sizeof(prevState));
      forceRedraw = true;
    }
  }

  if (tryCard(drawCardPrinting, p)) return;

  bool animating = tickGaugeSmooth(s, forceRedraw);
  gaugesAnimating = animating;
  bool progChanged = forceRedraw || (s.progress != prevState.progress);
  bool etaChanged = forceRedraw ||
                     (s.remainingMinutes != prevState.remainingMinutes);
  bool stateChanged = forceRedraw ||
                      (s.gcodeStateId != prevState.gcodeStateId) ||
                      (strcmp(s.gcodeState, prevState.gcodeState) != 0) ||
                      // Substage swaps the ETA line while gcode_state sits on
                      // RUNNING, so it needs its own repaint trigger.
                      (s.stgCur != prevState.stgCur) ||
                      // An error appears and clears with gcode_state parked on
                      // RUNNING, so the badge needs its own identity here.
                      (errorBadgeId(s) != errorBadgeId(prevState));

  // Track AMS unit-count transitions that change layout zones (badge moves
  // between header and right column at units 0↔1; bottom bar width flips at
  // units 2↔3 in landscape).
#if defined(LAYOUT_HAS_AMS_STRIP)
  static uint8_t prevPrintingUnits = 0xFF;
  bool unitsZoneChanged = (prevPrintingUnits == 0xFF) ||
                          ((prevPrintingUnits >= 1) != (s.ams.trayUnitCount >= 1)) ||
                          ((prevPrintingUnits <= 2) != (s.ams.trayUnitCount <= 2));
  prevPrintingUnits = s.ams.trayUnitCount;
  if (unitsZoneChanged) {
    stateChanged = true;   // forces header repaint with new badge layout
    etaChanged   = true;   // forces ETA clear at new width
  }
#else
  const bool unitsZoneChanged = false;
#endif

  // Gauge grid constants. gR is per-mode (shrunk for 3x3 portrait); gT (arc
  // thickness) stays at the layout default because the arc geometry scales
  // with radius internally.
  SlotGrid grid;
  computeSlotGrid(grid, p.config, isLandscape());
  const int16_t gR = grid.r;
  const int16_t gT = LY_GAUGE_T;

  // Effective Y positions — landscape on CYD uses 240x240-style positions
#if defined(LAYOUT_HAS_AMS_STRIP)
  const bool land = isLandscape();
  const uint8_t units = s.ams.trayUnitCount;
  // 8-slot landscape mode: drops the AMS sidebar in favour of a 2x4 gauge
  // grid spanning the full canvas. Everything that branches on landAmsCol
  // (header clear width, ETA/bot-bar widths, sidebar badge) naturally folds
  // back to the "no right column" path.
  const bool land8 = land && dispSettings.landscape8Slots;
  // Right column (badge + AMS) only used in landscape with at least one AMS
  // and when the 8-slot mode hasn't claimed that strip for gauges.
  const bool landAmsCol = land && units >= 1 && !land8;
  // Bottom bar / ETA span the full 320 only when right column doesn't need
  // to extend down to the screen edge (0..2 AMS, or no AMS).
  const bool botFull = land && (land8 || landBottomBarFullWidth(units));
  const int16_t eff_etaY     = land ? LY_LAND_ETA_Y     : LY_ETA_Y;
  const int16_t eff_etaH     = land ? LY_LAND_ETA_H     : LY_ETA_H;
  const int16_t eff_etaTextY = land ? LY_LAND_ETA_TEXT_Y : LY_ETA_TEXT_Y;
  const int16_t eff_botY     = land ? LY_LAND_BOT_Y     : LY_BOT_Y;
  const int16_t eff_botH     = land ? LY_LAND_BOT_H     : LY_BOT_H;
  const int16_t eff_botCY    = land ? LY_LAND_BOT_CY    : LY_BOT_CY;
  // Width of the horizontal strip used for header / ETA / bottom bar.
  // Header is always full canvas. ETA must shrink to 240 whenever the AMS
  // column exists, otherwise its y=190..220 fillRect would carve into the
  // bottom of the AMS bars (AMS_BOT_SHORT=210 with 0-2 AMS). The bottom bar
  // stays full-width when the AMS column ends high (0-2 AMS) and shrinks to
  // 240 only when AMS extends to AMS_BOT_FULL (3-4 AMS).
  const int16_t hdrW   = land ? uiW() : SCREEN_W;
  const int16_t etaW   = landAmsCol ? LY_LAND_GAUGE_W : (land ? uiW() : SCREEN_W);
  const int16_t botW   = (land && !botFull) ? LY_LAND_GAUGE_W : (land ? uiW() : SCREEN_W);
#else
  const bool landAmsCol = false;
  const int16_t eff_etaY     = LY_ETA_Y;
  const int16_t eff_etaH     = LY_ETA_H;
  const int16_t eff_etaTextY = LY_ETA_TEXT_Y;
  const int16_t eff_botY     = LY_BOT_Y;
  const int16_t eff_botH     = LY_BOT_H;
  const int16_t eff_botCY    = LY_BOT_CY;
  const int16_t hdrW = SCREEN_W;
  const int16_t etaW = SCREEN_W;
  const int16_t botW = SCREEN_W;
#endif

  // === Permanent AMS strip: clear unused zone on screen transitions ===
#if defined(LAYOUT_HAS_AMS_STRIP)
  {
    int16_t scrW = (int16_t)tft.width();
    int16_t scrH = (int16_t)tft.height();
    if (forceRedraw) {
      markFrameDirty();
      // In portrait 240x320 the canvas is 240 wide so this is a no-op. In
      // landscape (320 wide) we wipe the area drawAmsZone is responsible for
      // before AMS rendering takes over.
      if (scrW > LY_LAND_GAUGE_W) {
        tft.fillRect(LY_LAND_GAUGE_W, 0, scrW - LY_LAND_GAUGE_W, scrH, CLR_BG);
      }
      // Clear below content area if canvas taller than used
      int16_t usedBottom = eff_botY + eff_botH;
      if (usedBottom < scrH)
        tft.fillRect(0, usedBottom, scrW, scrH - usedBottom, CLR_BG);
    }
    // No special wipe for units→0: drawAmsZone is now called unconditionally
    // in landscape and clears the AMS bars area itself while still drawing
    // the badge.
  }
#endif

  // === H2-style LED progress bar (y=0-5) ===
  if (progChanged && !glowIsActive()) {  // glow band owns the top edge
    markFrameDirty();
    drawLedProgressBar(tft, 0, s.progress);
  }

  // === Header bar ===
  // In landscape with AMS column the badge is rendered separately by
  // drawAmsZone in the right column, so the header carries only printer
  // name + multi-printer dots.
#if defined(LAYOUT_HAS_LANDSCAPE)
  const int16_t hdrY     = land ? LY_LAND_HDR_Y     : LY_HDR_Y;
  const int16_t hdrH     = land ? LY_LAND_HDR_H     : LY_HDR_H;
  const int16_t hdrCY    = land ? LY_LAND_HDR_CY    : LY_HDR_CY;
  const int16_t hdrDotCY = land ? LY_LAND_HDR_DOT_CY : LY_HDR_DOT_CY;
#else
  const int16_t hdrY     = LY_HDR_Y;
  const int16_t hdrH     = LY_HDR_H;
  const int16_t hdrCY    = LY_HDR_CY;
  const int16_t hdrDotCY = LY_HDR_DOT_CY;
#endif
  if (forceRedraw || stateChanged) {
    markFrameDirty();
    uint16_t hdrBg = dispSettings.bgColor;
    // Cap the header clear at the gauge column when the right-side AMS panel
    // is active; otherwise the badge that drawAmsZone parks at y=7..27 in the
    // right column (x=240..320) would be wiped on every header repaint.
#if defined(LAYOUT_HAS_AMS_STRIP)
    const int16_t hdrClearW = landAmsCol ? LY_LAND_GAUGE_W : hdrW;
#else
    const int16_t hdrClearW = hdrW;
#endif
    tft.fillRect(0, hdrY, hdrClearW, hdrH, hdrBg);

    // Printer name (left)
    tft.setTextDatum(ML_DATUM);
    setFont(tft, FONT_BODY);
    tft.setTextColor(dispSettings.printerNameColor, hdrBg);
    const char* name = (p.config.name[0] != '\0') ? p.config.name : "Bambu P1S";
    tft.drawString(name, LY_HDR_NAME_X, hdrCY);

    // State badge (right) — only when right column not used for it.
    // While an error is active this slot carries ERR in the severity colour
    // instead of the gcode state (§5.3); same geometry either way.
    if (!landAmsCol) {
      const uint16_t badgeColor = stateBadgeColor(s);
      const char*    badgeText  = stateBadgeText(s);

      tft.setTextDatum(MR_DATUM);
      tft.setTextColor(badgeColor, hdrBg);
      setFont(tft, FONT_BODY);
      tft.fillCircle(hdrW - LY_HDR_BADGE_RX - tft.textWidth(badgeText) - 10, hdrCY, 4, badgeColor);
      tft.drawString(badgeText, hdrW - LY_HDR_BADGE_RX, hdrCY);
    }

    // Printer indicator dots (multi-printer) — centered on the visible
    // header strip (excludes the right column when the AMS panel is active).
    if (getActiveConnCount() > 1) drawPrinterDots(hdrClearW / 2, hdrDotCY);
  }

  // === AMS-view toggle (240x240 only): swap gauge row 2 for AMS strip ===
#if defined(LAYOUT_240x240_AMS_VIEW)
  const bool amsViewActive  = p.config.amsView;
  const bool amsHasContent  = s.ams.present && s.ams.trayUnitCount > 0;
  const bool amsStripVisible = amsViewActive && amsHasContent;
  static bool prevAmsViewActive   = false;
  static bool prevAmsStripVisible = false;
  static bool amsStripDirty       = false;

  // Toggle: wipe both the row-2 gauge band and the AMS band. Start at the
  // higher of the two top edges - LY_AMS_Y - 2 covers the active-tray notch
  // in enhanced AMS, which extends slightly above LY_AMS_Y.
  if (amsViewActive != prevAmsViewActive) {
    const int16_t row2Top = LY_ROW2 - LY_GAUGE_R - 2;
    const int16_t amsTop  = LY_AMS_Y - 2;
    const int16_t y0      = (row2Top < amsTop) ? row2Top : amsTop;
    const int16_t y1      = LY_AMS_Y + LY_AMS_H + 8;
    tft.fillRect(0, y0, LY_W, y1 - y0, dispSettings.bgColor);
    prevAmsViewActive   = amsViewActive;
    prevAmsStripVisible = false;
    amsStripDirty       = true;
  }

  // AMS disappeared while view is on - drawAmsStrip won't be called this
  // frame, so explicitly wipe the band.
  if (amsViewActive && prevAmsStripVisible && !amsStripVisible) {
    tft.fillRect(0, LY_AMS_Y - 2, LY_W, LY_AMS_H + 10, dispSettings.bgColor);
  }
  prevAmsStripVisible = amsStripVisible;
#else
  const bool amsViewActive   = false;
  const bool amsStripVisible = false;
#endif

  // === Configurable gauge grid (6 / 8 / 9 slots, see computeSlotGrid) ===
  {
    // Grid is already populated for this frame at the top of drawPrinting()
    // (gR/gT use grid.r). Read-only here.
    const int16_t* slotX = grid.x;
    const int16_t* slotY = grid.y;
    const uint8_t  slotCount = grid.count;
    static uint8_t prevSlotTypes[GAUGE_SLOT_MAX] = {
      0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
    };
    // Invalidate per-slot redraw cache when rotation flips, so the gauges
    // get a clean redraw at their new (x, y) instead of leaving artefacts
    // at the old positions.
    static uint8_t prevSlotRotation = 0xFF;
    if (prevSlotRotation != dispSettings.rotation) {
      for (uint8_t i = 0; i < GAUGE_SLOT_MAX; i++) prevSlotTypes[i] = 0xFF;
      prevSlotRotation = dispSettings.rotation;
    }
    // Same cache invalidation when slot count changes (6 <-> 8 <-> 9) — the
    // grid shape itself shifts and any frame-cached positions are stale.
    static uint8_t prevSlotCount = 0;
    if (prevSlotCount != slotCount) {
      for (uint8_t i = 0; i < GAUGE_SLOT_MAX; i++) prevSlotTypes[i] = 0xFF;
      prevSlotCount = slotCount;
    }
    // Labels for GAUGE_CHAMBER_FAN (Chamber vs Exhaust) and GAUGE_AUX_FAN (Aux vs
    // L.Aux) depend on s.airductFuncs, which starts at 0 and gets bits OR'd in
    // once the first pushall with device.airduct.parts lands. The slot cache
    // skips redraws when the type hasn't changed, so without this invalidation
    // the initial "Chamber"/"Aux" labels drawn on boot would stick forever
    // even after the bitmask updates. Force a redraw for those slots when the
    // mask changes (typically once per session, on the first pushall).
    static uint32_t prevAirductFuncs = 0;
    if (prevAirductFuncs != s.airductFuncs) {
      for (uint8_t i = 0; i < slotCount; i++) {
        uint8_t gtPrev = grid.types[i];
        if (gtPrev == GAUGE_CHAMBER_FAN || gtPrev == GAUGE_AUX_FAN) prevSlotTypes[i] = 0xFF;
      }
      prevAirductFuncs = s.airductFuncs;
    }

    // Mark any slots beyond the current mode's count as needing a clean
    // redraw if they ever become active again — they aren't drawn this frame.
    for (uint8_t si = slotCount; si < GAUGE_SLOT_MAX; si++) prevSlotTypes[si] = 0xFF;

    for (uint8_t si = 0; si < slotCount; si++) {
      // Skip row-2 slots when AMS view replaces them. Mark prevSlotTypes as
      // invalid so toggling back later forces a clean redraw.
      if (amsViewActive && si >= 3) { prevSlotTypes[si] = 0xFF; continue; }
      uint8_t gt = grid.types[si];
      if (gt >= GAUGE_TYPE_COUNT) gt = GAUGE_EMPTY;

      bool typeChanged = (gt != prevSlotTypes[si]);
      if (typeChanged) {
        // Slot type changed (or first draw) - clear area and reset cache.
        // Use a square fill, not a circle: GAUGE_AMS_BARS draws a rectangular
        // bar block that extends into the corners of the slot bounding box,
        // so a circular clear would leave ghost pixels behind when switching
        // away from it. Spacing math (see computeSlotGrid) leaves >=4px
        // between this square and the next slot's, even on the densest
        // 320x480 9-slot grid.
        const int16_t slotClear = gR * 2 + 4;
        tft.fillRect(slotX[si] - gR - 2, slotY[si] - gR - 2,
                     slotClear, slotClear, dispSettings.bgColor);
        // Label is drawn MC_DATUM at labelY, so its glyphs straddle that line;
        // FONT_BODY (~20px) and FONT_SMALL (~14px) need a generous band to fully
        // erase a longer previous label when shrinking to a shorter one.
        bool sm = dispSettings.smallLabels;
        int16_t labelY = slotY[si] + gR + (sm ? 3 : -1);
        int16_t lh     = sm ? 18 : 24;
        tft.fillRect(slotX[si] - gR - 2, labelY - lh / 2,
                     gR * 2 + 4, lh, dispSettings.bgColor);
        prevSlotTypes[si] = gt;
      }

      // Per-type change detection
      bool needDraw = forceRedraw || typeChanged;
      if (!needDraw) {
        switch (gt) {
          case GAUGE_PROGRESS:    needDraw = (s.progress != prevState.progress) || (s.remainingMinutes != prevState.remainingMinutes); break;
          case GAUGE_NOZZLE:      needDraw = animating || s.nozzleTemp != prevState.nozzleTemp || s.nozzleTarget != prevState.nozzleTarget; break;
          case GAUGE_NOZZLE_RIGHT: needDraw = animating || s.nozzleTempN[0] != prevState.nozzleTempN[0] || s.nozzleTargetN[0] != prevState.nozzleTargetN[0]; break;
          case GAUGE_NOZZLE_LEFT:  needDraw = animating || s.nozzleTempN[1] != prevState.nozzleTempN[1] || s.nozzleTargetN[1] != prevState.nozzleTargetN[1]; break;
          case GAUGE_BED:         needDraw = animating || s.bedTemp != prevState.bedTemp || s.bedTarget != prevState.bedTarget; break;
          case GAUGE_PART_FAN:      needDraw = animating || s.coolingFanPct != prevState.coolingFanPct; break;
          case GAUGE_AUX_FAN:       needDraw = animating || s.auxFanPct != prevState.auxFanPct; break;
          case GAUGE_AUX_FAN_RIGHT: needDraw = animating || s.auxFanRightPct != prevState.auxFanRightPct; break;
          case GAUGE_CHAMBER_FAN:   needDraw = animating || s.chamberFanPct != prevState.chamberFanPct; break;
          case GAUGE_EXHAUST_FAN:   needDraw = animating || s.exhaustFanPct != prevState.exhaustFanPct; break;
          case GAUGE_CHAMBER_TEMP:  needDraw = animating || s.chamberTemp != prevState.chamberTemp; break;
          case GAUGE_HEATBREAK:     needDraw = animating || s.heatbreakFanPct != prevState.heatbreakFanPct; break;
          case GAUGE_CLOCK:       needDraw = true; break;  // text cache handles actual redraw
          case GAUGE_POWER:       needDraw = true; break;  // watts live in tasmota runtime; text cache + incremental arc gate the redraw
          case GAUGE_PLATE:       needDraw = true; break;  // the tile gates itself on the thumb
#if BOARD_HAS_CAMERA
          case GAUGE_CAMERA:      needDraw = cameraTileNeedsRedraw(); break;
#endif
          case GAUGE_LAYER:       needDraw = s.layerNum != prevState.layerNum || s.totalLayers != prevState.totalLayers; break;
          default:
            // AMS humidity / temperature / filament gauges — index derived from enum value
            if (gt >= GAUGE_AMS_HUM_1 && gt <= GAUGE_AMS_HUM_4) {
              uint8_t ui = gt - GAUGE_AMS_HUM_1;
              const AmsUnit &cu = s.ams.units[ui], &pu = prevState.ams.units[ui];
              needDraw = cu.humidityRaw != pu.humidityRaw || cu.humidity != pu.humidity || cu.present != pu.present
                      || amsUnitDrying(s.ams, ui) != amsUnitDrying(prevState.ams, ui);
            } else if (gt >= GAUGE_AMS_TEMP_1 && gt <= GAUGE_AMS_TEMP_4) {
              uint8_t ui = gt - GAUGE_AMS_TEMP_1;
              const AmsUnit &cu = s.ams.units[ui], &pu = prevState.ams.units[ui];
              needDraw = cu.temp != pu.temp || cu.present != pu.present;
            } else if ((gt >= GAUGE_AMS_FILAMENT_1 && gt <= GAUGE_AMS_FILAMENT_4)
                    || (gt >= GAUGE_AMS_BARS_1     && gt <= GAUGE_AMS_BARS_4)) {
              uint8_t ui = (gt >= GAUGE_AMS_BARS_1) ? (gt - GAUGE_AMS_BARS_1)
                                                    : (gt - GAUGE_AMS_FILAMENT_1);
              const bool isBars = (gt >= GAUGE_AMS_BARS_1);
              needDraw = s.ams.present != prevState.ams.present
                      || s.ams.trayUnitCount != prevState.ams.trayUnitCount;
              if (!needDraw) {
                const AmsUnit &cu = s.ams.units[ui], &pu = prevState.ams.units[ui];
                // Bars gauge does not show humidity, so skip the humidity diff
                // to avoid redundant redraws. The filament tile needs the raw
                // RH too - its humidity dot is colored by amsHumidityColor(),
                // which prefers humidityRaw over the coarse level.
                if (cu.present != pu.present
                    || (!isBars && (cu.humidity != pu.humidity || cu.humidityRaw != pu.humidityRaw))
                    || cu.trayCount != pu.trayCount) needDraw = true;
              }
              if (!needDraw && isBars && s.ams.activeTray != prevState.ams.activeTray) {
                needDraw = true;
              }
              if (!needDraw) {
                for (int t = 0; t < AMS_TRAYS_PER_UNIT; t++) {
                  int idx = ui * AMS_TRAYS_PER_UNIT + t;
                  const AmsTray &ct = s.ams.trays[idx], &pt = prevState.ams.trays[idx];
                  if (ct.present != pt.present || ct.colorRgb565 != pt.colorRgb565
                      || ct.remain != pt.remain || ct.weightG != pt.weightG
                      || (!isBars && strcmp(ct.type, pt.type) != 0)) {
                    needDraw = true; break;
                  }
                }
              }
            }
            break;
        }
      }
      if (!needDraw) continue;
      markFrameDirty();

      int16_t cx = slotX[si], cy = slotY[si];
      bool fr = forceRedraw || typeChanged;

      switch (gt) {
        case GAUGE_PROGRESS:
          drawProgressArc(tft, cx, cy, gR, gT, s.progress, prevState.progress, s.remainingMinutes, fr);
          break;
        case GAUGE_NOZZLE:
          drawTempGauge(tft, cx, cy, gR, s.nozzleTemp, s.nozzleTarget, (float)dispSettings.nozzleScaleMax,
                        dispSettings.nozzle.arc, nozzleLabel(s), nullptr, fr,
                        &dispSettings.nozzle, smoothNozzleTemp);
          break;
        case GAUGE_NOZZLE_RIGHT:
          drawTempGauge(tft, cx, cy, gR, s.nozzleTempN[0], s.nozzleTargetN[0], (float)dispSettings.nozzleScaleMax,
                        dispSettings.nozzle.arc, nozzleSideLabel('R'), nullptr, fr,
                        &dispSettings.nozzle, smoothNozzleTempN[0]);
          break;
        case GAUGE_NOZZLE_LEFT:
          drawTempGauge(tft, cx, cy, gR, s.nozzleTempN[1], s.nozzleTargetN[1], (float)dispSettings.nozzleScaleMax,
                        dispSettings.nozzle.arc, nozzleSideLabel('L'), nullptr, fr,
                        &dispSettings.nozzle, smoothNozzleTempN[1]);
          break;
        case GAUGE_BED:
          drawTempGauge(tft, cx, cy, gR, s.bedTemp, s.bedTarget, (float)dispSettings.bedScaleMax,
                        dispSettings.bed.arc, gaugeLabelOr(gaugeLabels.bed, "Bed"), nullptr, fr,
                        &dispSettings.bed, smoothBedTemp);
          break;
        case GAUGE_PART_FAN:
          drawFanGauge(tft, cx, cy, gR, s.coolingFanPct, dispSettings.partFan.arc,
                       gaugeLabelOr(gaugeLabels.partFan, "Part"), fr,
                       &dispSettings.partFan, smoothPartFan);
          break;
        case GAUGE_AUX_FAN:
          // Re-label to "L.Aux" only when the printer actually has a right-aux
          // counterpart (func=6). Otherwise it's the only aux fan, so keep "Aux".
          drawFanGauge(tft, cx, cy, gR, s.auxFanPct, dispSettings.auxFan.arc,
                       gaugeLabelOr(gaugeLabels.auxFan, (s.airductFuncs & (1u << 6)) ? "L.Aux" : "Aux"), fr,
                       &dispSettings.auxFan, smoothAuxFan);
          break;
        case GAUGE_AUX_FAN_RIGHT:
          drawFanGauge(tft, cx, cy, gR, s.auxFanRightPct, dispSettings.auxFanRight.arc,
                       gaugeLabelOr(gaugeLabels.auxFanRight, "R.Aux"), fr,
                       &dispSettings.auxFanRight, smoothAuxRightFan);
          break;
        case GAUGE_CHAMBER_FAN:
          // Label follows what feeds chamberFanPct - see chamberFanDefaultLabel().
          drawFanGauge(tft, cx, cy, gR, s.chamberFanPct, dispSettings.chamberFan.arc,
                       gaugeLabelOr(gaugeLabels.chamberFan, chamberFanDefaultLabel(s)), fr,
                       &dispSettings.chamberFan, smoothChamberFan);
          break;
        case GAUGE_EXHAUST_FAN:
          drawFanGauge(tft, cx, cy, gR, s.exhaustFanPct, dispSettings.exhaustFan.arc,
                       gaugeLabelOr(gaugeLabels.exhaustFan, "Exhaust"), fr,
                       &dispSettings.exhaustFan, smoothExhaustFan);
          break;
        case GAUGE_CHAMBER_TEMP:
          drawTempGauge(tft, cx, cy, gR, s.chamberTemp, 0.0f, (float)dispSettings.chamberScaleMax,
                        dispSettings.chamberTemp.arc, gaugeLabelOr(gaugeLabels.chamberTemp, "Chamber"), nullptr, fr,
                        &dispSettings.chamberTemp, smoothChamberTemp);
          break;
        case GAUGE_HEATBREAK:
          drawFanGauge(tft, cx, cy, gR, s.heatbreakFanPct, dispSettings.heatbreak.arc,
                       gaugeLabelOr(gaugeLabels.heatbreak, "HBreak"), fr,
                       &dispSettings.heatbreak, smoothHeatbreakFan);
          break;
        case GAUGE_CLOCK:
          drawClockWidget(tft, cx, cy, gR, gT, fr);
          break;
        case GAUGE_LAYER:
          drawLayerGauge(tft, cx, cy, gR, gT, s.layerNum, s.totalLayers, fr);
          break;
        case GAUGE_POWER:
          drawPowerGauge(tft, cx, cy, gR,
                         tasmotaGetWattsForSlot(rotState.displayIndex),
                         tasmotaIsActiveForSlot(rotState.displayIndex),
                         gaugeLabelOr(gaugeLabels.power, "Power"), fr);
          break;
        case GAUGE_CAMERA:
          drawCameraGauge(cx, cy, gR, fr);
          break;
        case GAUGE_PLATE:
          drawPlateGauge(cx, cy, gR, rotState.displayIndex, fr);
          break;
        case GAUGE_EMPTY:
          if (fr) tft.fillCircle(cx, cy, gR + 2, dispSettings.bgColor);
          break;
        default: {
          // AMS humidity / temperature / filament gauges — index derived from enum value
#if HAS_TOUCH_ZONES
          if (fr) touchZoneAmsGauge(gt, cx, cy, gR);
#endif
          char amsLbl[64];
          if (gt >= GAUGE_AMS_HUM_1 && gt <= GAUGE_AMS_HUM_4) {
            uint8_t ui = gt - GAUGE_AMS_HUM_1;
            const AmsUnit& u = s.ams.units[ui];
            formatAmsNumberLabel(amsLbl, sizeof(amsLbl), ui);
            drawHumidityGauge(tft, cx, cy, gR, u.humidityRaw, u.humidity, u.present,
                              amsUnitDrying(s.ams, ui), amsLbl, fr);
          } else if (gt >= GAUGE_AMS_TEMP_1 && gt <= GAUGE_AMS_TEMP_4) {
            uint8_t ui = gt - GAUGE_AMS_TEMP_1;
            const AmsUnit& u = s.ams.units[ui];
            formatAmsNumberLabel(amsLbl, sizeof(amsLbl), ui);
            drawTempGauge(tft, cx, cy, gR, u.present ? u.temp : 0, 0, (float)dispSettings.chamberScaleMax,
                          dispSettings.chamberTemp.arc, amsLbl, nullptr, fr, &dispSettings.chamberTemp);
          } else if (gt >= GAUGE_AMS_FILAMENT_1 && gt <= GAUGE_AMS_FILAMENT_4) {
            uint8_t ui = gt - GAUGE_AMS_FILAMENT_1;
            drawAmsFilamentAllGauge(tft, cx, cy, gR, gT, s.ams, ui, fr);
          } else if (gt >= GAUGE_AMS_BARS_1 && gt <= GAUGE_AMS_BARS_4) {
            uint8_t ui = gt - GAUGE_AMS_BARS_1;
            drawAmsBarsGauge(cx, cy, gR, s.ams, ui, fr);
          } else {
            if (fr) tft.fillCircle(cx, cy, gR + 2, dispSettings.bgColor);
          }
        } break;
      }
    }
  }

  // === AMS zone (CYD: portrait + landscape) ===
  // Landscape always calls drawAmsZone — the right column also hosts the
  // status badge, so it must refresh even when AMS data is empty. Force a
  // redraw when the AMS unit-count zone changed so static change-detection
  // inside drawAmsZone cannot skip a frame after the right column was wiped
  // (e.g. transient unitCount=0 from MQTT reconnect).
#if defined(LAYOUT_HAS_AMS_STRIP)
  const bool amsForce = forceRedraw || unitsZoneChanged;
  // Both extended grid modes claim the area drawAmsZone would paint into:
  //  - landscape 8-slot replaces the right-side sidebar
  //  - portrait 9-slot replaces the bottom AMS strip
  // Skip drawAmsZone whenever the corresponding mode is on; the toggle-change
  // detector at the top of displayUI() forces a clean repaint when flipping.
  const bool skipAmsZone =
        ( isLandscape() && dispSettings.landscape8Slots)
#if defined(LY_PORT9_GAUGE_R)
     || (!isLandscape() && dispSettings.portrait9Slots)
#endif
        ;
  if (!skipAmsZone && (isLandscape() || (s.ams.present && s.ams.trayUnitCount > 0))) {
    drawAmsZone(s, amsForce);
  }
#endif

  // === 240x240 AMS view: replaces gauge row 2 with the same AMS strip ===
  // drawAmsStrip self-clears its zone every call, so call only when state
  // actually changed - otherwise every render frame would flicker the bars.
  // Change set mirrors the existing GAUGE_AMS_FILAMENT detection.
#if defined(LAYOUT_240x240_AMS_VIEW)
  if (amsStripVisible) {
    bool needDraw = forceRedraw || amsStripDirty;
    if (!needDraw) {
      needDraw = (s.ams.trayUnitCount != prevState.ams.trayUnitCount)
              || (s.ams.activeTray != prevState.ams.activeTray);
    }
    if (!needDraw) {
      for (int u = 0; u < AMS_TRAY_UNITS && !needDraw; u++) {
        const AmsUnit& cu = s.ams.units[u];
        const AmsUnit& pu = prevState.ams.units[u];
        if (cu.present != pu.present || cu.trayCount != pu.trayCount) needDraw = true;
      }
    }
    if (!needDraw) {
      for (int t = 0; t < AMS_MAX_TRAYS && !needDraw; t++) {
        const AmsTray& ct = s.ams.trays[t];
        const AmsTray& pt = prevState.ams.trays[t];
        if (ct.present != pt.present
            || ct.colorRgb565 != pt.colorRgb565
            || ct.remain != pt.remain
            || ct.weightG != pt.weightG) needDraw = true;
      }
    }
    bool enhanced = useEnhancedPortraitAms(s.ams);
    if (!needDraw && enhanced) {
      for (int t = 0; t < AMS_MAX_TRAYS && !needDraw; t++) {
        if (strcmp(s.ams.trays[t].type, prevState.ams.trays[t].type) != 0) needDraw = true;
      }
    }
    if (needDraw) {
      if (enhanced) {
        drawAmsStrip(s.ams, LY_AMS_Y, LY_AMS_H, LY_AMS_BAR_H,
                     LY_AMS_BAR_MAX_W_EXTRAS, /*showFilamentTypes=*/true);
      } else {
        drawAmsStrip(s.ams, LY_AMS_Y, LY_AMS_H, LY_AMS_BAR_H);
      }
      amsStripDirty = false;
    }
  }
#endif

  // === Info line — ETA finish time or PAUSE/ERROR alert ===
  if (etaChanged || stateChanged) {
    markFrameDirty();
    const int16_t etaCx = etaW / 2;
    tft.fillRect(0, eff_etaY, etaW, eff_etaH, CLR_BG);
    tft.setTextDatum(MC_DATUM);

    if (s.gcodeStateId == GCODE_PAUSE) {
      setFont(tft, FONT_LARGE);
      tft.setTextColor(CLR_YELLOW, CLR_BG);
      tft.drawString("PAUSED", etaCx, eff_etaTextY);
    } else if (printerWasCanceled(s)) {
      setFont(tft, FONT_LARGE);
      tft.setTextColor(CLR_YELLOW, CLR_BG);
      tft.drawString("CANCELED", etaCx, eff_etaTextY);
    } else if (s.gcodeStateId == GCODE_FAILED) {
      setFont(tft, FONT_LARGE);
      tft.setTextColor(CLR_RED, CLR_BG);
      tft.drawString("ERROR!", etaCx, eff_etaTextY);
    } else if (const char* stage = runningStageLabel(s)) {
      // Prep / mid-print substage (changing filament, leveling...) - the ETA is
      // meaningless here anyway (mc_percent/remaining sit at 0 during prep).
      setFont(tft, FONT_BODY);   // longer than an ETA; FONT_LARGE would overflow 240
      tft.setTextColor(dispSettings.statusOkColor, CLR_BG);
      tft.drawString(stage, etaCx, eff_etaTextY);
    } else if (s.remainingMinutes > 0) {
      char etaBuf[40];
      setFont(tft, FONT_LARGE);   // set before formatting: it measures to fit
      uint16_t clr = formatEtaLine(s.remainingMinutes, dispSettings.timeDisplayMode,
                                   /*labelRemaining=*/true, etaW - 4,
                                   etaBuf, sizeof(etaBuf));
      tft.setTextColor(clr, CLR_BG);
      tft.drawString(etaBuf, etaCx, eff_etaTextY);
    } else {
      setFont(tft, FONT_LARGE);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString("ETA: ---", etaCx, eff_etaTextY);
    }
  }

#if defined(DISPLAY_320x480)
  // === File name line (320x480 only — fills the gap above the bottom bar) ===
  // Compare display names (not raw subtaskName): the calibration label can
  // change without the subtask changing, e.g. when print_type arrives late.
  const char* fileName = jobDisplayName(s);
  bool fileChanged = forceRedraw ||
                     strcmp(fileName, jobDisplayName(prevState)) != 0;
  if (fileChanged) {
    markFrameDirty();
    const int16_t fileW  = (int16_t)tft.width();
    const int16_t fileCx = fileW / 2;
    tft.fillRect(0, LY_FILE_Y - LY_FILE_H / 2, fileW, LY_FILE_H, CLR_BG);
    if (fileName[0] != '\0') {
      setFont(tft, FONT_BODY);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      drawStringClipped(fileName, fileCx, LY_FILE_Y, fileW - 20);
    }
  }
#endif

  // === Bottom status bar — Filament/WiFi | Layer (or Power) | Speed ===
  // Tasmota alternation state (persists across redraws)
  static bool     altShowPower    = false;
  static uint32_t altFlipMs       = 0;
  static bool     prevAltShowPower = false;
  static bool     prevTasmotaOnline = false;
  static float    prevWatts        = -2.0f;

  bool tasmotaOnline = tasmotaIsActiveForSlot(rotState.displayIndex);
  uint8_t tasmotaDM  = tasmotaDisplayModeForSlot(rotState.displayIndex);
  float curWatts     = tasmotaGetWattsForSlot(rotState.displayIndex);

  // Hide the center layer/power readout entirely (user shows them as gauges).
  // The filament name then runs across to the right indicator for more room.
  bool hideReadout = dispSettings.hideStatusReadout;

  if (!hideReadout && tasmotaOnline && tasmotaDM == 0) {
    if (millis() - altFlipMs > 4000) {
      altShowPower = !altShowPower;
      altFlipMs    = millis();
    }
  } else {
    altShowPower = false;
    altFlipMs    = 0;
  }

  bool showingWifi = !(s.ams.present && s.ams.activeTray < AMS_MAX_TRAYS && s.ams.trays[s.ams.activeTray].present)
                  && !(s.ams.activeTray == AMS_TRAY_OVERFLOW && s.ams.ovTray.present)
                  && !(s.ams.vtPresent && s.ams.activeTray == 254);
  bool batChanged320 = batteryStateChanged();
  bool bottomChanged = batChanged320 || forceRedraw || unitsZoneChanged ||
                       (s.speedLevel != prevState.speedLevel) ||
                       (s.doorOpen != prevState.doorOpen) ||
                       (s.doorSensorPresent != prevState.doorSensorPresent) ||
                       (!hideReadout && s.layerNum != prevState.layerNum) ||
                       (!hideReadout && s.totalLayers != prevState.totalLayers) ||
                       (s.ams.activeTray != prevState.ams.activeTray) ||
                       (showingWifi && s.wifiSignal != prevState.wifiSignal) ||
                       (!hideReadout && altShowPower != prevAltShowPower) ||
                       (!hideReadout && tasmotaOnline != prevTasmotaOnline) ||
                       (!hideReadout && tasmotaOnline && curWatts != prevWatts);
  prevAltShowPower  = altShowPower;
  prevTasmotaOnline = tasmotaOnline;
  prevWatts         = curWatts;

  if (bottomChanged) {
    markFrameDirty();
    const int16_t botCx = botW / 2;
    // Right-edge cleanup only on actual bottom-bar width transitions —
    // wiping x=240..320 in the bottom-bar y-range every bottomChanged event
    // would also erase the bottom of the AMS column (AMS_BOT_FULL=236
    // overlaps eff_botY=222..240) and drawAmsZone wouldn't repaint it.
#if defined(LAYOUT_HAS_AMS_STRIP)
    if (botW < uiW() && unitsZoneChanged) {
      int16_t cleanY = eff_botY;
      int16_t cleanH = eff_botH;
      if (landAmsCol) {
        cleanY = LY_LAND_AMS_BOT_FULL;
        cleanH = eff_botY + eff_botH - cleanY;
      }
      if (cleanH > 0) {
        tft.fillRect(botW, cleanY, uiW() - botW, cleanH, CLR_BG);
      }
    }
#endif
    tft.fillRect(0, eff_botY, botW, eff_botH, CLR_BG);
    setFont(tft, FONT_BODY);

    // Right indicator geometry (door status or speed mode), computed once so the
    // filament-name clamp and the actual draw below stay in sync.
    const bool rightIsDoor = s.doorSensorPresent;
    const int16_t rightLabelW = rightIsDoor
        ? (gaugeLabels.door[0] ? tft.textWidth(gaugeLabels.door) : 0)
        : tft.textWidth(speedLevelName(s.speedLevel));
    const int16_t rightAnchorX = rightIsDoor ? (botW - 20) : (botW - 4);  // MR datum
    const int16_t rightLeftX   = rightAnchorX - rightLabelW;              // left edge

    // Predict center text so we can clamp the filament name's right edge
    // and avoid overlap with the layer/power readout (smooth fonts in v2.8
    // are slightly wider than the previous bitmap font).
    bool showPowerNow = !hideReadout && tasmotaOnline && (tasmotaDM == 1 || altShowPower);
    char centerBuf[20];
    centerBuf[0] = '\0';
    int16_t centerLeftX;
    if (hideReadout) {
      // No center readout: clamp the filament name up to the right indicator.
      centerLeftX = rightLeftX - 2;
    } else if (showPowerNow) {
      snprintf(centerBuf, sizeof(centerBuf), "%.0fW", curWatts);
      centerLeftX = botCx - 20;  // icon starts here (icon_lightning is 16px)
    } else {
      snprintf(centerBuf, sizeof(centerBuf), "%d/%d", s.layerNum, s.totalLayers);
      centerLeftX = botCx - tft.textWidth(centerBuf) / 2;
    }

    // Left: filament indicator (if AMS active) or WiFi signal
    // Dual nozzle (H2C/H2D): activeTray set from extruder.info[].snow per-nozzle
    if (s.ams.present && s.ams.activeTray < AMS_MAX_TRAYS) {
      AmsTray& t = s.ams.trays[s.ams.activeTray];
      if (t.present) {
        int16_t bx = drawBatteryPrefix(eff_botCY);
        tft.drawCircle(10 + bx, eff_botCY, 5, CLR_TEXT_DARK);
        tft.fillCircle(10 + bx, eff_botCY, 4, t.colorRgb565);
        tft.setTextDatum(ML_DATUM);
        tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
        drawStringClipped(t.type, 19 + bx, eff_botCY, centerLeftX - 3 - (19 + bx));
      } else {
        drawWifiSignalIndicator(s, eff_botCY);
      }
    } else if (s.ams.activeTray == AMS_TRAY_OVERFLOW && s.ams.ovTray.present) {
      int16_t bx = drawBatteryPrefix(eff_botCY);
      tft.drawCircle(10 + bx, eff_botCY, 5, CLR_TEXT_DARK);
      tft.fillCircle(10 + bx, eff_botCY, 4, s.ams.ovTray.colorRgb565);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      drawStringClipped(s.ams.ovTray.type, 19 + bx, eff_botCY, centerLeftX - 3 - (19 + bx));
    } else if (s.ams.vtPresent && s.ams.activeTray == 254) {
      int16_t bx = drawBatteryPrefix(eff_botCY);
      tft.drawCircle(10 + bx, eff_botCY, 5, CLR_TEXT_DARK);
      tft.fillCircle(10 + bx, eff_botCY, 4, s.ams.vtColorRgb565);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      drawStringClipped(s.ams.vtType, 19 + bx, eff_botCY, centerLeftX - 3 - (19 + bx));
    } else {
      drawWifiSignalIndicator(s, eff_botCY);
    }

    // Center: power (if Tasmota active) or layer count (centerBuf preformatted
    // above). Skipped entirely when the readout is hidden.
    if (hideReadout) {
      // nothing in the center — filament name already used the freed width
    } else if (showPowerNow) {
      drawIcon16(tft, botCx - 20, eff_botCY - 8, icon_lightning, CLR_YELLOW);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString(centerBuf, botCx - 2, eff_botCY);
    } else {
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString(centerBuf, botCx, eff_botCY);
    }

    // Right: door status (if sensor present) or speed mode. Anchored on the
    // shared rightAnchorX used by the filament-name clamp above.
    if (rightIsDoor) {
      uint16_t clr = s.doorOpen ? dispSettings.doorOpenColor : dispSettings.doorClosedColor;
      tft.setTextDatum(MR_DATUM);
      tft.setTextColor(clr, CLR_BG);
      if (gaugeLabels.door[0]) tft.drawString(gaugeLabels.door, rightAnchorX, eff_botCY);
      drawIcon16(tft, rightAnchorX + 2, eff_botCY - 8,
                 s.doorOpen ? icon_unlock : icon_lock, clr);
    } else {
      tft.setTextDatum(MR_DATUM);
      tft.setTextColor(speedLevelColor(s.speedLevel), CLR_BG);
      tft.drawString(speedLevelName(s.speedLevel), rightAnchorX, eff_botCY);
    }
  }
}
#endif // !DISPLAY_IS_ROUND

// ---------------------------------------------------------------------------
//  Screen: Finished (same layout as printing, but with 2 gauges + status)
// ---------------------------------------------------------------------------
#if DISPLAY_IS_ROUND
// Round (GC9A01) finished screen: gold rim ring at 100%, green checkmark,
// centered text stack. Optional kWh line when a power plug tracked the print.
static void drawFinishedRound() {
  PrinterSlot& p = displayedPrinter();
  BambuState& s = p.state;
  const int16_t cx = SCREEN_W / 2;

  if (forceRedraw) {
    markFrameDirty();
    // Skip the gold rim while the glow owns the ring band - otherwise a
    // mid-glow forceRedraw repaints gold under the sweep, which its dark
    // remainder then lets peek through as specks. Cleanup (glow end) clears
    // glowIsActive() and the next forceRedraw restores the rim.
    if (!glowIsActive())
      drawRimRing(tft, cx, cx, LY_RND_RING_R, LY_RND_RING_T, 100, CLR_GOLD, true);

    // Checkmark circle outline, in the configurable finish accent (#163)
    const uint16_t finClr = dispSettings.finishColor;
    tft.drawCircle(cx, LY_RND_FIN_CHK_Y, LY_RND_FIN_CHK_R, finClr);
    tft.drawCircle(cx, LY_RND_FIN_CHK_Y, LY_RND_FIN_CHK_R - 1, finClr);
    // Stroke stays 3 physical px on every profile; only the leg
    // coordinates scale with the circle.
    for (int i = -1; i <= 1; i++) {
      tft.drawLine(cx - LY_SC(14), LY_RND_FIN_CHK_Y + i,
                   cx - LY_SC(4),  LY_RND_FIN_CHK_Y + LY_SC(10) + i, finClr);
      tft.drawLine(cx - LY_SC(4),  LY_RND_FIN_CHK_Y + LY_SC(10) + i,
                   cx + LY_SC(15), LY_RND_FIN_CHK_Y - LY_SC(8) + i, finClr);
    }

    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(finClr, CLR_BG);
    drawFinishHeadline(cx, LY_RND_FIN_TEXT_Y, LY_RND_FIN_TEXT_MAXW, s);

    const char* rndFinName = jobDisplayName(s);
    if (rndFinName[0] != '\0') {
      char clipped[64];
      setFont(tft, LY_F_BODY);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
      tft.drawString(ellipsizeToWidth(tft, rndFinName, LY_SC(150),
                                      clipped, sizeof(clipped)),
                     cx, LY_RND_FIN_FILE_Y);
    }
  }

  // Bottom line: the door-acknowledgement prompt takes priority — with ack
  // enabled main.cpp suppresses the finish timeout, so the screen must tell
  // the user how to dismiss it (mirrors the square view's bottom bar).
  // Otherwise: kWh used during the print (single centered line). Mirrors the
  // square finished-screen policy: show the stored print energy whenever it's
  // valid (>= 0), even after the plug has gone offline/stale, and redraw or
  // clear the band when the value or the plug's active state changes.
  // Includes 0.00 kWh.
  static float prevKwh = -2.0f;
  static bool  prevPlugActive = false;
  static bool  prevWaitDoor = false;
  bool waitingForDoor = dpSettings.doorAckEnabled && s.doorSensorPresent &&
                        !s.doorAcknowledged;
  float kwh = tasmotaGetPrintKwhUsedForSlot(rotState.displayIndex);
  bool plugActive = tasmotaIsActiveForSlot(rotState.displayIndex);
  bool kwhChanged = tasmotaKwhChangedForSlot(rotState.displayIndex) ||
                    (plugActive != prevPlugActive) ||
                    (kwh != prevKwh);
  if (forceRedraw || kwhChanged || waitingForDoor != prevWaitDoor) {
    markFrameDirty();
    // Band half-width 64 at 1x: corner distance sqrt(64^2 + 88^2) = 109
    // stays inside the gold rim ring's inner edge (111). Both double.
    tft.fillRect(cx - LY_SC(64), LY_RND_FIN_TIME_Y - LY_SC(10),
                 LY_SC(128), LY_SC(20), CLR_BG);
    tft.setTextDatum(MC_DATUM);
    setFont(tft, LY_F_SMALL);
    if (waitingForDoor) {
      char clipped[24];
      tft.setTextColor(CLR_ORANGE, CLR_BG);
      tft.drawString(ellipsizeToWidth(tft, "Open door to dismiss", LY_SC(124),
                                      clipped, sizeof(clipped)),
                     cx, LY_RND_FIN_TIME_Y);
    } else if (kwh >= 0.0f) {
      char buf[20];
      snprintf(buf, sizeof(buf), "%.2f kWh", kwh);
      tft.setTextColor(CLR_YELLOW, CLR_BG);
      tft.drawString(buf, cx, LY_RND_FIN_TIME_Y);
    }
    prevKwh = kwh;
    prevPlugActive = plugActive;
    prevWaitDoor = waitingForDoor;
  }
}

static void drawFinished() {
  drawFinishedRound();
}
#else
static void drawFinished() {
  PrinterSlot& p = displayedPrinter();
  BambuState& s = p.state;
  static bool  prevFinTasmotaOnline = false;
  static float prevFinWatts = -2.0f;
  static float prevFinKwh = -2.0f;

  if (tryCard(drawCardFinished, p)) return;

  // Effective screen dimensions — finished uses full screen (no AMS sidebar)
#if defined(LAYOUT_HAS_AMS_STRIP)
  const bool land = isLandscape();
  const int16_t scrW = (int16_t)tft.width();
  const int16_t eff_finBotY  = land ? LY_LAND_FIN_BOT_Y  : LY_FIN_BOT_Y;
  const int16_t eff_finBotH  = land ? LY_LAND_FIN_BOT_H  : LY_FIN_BOT_H;
  const int16_t eff_finWifiY = land ? LY_LAND_FIN_WIFI_Y  : LY_FIN_WIFI_Y;
  // Landscape gauge / text positions are tighter to fit a 320x240 canvas.
  const int16_t gR        = LY_FIN_GAUGE_R;
  const int16_t gaugeLeft  = land ? LY_LAND_FIN_GL    : LY_FIN_GL;
  const int16_t gaugeRight = land ? LY_LAND_FIN_GR    : LY_FIN_GR;
  const int16_t gaugeY     = land ? LY_LAND_FIN_GY    : LY_FIN_GY;
  const int16_t finTextY   = land ? LY_LAND_FIN_TEXT_Y : LY_FIN_TEXT_Y;
  const int16_t finFileY   = land ? LY_LAND_FIN_FILE_Y : LY_FIN_FILE_Y;
  const int16_t finKwhY    = land ? LY_LAND_FIN_KWH_Y  : LY_FIN_KWH_Y;
#else
  const int16_t scrW = SCREEN_W;
  const int16_t eff_finBotY  = LY_FIN_BOT_Y;
  const int16_t eff_finBotH  = LY_FIN_BOT_H;
  const int16_t eff_finWifiY = LY_FIN_WIFI_Y;
  const int16_t gR        = LY_FIN_GAUGE_R;
  const int16_t gaugeLeft  = LY_FIN_GL;
  const int16_t gaugeRight = LY_FIN_GR;
  const int16_t gaugeY     = LY_FIN_GY;
  const int16_t finTextY   = LY_FIN_TEXT_Y;
  const int16_t finFileY   = LY_FIN_FILE_Y;
  // 240x240 layout has no dedicated KWH Y — derive it midway between file
  // and bottom bar so the clear band sits between them.
  const int16_t finKwhY    = (LY_FIN_FILE_Y + eff_finBotY) / 2;
#endif
  const int16_t cx = scrW / 2;

  // Advances every smoother, which other screens rely on. gaugesAnimating is set
  // further down from the two slots actually on screen - this screen used not to
  // report it at all, so its arcs settled at the slow DISPLAY_UPDATE_MS tick.
  tickGaugeSmooth(s, forceRedraw);

  // === H2-style LED progress bar at 100% (y=0-5) ===
  if (forceRedraw && !glowIsActive()) {  // glow band owns the top edge
    markFrameDirty();
    drawLedProgressBar(tft, 0, 100);
  }

  // === Header bar — same as printing screen ===
#if defined(LAYOUT_HAS_LANDSCAPE)
  const int16_t finHdrY     = land ? LY_LAND_HDR_Y     : LY_HDR_Y;
  const int16_t finHdrH     = land ? LY_LAND_HDR_H     : LY_HDR_H;
  const int16_t finHdrCY    = land ? LY_LAND_HDR_CY    : LY_HDR_CY;
  const int16_t finHdrDotCY = land ? LY_LAND_HDR_DOT_CY : LY_HDR_DOT_CY;
#else
  const int16_t finHdrY     = LY_HDR_Y;
  const int16_t finHdrH     = LY_HDR_H;
  const int16_t finHdrCY    = LY_HDR_CY;
  const int16_t finHdrDotCY = LY_HDR_DOT_CY;
#endif
  // This header needs its own repaint predicate, unlike the rest of the screen.
  // A fault is raised one report AFTER gcode_state reaches FINISH, so the error
  // lands while this screen is already up and nothing else would redraw it.
  static uint32_t prevFinBadgeId = 0;
  const uint32_t finBadgeId = errorBadgeId(s);
  if (forceRedraw || finBadgeId != prevFinBadgeId) {
    prevFinBadgeId = finBadgeId;
    markFrameDirty();
    uint16_t hdrBg = dispSettings.bgColor;
    tft.fillRect(0, finHdrY, scrW, finHdrH, hdrBg);

    // Printer name (left)
    tft.setTextDatum(ML_DATUM);
    setFont(tft, FONT_BODY);
    tft.setTextColor(dispSettings.printerNameColor, hdrBg);
    const char* name = (p.config.name[0] != '\0') ? p.config.name : "Printer";
    tft.drawString(name, LY_HDR_NAME_X, finHdrCY);

    // Status badge (right). FINISH unless the shared override ladder claims the
    // slot - this used to be hardcoded, so a print that ended in an AMS fault
    // still read as a clean success while the error screen one tap away
    // described the fault in full.
    uint16_t finBadgeC;
    const bool  finOverride = stateBadgeOverrideColor(s, finBadgeC);
    const char* finBadge    = finOverride ? stateBadgeText(s) : "FINISH";
    if (!finOverride) finBadgeC = dispSettings.statusOkColor;
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(finBadgeC, hdrBg);
    setFont(tft, FONT_BODY);
    tft.fillCircle(scrW - LY_HDR_BADGE_RX - tft.textWidth(finBadge) - 10, finHdrCY, 4, finBadgeC);
    tft.drawString(finBadge, scrW - LY_HDR_BADGE_RX, finHdrCY);

    // Printer indicator dots (multi-printer)
    if (getActiveConnCount() > 1) drawPrinterDots(cx, finHdrDotCY);
  }

  // === Row 1: the two configurable gauges (#158), shared with the Ready screen ===
  {
    static uint8_t  prevFinTypes[IDLE_SLOT_COUNT] = { 0xFF, 0xFF };
    static uint32_t prevFinAirduct = 0;
    bool slotsAnim = false;
    if (drawIdlePairSlots(p.config, s, gaugeLeft, gaugeRight, gaugeY, gR,
                          prevFinTypes, &prevFinAirduct, forceRedraw, &slotsAnim)) {
      markFrameDirty();
    }
    gaugesAnimating = slotsAnim;  // only the two shown gauges drive the tick rate
  }

  // === "Print Complete!" status ===
  if (forceRedraw) {
    markFrameDirty();
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(dispSettings.finishColor, CLR_BG);
    drawFinishHeadline(cx, finTextY, scrW - 12, s);
  }

  // === File name ===
  if (forceRedraw) {
    markFrameDirty();
    tft.setTextDatum(MC_DATUM);
    setFont(tft, FONT_BODY);
    tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
    const char* finName = jobDisplayName(s);
    if (finName[0] != '\0') {
      // Trim to canvas width (font 2 ~9px/char nominal). 25 chars suited 240
      // portrait but landscape (320) can fit more — adapt to actual width by
      // shrinking until the rendered string fits in `scrW - 16`.
      char truncName[96];   // 304 px of narrow glyphs is ~76 bytes
      strncpy(truncName, finName, sizeof(truncName) - 1);
      truncName[sizeof(truncName) - 1] = '\0';
      utf8TrimPartial(truncName);
      const int16_t maxW = scrW - 16;
      while (tft.textWidth(truncName) > maxW) {
        size_t n = strlen(truncName);
        if (n <= 1) break;
        // remove one whole UTF-8 char from the end
        uint8_t removed;
        do { removed = (uint8_t)truncName[n - 1]; truncName[--n] = '\0'; }
        while (n > 0 && (removed & 0xC0) == 0x80);
      }
      tft.drawString(truncName, cx, finFileY);
    }
  }

  // === kWh used during print (between filename and bottom bar) ===
  // Issue #72: in landscape the previous formula (LY_FIN_FILE_Y +
  // eff_finBotY)/2 produced a clear band that overlapped the file name.
  // Now we use the explicit landscape KWH Y which sits below the file.
  bool tasmotaActiveHere = tasmotaIsActiveForSlot(rotState.displayIndex);
  // STRICT mapping for print kWh/cost: on single-plug "Any" config, watts can
  // be visible on both printer screens but the kWh row must NOT show plug 0's
  // value on printer 2's screen.
  float finishKwh = tasmotaGetPrintKwhUsedForSlot(rotState.displayIndex);
  float finishTariff = tasmotaTariffForSlot(rotState.displayIndex);
  bool kwhChanged = tasmotaKwhChangedForSlot(rotState.displayIndex) ||
                    (tasmotaActiveHere != prevFinTasmotaOnline) ||
                    (finishKwh != prevFinKwh);
  if (forceRedraw || kwhChanged) {
    markFrameDirty();
    const int16_t kwhY = finKwhY;
    // Two-line mode (kWh on first row, cost on second) needs vertical room.
    // 240x320 landscape: gap below kWh band is ~29px (bot bar at 216).
    // 240x320 portrait without AMS: ~63px gap (bot bar at 290).
    // 240x320 portrait WITH AMS: AMS strip starts ~10px below — single line only.
    // 240x240: only ~11px to bottom bar — single line only.
#if defined(LAYOUT_HAS_AMS_STRIP)
    const bool twoLineCost = (finishTariff > 0.0f) &&
                             (land || !(s.ams.present && s.ams.trayUnitCount > 0));
#else
    const bool twoLineCost = false;
#endif
    // FONT_BODY is 20 px tall. The old 16 px baseline gap made the kWh and
    // cost glyphs overlap by roughly 4 px on the 320x240 finish screen.
    constexpr int16_t costLineGap = 22;
    const int16_t bandH = twoLineCost ? 43 : 18;
    tft.fillRect(0, kwhY - 9, scrW, bandH, CLR_BG);
    if (finishKwh >= 0.0f) {
      setFont(tft, FONT_BODY);
      tft.setTextColor(CLR_TEXT_DIM, CLR_BG);

      char kwhBuf[24];
      if (twoLineCost || finishTariff <= 0.0f) {
        snprintf(kwhBuf, sizeof(kwhBuf), "%.3f kWh", finishKwh);
      } else {
        snprintf(kwhBuf, sizeof(kwhBuf), "%.3f kWh  (%.2f %s)",
                 finishKwh, finishKwh * finishTariff, tasmotaCurrencySymbol());
      }

      // Center icon + text as a group so longer strings don't drift right.
      const int16_t kwhTextW = tft.textWidth(kwhBuf);
      const int16_t groupW   = 16 + 4 + kwhTextW;
      const int16_t iconX    = cx - groupW / 2;
      drawIcon16(tft, iconX, kwhY - 8, icon_lightning, CLR_YELLOW);
      tft.setTextDatum(ML_DATUM);
      tft.drawString(kwhBuf, iconX + 16 + 4, kwhY);

      if (twoLineCost) {
        char costBuf[24];
        snprintf(costBuf, sizeof(costBuf), "%.2f %s",
                 finishKwh * finishTariff, tasmotaCurrencySymbol());
        tft.setTextDatum(MC_DATUM);
        tft.drawString(costBuf, cx, kwhY + costLineGap);
      }
    }
  }
  prevFinKwh = finishKwh;

  // === AMS strip (portrait, layouts with permanent AMS strip) ===
#if defined(LAYOUT_HAS_AMS_STRIP)
  if (!land && s.ams.present && s.ams.trayUnitCount > 0) {
    static uint8_t  prevFinAmsCount = 0;
    static uint8_t  prevFinAmsActive = 255;
    static uint16_t prevFinAmsColors[AMS_MAX_TRAYS] = {0};
    static bool     prevFinAmsPresent[AMS_MAX_TRAYS] = {false};
    static int8_t   prevFinAmsRemain[AMS_MAX_TRAYS];

    bool amsChanged = forceRedraw ||
                      (s.ams.trayUnitCount != prevFinAmsCount) ||
                      (s.ams.activeTray != prevFinAmsActive);
    if (!amsChanged) {
      for (uint8_t i = 0; i < s.ams.trayUnitCount * AMS_TRAYS_PER_UNIT && !amsChanged; i++) {
        amsChanged = (s.ams.trays[i].present != prevFinAmsPresent[i]) ||
                     (s.ams.trays[i].colorRgb565 != prevFinAmsColors[i]) ||
                     (s.ams.trays[i].remain != prevFinAmsRemain[i]);
      }
    }

    if (amsChanged) {
      prevFinAmsCount = s.ams.trayUnitCount;
      prevFinAmsActive = s.ams.activeTray;
      for (uint8_t i = 0; i < AMS_MAX_TRAYS; i++) {
        prevFinAmsPresent[i] = s.ams.trays[i].present;
        prevFinAmsColors[i]  = s.ams.trays[i].colorRgb565;
        prevFinAmsRemain[i]  = s.ams.trays[i].remain;
      }
      // Finished screen zone is too short (45px, barH=26) to fit filament-type
      // labels comfortably. For a single AMS we still shrink the bar cap so it
      // renders as a rectangle rather than near-square.
      int16_t finCap = (s.ams.trayUnitCount == 1) ? 20 : LY_AMS_BAR_MAX_W;
      drawAmsStrip(s.ams, LY_FIN_AMS_Y, LY_FIN_AMS_H, LY_FIN_AMS_BAR_H, finCap);
      markFrameDirty();
    }
  }
#endif

  // === Bottom status bar ===
  bool waitingForDoor = dpSettings.doorAckEnabled && s.doorSensorPresent && !s.doorAcknowledged;
  float finCurWatts = tasmotaGetWattsForSlot(rotState.displayIndex);
  bool finBatChanged = batteryStateChanged();
  bool finBottomChanged = finBatChanged || forceRedraw ||
                          (waitingForDoor != prevWaitingForDoor) ||
                          (s.doorSensorPresent && s.doorOpen != prevState.doorOpen) ||
                          (tasmotaActiveHere != prevFinTasmotaOnline) ||
                          (tasmotaActiveHere && finCurWatts != prevFinWatts);
  if (finBottomChanged) {
    markFrameDirty();
    prevWaitingForDoor = waitingForDoor;
    tft.fillRect(0, eff_finBotY, scrW, eff_finBotH, CLR_BG);
    setFont(tft, FONT_SMALL);
    if (waitingForDoor) {
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(CLR_ORANGE, CLR_BG);
      tft.drawString("Open door to dismiss", cx, eff_finWifiY);
    } else {
      drawWifiSignalIndicator(s, eff_finWifiY);

      if (tasmotaActiveHere) {
        drawIcon16(tft, cx - 20, eff_finWifiY - 8, icon_lightning, CLR_YELLOW);
        char wBuf[8];
        snprintf(wBuf, sizeof(wBuf), "%.0fW", finCurWatts);
        tft.setTextDatum(ML_DATUM);
        tft.setTextColor(CLR_TEXT_DIM, CLR_BG);
        tft.drawString(wBuf, cx - 2, eff_finWifiY);
      }
    }
    // Door status (right) — always show when sensor present
    if (s.doorSensorPresent) {
      uint16_t clr = s.doorOpen ? dispSettings.doorOpenColor : dispSettings.doorClosedColor;
      tft.setTextDatum(MR_DATUM);
      setFont(tft, FONT_SMALL);
      tft.setTextColor(clr, CLR_BG);
      if (gaugeLabels.door[0]) tft.drawString(gaugeLabels.door, scrW - 20, eff_finWifiY);
      drawIcon16(tft, scrW - 18, eff_finWifiY - 8,
                 s.doorOpen ? icon_unlock : icon_lock, clr);
    }
  }
  prevFinTasmotaOnline = tasmotaActiveHere;
  prevFinWatts = finCurWatts;
}
#endif // !DISPLAY_IS_ROUND

// ---------------------------------------------------------------------------
//  Night mode — scheduled brightness dimming
// ---------------------------------------------------------------------------
static unsigned long lastNightCheck = 0;
// lastAppliedBrightness declared near setBacklight() above

// Wake override: nightBrightness == 0 means a real blackout, and
// getEffectiveBrightness() is otherwise a pure function of the wall clock - so
// without this there is no way to express "the user just pressed the button"
// and the panel can never be woken during the night window.
static uint32_t nightWakeUntilMs = 0;
static const uint32_t NIGHT_WAKE_MS = 30000;

static bool isNightHour() {
  struct tm now;
  time_t t = time(nullptr);
  localtime_r(&t, &now);
  if (now.tm_year < (2020 - 1900)) return false;  // NTP not synced yet

  uint8_t h = now.tm_hour;
  uint8_t s = dpSettings.nightStartHour;
  uint8_t e = dpSettings.nightEndHour;

  if (s == e) return false;  // same hour = disabled
  if (s < e) return (h >= s && h < e);     // e.g. 01:00-07:00
  return (h >= s || h < e);                // e.g. 22:00-07:00 (wraps midnight)
}

// True while scheduled night dimming should be in force. Also consumed by the
// LED "off during night" option in the main loop.
bool isNightModeActive() { return dpSettings.nightModeEnabled && isNightHour(); }

// True while a button press is holding the panel awake through a blackout.
static inline bool nightWakeHeld() {
  return nightWakeUntilMs != 0 && (long)(millis() - nightWakeUntilMs) < 0;
}

// True while the night window should leave the panel fully dark. Distinct from
// isNightModeActive(): only nightBrightness == 0 blacks out, and a wake override
// suspends it. Consumed by the renderer (which stops drawing) and by the button
// path (which turns the press into a wake instead of a screen action).
bool isNightBlackout() {
  return isNightModeActive() && dpSettings.nightBrightness == 0 && !nightWakeHeld();
}

// Button press during a blackout: light the panel for NIGHT_WAKE_MS. Clearing
// lastNightCheck makes the next checkNightMode() apply it immediately rather
// than at its next tick.
void nightWake() {
  nightWakeUntilMs = millis() + NIGHT_WAKE_MS;
  lastNightCheck = 0;
}

uint8_t getEffectiveBrightness() {
  // Someone asked for the sign-in PIN: readable even at night or from sleep.
  if (currentScreen == SCREEN_PORTAL_PIN || currentScreen == SCREEN_TOUCH_TEST) return brightness;
  // A woken blackout uses the screensaver level, not full brightness - the user
  // set night to 0, so the peek stays as dim as the screensaver they tuned.
  if (isNightModeActive() && dpSettings.nightBrightness == 0 && nightWakeHeld()) {
    return dpSettings.screensaverBrightness;
  }
  if (currentScreen == SCREEN_CLOCK && !clockFullBright) {
    // During night hours, use the dimmer of the two
    if (isNightModeActive()) {
      return min(dpSettings.screensaverBrightness, dpSettings.nightBrightness);
    }
    return dpSettings.screensaverBrightness;
  }
  if (isNightModeActive()) {
    return dpSettings.nightBrightness;
  }
  return brightness;
}

void checkNightMode() {
  // Deliberately still once a minute. The blackout edge in updateDisplay() runs
  // every loop and owns both ends of the wake override, so this does not need to
  // tick fast - and must not: the portal's live brightness preview writes the
  // backlight without touching `brightness`, so a fast tick here would stamp the
  // slider back out from under the user.
  unsigned long now = millis();
  if (now - lastNightCheck < 60000) return;
  lastNightCheck = now;

  // Don't interfere with screen off
  if (currentScreen == SCREEN_OFF) return;

  uint8_t target = getEffectiveBrightness();
  if (target != lastAppliedBrightness) {
    setBacklight(target);
    lastAppliedBrightness = target;
  }
}

// ---------------------------------------------------------------------------
//  Screen: plug power on/off confirmation (#136)
// ---------------------------------------------------------------------------
// Fullscreen modal reached by double/triple-clicking the device button when a
// plug is mapped to the shown printer. Static text (question + name) is painted
// once on entry / phase change; the hold-to-confirm ring redraws every frame.
static void drawPowerConfirm() {
  PowerConfirmView v;
  if (!powerConfirmGetView(&v)) return;

  const int16_t cx = uiW() / 2;
  const int16_t cy = uiH() / 2;
  const uint16_t bg = v.warn ? TFT_RED : CLR_BG;

  static int8_t prevPhase = -1;
  static int8_t prevWarn  = -1;
  bool full = forceRedraw || prevPhase != (int8_t)v.phase || prevWarn != (int8_t)v.warn;
  prevPhase = (int8_t)v.phase;
  prevWarn  = (int8_t)v.warn;

  tft.setTextDatum(MC_DATUM);

  if (full) {
    tft.fillScreen(bg);
    markFrameDirty();
  }

  // Sending: relay command in flight (blocking). Draw once, then tell main it is
  // safe to fire the command (the frame is now committed by flushFrame()).
  if (v.phase == 2) {
    if (full) {
      setFont(tft, LY_F_LARGE);
      tft.setTextColor(CLR_TEXT, bg);
      tft.drawString("Sending...", cx, cy);
      markFrameDirty();
    }
    powerConfirmMarkSendingDrawn();
    return;
  }

  // Result: success / failure flash before returning to the prior screen.
  if (v.phase == 3) {
    if (full) {
      setFont(tft, LY_F_LARGE);
      tft.setTextColor(v.resultOk ? CLR_GREEN : CLR_ORANGE, bg);
      const char* msg = v.resultOk ? (v.desiredOn ? "Turned ON" : "Turned OFF")
                                   : "Plug offline";
      tft.drawString(msg, cx, cy);
      markFrameDirty();
    }
    return;
  }

  // Hold-to-confirm ring geometry, scaled per layout so it isn't a tiny dot on
  // the larger panels (#176). YSH raises the whole stack (title/name/ring/hints)
  // as one unit; within a layout the ring grows only downward from top cy-10-YSH,
  // so the text above never collides. 240-class layouts keep their geometry.
#if defined(DISPLAY_320x480)
  const int16_t RR = 72, RT = 16;
  const int16_t YSH = 34;               // raise the whole confirm stack
#elif defined(DISPLAY_480x480)
  const int16_t RR = 84, RT = 18;
  const int16_t YSH = 0;
#elif defined(DISPLAY_ROUND_480) || defined(DISPLAY_ROUND_466)
  const int16_t RR = LY_SC(34), RT = LY_SC(8);   // 2x the round-240 dot
  const int16_t YSH = 0;
#else
  const int16_t RR = 34, RT = 8;
  const int16_t YSH = 0;
#endif
  // LY_SC() is 1x everywhere except the 480 round profile, so these are the
  // unchanged 240/320/480 offsets and only scale up on the round 480/466 boards.
  const int16_t titleY = cy - LY_SC(70) - YSH;
  const int16_t nameY  = cy - LY_SC(44) - YSH;
  const int16_t warnY  = cy - LY_SC(16) - YSH;
  const int16_t ry     = cy + RR - LY_SC(10) - YSH;   // ring center; top = cy-10-YSH
#if !DISPLAY_IS_ROUND
  const int16_t hintY  = ry + RR + 16;         // first hint line below the ring
#endif

  // Wait-release / armed: question + name + hold ring.
  if (full) {
    setFont(tft, LY_F_BODY);
    tft.setTextColor(CLR_TEXT, bg);
    tft.drawString(v.desiredOn ? "Turn ON printer" : "Turn OFF printer", cx, titleY);

    setFont(tft, LY_F_LARGE);
    char nameBuf[28];
    snprintf(nameBuf, sizeof(nameBuf), "\"%s\"", (v.name && v.name[0]) ? v.name : "printer");
    tft.drawString(nameBuf, cx, nameY);

    if (v.warn) {
      setFont(tft, LY_F_BODY);
      tft.setTextColor(CLR_TEXT, bg);
      tft.drawString("PRINTING", cx, warnY);
    }

    setFont(tft, LY_F_SMALL);
    tft.setTextColor(CLR_TEXT_DIM, bg);
#if DISPLAY_IS_ROUND
    // The square stack (down to cy+110) runs off the bottom of the circle.
    // Keep the key instruction straight and prominent; curve the secondary
    // hint along the bottom rim (same style/constants as the printing ETA)
    // so it stays inside the circle and can't clip on the round bezel.
    tft.drawString("hold to confirm", cx, cy + LY_SC(64));
    if (v.offline) {
      tft.setTextColor(CLR_ORANGE, bg);
      tft.drawString("plug offline", cx, cy + LY_SC(82));
    }
    drawCurvedString(tft, "tap to cancel", cx, cy, LY_RND_ARC_R, true,
                     CLR_TEXT_DIM, LY_F_SMALL, LY_RND_ARC_ETA_HDEG);
#else
    tft.drawString("hold to confirm", cx, hintY);
    tft.drawString("tap to cancel",   cx, hintY + 18);
    if (v.offline) {
      tft.setTextColor(CLR_ORANGE, bg);
      tft.drawString("plug offline", cx, hintY + 36);
    }
#endif
  }

  // Hold-to-confirm ring (redraw the full track every frame, then the fill, so a
  // cancelled/restarted hold leaves no stale progress pixels).
  tft.drawArc(cx, ry, RR, RR - RT, 0, 360, CLR_TRACK);
  float p = v.progress;
  if (p < 0.0f) p = 0.0f;
  if (p > 1.0f) p = 1.0f;
  if (p > 0.003f) tft.drawArc(cx, ry, RR, RR - RT, 0, 360.0f * p, CLR_GREEN);
  markFrameDirty();
}

// ---------------------------------------------------------------------------
//  SCREEN_HMS: printer error detail
// ---------------------------------------------------------------------------
#if HAS_HMS_UI

bool hmsScreenAvailable() {
  if (!dispSettings.hmsEnabled) return false;
  if (!isPrinterConfigured(rotState.displayIndex)) return false;
  const BambuState& s = displayedPrinter().state;
  // Anything listable counts, not just what raised the badge: once the screen
  // is up, a standing code alongside the real one is worth reading.
  return s.printError != 0 || s.hmsCount > 0;
}

bool hmsScreenAlerting() {
  if (!dispSettings.hmsEnabled) return false;
  if (!isPrinterConfigured(rotState.displayIndex)) return false;
  return errorBadgeActive(displayedPrinter().state);
}

// Greedy word wrap at the current font. Breaks on spaces; a single word wider
// than the line is hard-cut rather than dropped. Table text is ASCII-folded by
// the generator, so this never has to think about multi-byte characters.
// Returns the number of lines drawn.
static uint8_t drawWrappedText(const char* text, int16_t x, int16_t y,
                               int16_t maxW, int16_t lineH, uint8_t maxLines,
                               uint16_t color, uint16_t bg, bool centered) {
  if (!text || !*text || maxLines == 0) return 0;
  char line[80];
  uint8_t drawn = 0;
  const char* p = text;
  tft.setTextDatum(centered ? TC_DATUM : TL_DATUM);
  // Opaque background on purpose: the VLW glyphs are antialiased and a
  // transparent draw would have to read the panel back to blend, which several
  // of our panels cannot do.
  tft.setTextColor(color, bg);

  while (*p && drawn < maxLines) {
    while (*p == ' ') p++;
    if (!*p) break;

    size_t fit = 0, probe = 0;
    while (p[probe]) {
      while (p[probe] && p[probe] != ' ') probe++;   // extend by one word
      if (probe >= sizeof(line)) break;
      memcpy(line, p, probe);
      line[probe] = '\0';
      if ((int16_t)tft.textWidth(line) > maxW) break;
      fit = probe;
      while (p[probe] == ' ') probe++;
    }
    if (fit == 0) {                                  // word wider than the line
      while (p[fit] && fit < sizeof(line) - 1) {
        memcpy(line, p, fit + 1);
        line[fit + 1] = '\0';
        if ((int16_t)tft.textWidth(line) > maxW) break;
        fit++;
      }
      if (fit == 0) fit = 1;
    }
    memcpy(line, p, fit);
    line[fit] = '\0';

    // Last line we are allowed to draw, with text still to come: mark it. A
    // sentence clipped by the line budget otherwise reads as a complete one -
    // "...in the tube between the filament buffer" looks like the whole
    // instruction. Shrink the line until the marker fits the same width.
    const char* rest = p + fit;
    while (*rest == ' ') rest++;
    if (drawn + 1 == maxLines && *rest) {
      size_t n = fit;
      if (n > sizeof(line) - 4) n = sizeof(line) - 4;
      for (; n > 0; n--) {
        // The shrink walks one character at a time, so it lands on a space
        // often enough to matter - "the filament ..." reads like a typo.
        while (n > 0 && p[n - 1] == ' ') n--;
        if (n == 0) break;
        memcpy(line, p, n);
        memcpy(line + n, "...", 4);
        if ((int16_t)tft.textWidth(line) <= maxW) break;
      }
      if (n == 0) { memcpy(line, p, fit); line[fit] = '\0'; }
    }

    tft.drawString(line, x, y + drawn * lineH);
    drawn++;
    p += fit;
  }
  return drawn;
}

// Official sentence for an entry, or the generic line when this board carries
// no table for the domain and when Bambu ships the code blank.
const char* hmsEntryText(const char* serial, uint32_t attr, uint32_t code) {
  if (attr) {
    const char* t = hmsLookupText(serial, attr, code);
    return t ? t : HMS_FALLBACK_TEXT;
  }
  // print_error has its own fallback: it is exempt from the undescribed-code
  // rule, so unlike an HMS entry it can genuinely be a code nobody has text for.
  const char* t = printErrorLookupText(serial, code);
  return t ? t : PRINT_ERROR_FALLBACK_TEXT;
}

// One entry's two header lines: "<MODULE> <SEVERITY>" in the severity colour,
// then the formatted code on its own line. attr == 0 means the print_error
// domain, which has no module or severity of its own.
//
// Two lines because one never fitted. In FONT_SMALL the combined
// "<MODULE> <SEVERITY>  <code>" measures 219-281 px across every label pair,
// against the 218 px an entry has to draw in on a 240 px panel - so the code's
// last group was always ellipsized away, on exactly the boards that carry no
// text table and have nothing but the code to offer. The code alone is 162 px
// at worst, inside both that budget and the round screen's 170 px.
void hmsEntryLines(uint32_t attr, uint32_t code,
                          char* labelOut, size_t labelLen,
                          char* codeOut, size_t codeLen, uint16_t* colorOut) {
  if (attr) {
    hmsFormatCode(attr, code, codeOut, codeLen);
    const uint8_t sev = hmsSeverityOf(code);
    snprintf(labelOut, labelLen, "%s %s", hmsModuleLabel(attr),
             hmsSeverityLabel(sev));
    *colorOut = errorSeverityColor(sev);
  } else {
    printErrorFormatCode(code, codeOut, codeLen);
    snprintf(labelOut, labelLen, "PRINT ERROR");
    *colorOut = CLR_RED;
  }
}

// Portal sign-in PIN. Static page: drawn once per entry (or when the PIN rolls).
static void drawPortalPin() {
  static char prevPin[8] = "";
  const char* pin = portalAuthScreenPin();
  if (!pin) return;                       // main.cpp closes the screen next loop
  if (!forceRedraw && strcmp(pin, prevPin) == 0) return;
  strlcpy(prevPin, pin, sizeof(prevPin));

  const uint16_t bg = dispSettings.bgColor;
  tft.fillScreen(bg);
  markFrameDirty();
  const int16_t W = uiW(), H = uiH(), cx = W / 2, cy = H / 2;

  tft.setTextDatum(MC_DATUM);
  setFont(tft, FONT_7SEG);
  const int16_t pinH = (int16_t)tft.fontHeight();
  setFont(tft, LY_F_BODY);
  const int16_t bodyH = (int16_t)tft.fontHeight();
  setFont(tft, LY_F_SMALL);
  const int16_t smallH = (int16_t)tft.fontHeight();

  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT, bg);
  tft.drawString("Portal PIN", cx, cy - pinH / 2 - bodyH);

  setFont(tft, FONT_7SEG);
  tft.setTextColor(dispSettings.statusOkColor, bg);
  tft.drawString(pin, cx, cy);

  setFont(tft, LY_F_SMALL);
  tft.setTextColor(CLR_TEXT_DIM, bg);
  tft.drawString("Type it in the browser", cx, cy + pinH / 2 + smallH);
  tft.drawString("Valid 2 min - tap to hide", cx, cy + pinH / 2 + smallH * 2 + 2);
}

#if HAS_TOUCH_ZONES
// Touch orientation check: + targets in the corners and centre, a dot wherever
// the finger is, and the last tap's screen / raw coordinates at the bottom.
static void drawTouchTest() {
  static int16_t prevX = -1, prevY = -1;
  static int16_t prevTapX = -1, prevTapY = -1;
  const int16_t W = uiW(), H = uiH(), cx = W / 2, cy = H / 2;
  const uint16_t bg = TFT_BLACK;
  setFont(tft, LY_F_SMALL);
  const int16_t smallH = (int16_t)tft.fontHeight();

  if (forceRedraw) {
    tft.fillScreen(bg);
    markFrameDirty();
#if DISPLAY_IS_ROUND
    // Keep all 4 outer + targets inside the circular bezel.
    const int16_t m = W / 4 - 8, a = 10;
    const int16_t px[5] = {(int16_t)(cx - m), (int16_t)(cx + m), (int16_t)(cx - m), (int16_t)(cx + m), cx};
    const int16_t py[5] = {(int16_t)(cy - m), (int16_t)(cy - m), (int16_t)(cy + m), (int16_t)(cy + m), cy};
#else
    const int16_t m = 12, a = 8;
    const int16_t px[5] = {m, (int16_t)(W - 1 - m), m, (int16_t)(W - 1 - m), cx};
    const int16_t py[5] = {m, m, (int16_t)(H - 1 - m), (int16_t)(H - 1 - m), cy};
#endif
    for (int i = 0; i < 5; i++) {
      tft.drawFastHLine(px[i] - a, py[i], 2 * a + 1, TFT_YELLOW);
      tft.drawFastVLine(px[i], py[i] - a, 2 * a + 1, TFT_YELLOW);
      touchZoneSet(TZ_TEST_TARGET, i, px[i] - 24, py[i] - 24, 48, 48);
    }
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, bg);
    tft.drawString("Touch test", cx, cy - 3 * smallH);
    tft.setTextColor(CLR_TEXT_DIM, bg);
    tft.drawString("Tap the + marks", cx, cy - 2 * smallH);
    tft.drawString("Hold still 2 s to exit", cx, cy + 2 * smallH);
    prevX = prevY = prevTapX = prevTapY = -1;
  }

  int16_t rx, ry, x, y;
  if (buttonTouchRaw(&rx, &ry)) {
    touchRawToScreen(rx, ry, &x, &y);
    if (x != prevX || y != prevY) {
      tft.fillCircle(x, y, 3, TFT_CYAN);
      markFrameDirty();
      prevX = x; prevY = y;
    }
  }

  TouchTestTap t;
  if (touchTestTaps(&t, 1) && (t.x != prevTapX || t.y != prevTapY)) {
    prevTapX = t.x; prevTapY = t.y;
    tft.drawCircle(t.x, t.y, 6, TFT_GREEN);
    if (t.zone == TZ_TEST_TARGET) {   // hit-zone check: the target turns green
#if DISPLAY_IS_ROUND
      const int16_t m = W / 4 - 8, a = 10;
      const int16_t tx = (t.arg == 4) ? cx : (t.arg & 1) ? (int16_t)(cx + m) : (int16_t)(cx - m);
      const int16_t ty = (t.arg == 4) ? cy : (t.arg & 2) ? (int16_t)(cy + m) : (int16_t)(cy - m);
#else
      const int16_t m = 12, a = 8;
      const int16_t tx = (t.arg == 4) ? cx : (t.arg & 1) ? (int16_t)(W - 1 - m) : m;
      const int16_t ty = (t.arg == 4) ? cy : (t.arg & 2) ? (int16_t)(H - 1 - m) : m;
#endif
      tft.fillRect(tx - a, ty - 1, 2 * a + 1, 3, TFT_GREEN);
      tft.fillRect(tx - 1, ty - a, 3, 2 * a + 1, TFT_GREEN);
    }
    char line[40];
    snprintf(line, sizeof(line), "x%d y%d  raw %d,%d", t.x, t.y, t.rx, t.ry);
    const int16_t ly = cy + 3 * smallH + 2;
    tft.fillRect(0, ly - smallH / 2 - 1, W, smallH + 2, bg);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_GREEN, bg);
    tft.drawString(line, cx, ly);
    markFrameDirty();
  }
}
// The 320x480 boards have the row height for the 24 px face.
#if defined(DISPLAY_320x480) && HAS_CARD_SKIN
static const FontID  AMSD_F_MAIN = FONT_SMALL_2X, AMSD_F_SUB = LY_F_BODY;
static const int16_t AMSD_SWATCH = 56;
#else
static const FontID  AMSD_F_MAIN = LY_F_BODY, AMSD_F_SUB = LY_F_SMALL;
static const int16_t AMSD_SWATCH = 40;
#endif

// One AMS unit in full: header (name, temperature, humidity, drying) and a row
// per tray (colour, full type, % left and grams). Each part repaints only when
// its own data changes.
static uint32_t amsMix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }

#if DISPLAY_IS_ROUND
// Horizontal inset for a vertical band [y, y+h) so both edges stay inside the
// circular bezel (with a small safety margin).
static int16_t roundBandPad(int16_t y, int16_t h, int16_t W, int16_t H) {
  const int32_t cx = W / 2, cy = H / 2;
  const int32_t rSafe = (W < H ? W : H) / 2 - 14;
  int32_t dy1 = y - cy;          if (dy1 < 0) dy1 = -dy1;
  int32_t dy2 = (y + h) - cy;    if (dy2 < 0) dy2 = -dy2;
  const int32_t dy = (dy1 > dy2) ? dy1 : dy2;
  if (dy >= rSafe) return (int16_t)(cx - 40);
  const int32_t halfW = (int32_t)sqrtf((float)(rSafe * rSafe - dy * dy));
  int16_t pad = (int16_t)(cx - halfW);
  return pad < 24 ? 24 : pad;
}
#endif

static void drawAmsDetailRow(const AmsTray& t, bool active, const char* slot,
                             int16_t y, int16_t h, int16_t W) {
  const uint16_t bg = dispSettings.bgColor;
  tft.fillRect(0, y, W, h, bg);
#if DISPLAY_IS_ROUND
  const int16_t pad = roundBandPad(y, h, W, uiH());
#else
  const int16_t pad = 8;
#endif
  const int16_t sw = (h - 8 < AMSD_SWATCH) ? h - 8 : AMSD_SWATCH;  // swatch side
  const int16_t sy = y + (h - sw) / 2;
  if (t.present) {
    tft.fillRoundRect(pad, sy, sw, sw, 4, t.colorRgb565);
    tft.drawRoundRect(pad, sy, sw, sw, 4, CLR_TEXT_DIM);  // dark spools on a dark bg
  } else {
    tft.drawRoundRect(pad, sy, sw, sw, 4, CLR_TEXT_DIM);
  }
  if (active) {
    tft.drawRoundRect(pad - 3, sy - 3, sw + 6, sw + 6, 6, CLR_TEXT);
    tft.drawRoundRect(pad - 2, sy - 2, sw + 4, sw + 4, 5, CLR_TEXT);
  }

  // Amount on the right: % big, grams small underneath when the spool has a weight.
  char pct[8], grams[12] = "";
  if (!t.present)       strlcpy(pct, "", sizeof(pct));
  else if (t.remain < 0) strlcpy(pct, "--", sizeof(pct));
  else                  snprintf(pct, sizeof(pct), "%d%%", t.remain > 100 ? 100 : t.remain);
  if (t.present && t.remain >= 0 && t.weightG > 0)
    snprintf(grams, sizeof(grams), "%dg",
             (int)(((int32_t)(t.remain > 100 ? 100 : t.remain) * t.weightG + 50) / 100));
  const int16_t cy = y + h / 2;
  setFont(tft, AMSD_F_MAIN);
  const int16_t bodyH = (int16_t)tft.fontHeight();
  int16_t amountW = tft.textWidth("100%");
  tft.setTextColor(CLR_TEXT, bg);
  tft.setTextDatum(grams[0] ? BR_DATUM : MR_DATUM);
  tft.drawString(pct, W - pad, grams[0] ? cy + 1 : cy);
  setFont(tft, AMSD_F_SUB);
  if (tft.textWidth("1000g") > amountW) amountW = tft.textWidth("1000g");
  if (grams[0]) {
    tft.setTextDatum(TR_DATUM);
    tft.setTextColor(CLR_TEXT_DIM, bg);
    tft.drawString(grams, W - pad, cy + 2);
  }

  // Type, full name, between swatch and amount.
  const int16_t tx = pad + sw + 10;
  const int16_t tw = W - pad - amountW - 8 - tx;
  char buf[24];
  setFont(tft, AMSD_F_MAIN);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(t.present ? CLR_TEXT : CLR_TEXT_DIM, bg);
  const char* name = !t.present ? "Empty" : (t.type[0] ? t.type : "Unknown");
  tft.drawString(ellipsizeToWidth(tft, name, tw, buf, sizeof(buf)), tx, cy - bodyH / 4);
  // Slot code under the name (A1..D4), the way the printer names it.
  char sub[24];
  snprintf(sub, sizeof(sub), active ? "%s - In use" : "%s", slot);
  setFont(tft, AMSD_F_SUB);
  tft.setTextColor(CLR_TEXT_DIM, bg);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(sub, tx, cy + bodyH / 4 + 1);
}

static void drawAmsDetail() {
  static uint32_t prevHdr = 0;
  static uint32_t prevRow[AMS_TRAYS_PER_UNIT] = {0};
  static uint8_t  prevTc = 0;
  const AmsState& a = displayedPrinter().state.ams;
  const uint8_t ui = amsDetailUnitIndex();
  if (ui >= a.trayUnitCount || ui >= AMS_TRAY_UNITS) return;   // main.cpp closes it next loop
  const AmsUnit& u = a.units[ui];
  uint8_t tc = u.trayCount ? u.trayCount : AMS_TRAYS_PER_UNIT;
  if (tc > AMS_TRAYS_PER_UNIT) tc = AMS_TRAYS_PER_UNIT;

  const int16_t W = uiW(), H = uiH();
  const uint16_t bg = dispSettings.bgColor;
  setFont(tft, AMSD_F_MAIN);
  const int16_t bodyH = (int16_t)tft.fontHeight();
  setFont(tft, AMSD_F_SUB);
  const int16_t smallH = (int16_t)tft.fontHeight();
  const bool drying = u.dryRemainMin > 0;
#if DISPLAY_IS_ROUND
  const int16_t topY = LY_SC(26);
  const int16_t hdrH = bodyH + 10 + (drying ? smallH + 4 : 0);
  const int16_t footH = smallH + LY_SC(22);
  const int16_t footY = H - LY_SC(14);
  const int16_t hdrPad = roundBandPad(topY, hdrH, W, H);
#else
  const int16_t topY = 0;
  const int16_t hdrH = bodyH + 10 + (drying ? smallH + 4 : 0);
  const int16_t footH = smallH + 6;
  const int16_t footY = H - 2;
  const int16_t hdrPad = 8;
#endif
  const bool full = forceRedraw || tc != prevTc;
  if (full) {
    tft.fillScreen(bg);
    prevHdr = 0;
    memset(prevRow, 0, sizeof(prevRow));
    prevTc = tc;
    setFont(tft, AMSD_F_SUB);
    tft.setTextDatum(BC_DATUM);
    tft.setTextColor(CLR_TEXT_DIM, bg);
    tft.drawString("Tap to close", W / 2, footY);
    markFrameDirty();
  }

  // Header
  uint32_t hh = amsMix(amsMix(amsMix(2166136261u, (uint32_t)(int)(u.temp * 10)),
                              (u.humidityRaw << 8) | u.humidity), u.dryRemainMin);
  hh = amsMix(hh, (uint32_t)drying << 16 | ui);
  if (full || hh != prevHdr) {
    prevHdr = hh;
    tft.fillRect(0, topY, W, hdrH, bg);
    char label[64];
    if (!formatAmsSplitLabel(label, sizeof(label), a, ui))
      formatAmsLetterLabel(label, sizeof(label), ui);
    const int16_t y = topY + 5 + bodyH / 2;
    setFont(tft, AMSD_F_MAIN);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(CLR_TEXT, bg);
    tft.drawString(label, hdrPad, y);

    char hum[12], tmp[10];
    if (u.humidityRaw > 0) snprintf(hum, sizeof(hum), "RH %u%%", u.humidityRaw);
    else                   snprintf(hum, sizeof(hum), "RH -");
    snprintf(tmp, sizeof(tmp), "%d", (int)(u.temp + (u.temp >= 0 ? 0.5f : -0.5f)));
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(amsHumidityColor(u.humidityRaw, u.humidity, true), bg);
    int16_t x = W - hdrPad;
    tft.drawString(hum, x, y);
    x -= tft.textWidth(hum) + 14;
    // Temperature with a drawn degree mark, as drawCelsiusUnit() does.
    tft.setTextColor(CLR_TEXT, bg);
    tft.drawString("C", x, y);
    x -= tft.textWidth("C") + 2;
    tft.drawCircle(x - 2, y - bodyH / 4, 2, CLR_TEXT);
    x -= 6;
    tft.drawString(tmp, x, y);

    if (drying) {
      char dry[32];
      snprintf(dry, sizeof(dry), "Drying - %uh %02um left", u.dryRemainMin / 60, u.dryRemainMin % 60);
      setFont(tft, AMSD_F_SUB);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(CLR_ORANGE, bg);
      tft.drawString(dry, hdrPad, topY + bodyH + 10 + smallH / 2);
    }
    tft.drawFastHLine(hdrPad, topY + hdrH - 1, W - 2 * hdrPad, CLR_TEXT_DIM);
    markFrameDirty();
  }

  // Tray rows share what is left between header and footer.
  const int16_t areaY = topY + hdrH + 2, areaH = H - footH - areaY;
  const int16_t rowH = areaH / tc;
  for (uint8_t t = 0; t < tc; t++) {
    const uint8_t idx = ui * AMS_TRAYS_PER_UNIT + t;
    const AmsTray& tr = a.trays[idx];
    const bool active = (idx == a.activeTray);
    uint32_t rh = amsMix(amsMix(amsMix(amsMix(2166136261u, tr.present), tr.colorRgb565),
                                (uint8_t)tr.remain), tr.weightG);
    rh = amsMix(amsMix(rh, active), hdrH);
    for (const char* c = tr.type; *c; c++) rh = amsMix(rh, (uint8_t)*c);
    if (!full && rh == prevRow[t]) continue;
    prevRow[t] = rh;
    char slot[8];
    if (amsUnitIsSplit(a, ui)) snprintf(slot, sizeof(slot), "%u", (unsigned)(u.trayBase + t + 1));
    else                       snprintf(slot, sizeof(slot), "%c%u", 'A' + ui, (unsigned)(t + 1));
    drawAmsDetailRow(tr, active, slot, areaY + t * rowH, rowH, W);
    markFrameDirty();
  }
}
#endif

static void drawHmsScreen() {
  PrinterSlot& p = displayedPrinter();
  BambuState& s = p.state;

  // Only the error set and the printer name can change under this screen, and
  // both move the badge identity - so one comparison covers the whole page.
  static uint32_t prevHmsPageId = 0;
  static uint8_t  prevHmsCount = 0xFF;
  const uint32_t pageId = errorBadgeId(s) ^ ((uint32_t)s.hmsCount << 8) ^ s.printError;
  if (!forceRedraw && pageId == prevHmsPageId && s.hmsCount == prevHmsCount) return;
  prevHmsPageId = pageId;
  prevHmsCount  = s.hmsCount;

  const uint16_t bg = dispSettings.bgColor;
  tft.fillScreen(bg);
  markFrameDirty();

  const int16_t W = uiW(), H = uiH();
  const int16_t cx = W / 2;
  const bool hasPrintError = (s.printError != 0);
  const uint8_t total = (uint8_t)(s.hmsCount + (hasPrintError ? 1 : 0));

  setFont(tft, LY_F_SMALL);
  const int16_t smallH = (int16_t)tft.fontHeight();
  setFont(tft, LY_F_BODY);
  const int16_t bodyH = (int16_t)tft.fontHeight();

#if DISPLAY_IS_ROUND
  // Round: no room for a list. Worst entry only, centered inside a chord-safe
  // band, with the count of everything else below it.
  // Width and font both double on the 480 profile, so the effective character
  // capacity is the same ~93 - this screen does not gain the rectangular 157.
  const int16_t maxW = LY_SC(170);
  const int16_t topY = cx - LY_SC(78);
  uint32_t attr = 0, code = s.printError;
  if (!hasPrintError && s.hmsCount > 0) { attr = s.hms[0].attr; code = s.hms[0].code; }

  tft.setTextDatum(TC_DATUM);
  setFont(tft, LY_F_BODY);
  tft.setTextColor(CLR_TEXT, bg);
  tft.drawString("Printer error", cx, topY);

  if (total > 0) {
    char label[32], codeStr[HMS_CODE_STR_LEN];
    uint16_t hlColor = CLR_RED;
    hmsEntryLines(attr, code, label, sizeof(label), codeStr, sizeof(codeStr), &hlColor);
    setFont(tft, LY_F_SMALL);
    char clipped[64];
    const int16_t hdrY = topY + bodyH + LY_SC(4);
    tft.setTextColor(hlColor, bg);
    tft.drawString(ellipsizeToWidth(tft, label, maxW, clipped, sizeof(clipped)),
                   cx, hdrY);
    // The code goes in the gap this layout already left between the header and
    // the sentence, so nothing below it moves.
    tft.setTextColor(CLR_TEXT_DIM, bg);
    tft.drawString(codeStr, cx, hdrY + smallH + 1);
    drawWrappedText(hmsEntryText(p.config.serial, attr, code), cx,
                    topY + bodyH + LY_SC(6) + smallH * 2,
                    maxW, smallH + LY_SC(2), 3, CLR_TEXT, bg, /*centered=*/true);
    if (total > 1) {
      char more[16];
      snprintf(more, sizeof(more), "+%u more", (unsigned)(total - 1));
      tft.setTextDatum(TC_DATUM);
      tft.setTextColor(CLR_TEXT_DIM, bg);
      tft.drawString(more, cx, cx + LY_SC(46));
    }
  }
  drawCurvedString(tft, "tap to close", cx, cx, LY_RND_ARC_R, true,
                   CLR_TEXT_DIM, LY_F_SMALL, LY_RND_ARC_ETA_HDEG);
#else
  const int16_t margin = 6;
  const int16_t maxW = W - 2 * margin;
  int16_t y = 4;

  tft.setTextDatum(TC_DATUM);
  setFont(tft, FONT_BODY);
  tft.setTextColor(CLR_TEXT, bg);
  tft.drawString("Printer error", cx, y);
  y += bodyH + 1;

  setFont(tft, FONT_SMALL);
  tft.setTextColor(CLR_TEXT_DIM, bg);
  char clipped[48];
  const char* name = (p.config.name[0] != '\0') ? p.config.name : "Printer";
  tft.drawString(ellipsizeToWidth(tft, name, maxW, clipped, sizeof(clipped)), cx, y);
  y += smallH + 3;
  tft.drawFastHLine(margin, y, maxW, CLR_TRACK);
  y += 5;

  // Footer first: the entry loop needs to know where it must stop.
  const int16_t footY = H - smallH - 3;
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(CLR_TEXT_DIM, bg);
  tft.drawString("tap to close", cx, footY);

  uint8_t shown = 0;
  for (uint8_t i = 0; i < total; i++) {
    const bool isPe = hasPrintError && i == 0;
    const uint32_t attr = isPe ? 0 : s.hms[hasPrintError ? i - 1 : i].attr;
    const uint32_t code = isPe ? s.printError : s.hms[hasPrintError ? i - 1 : i].code;

    // Cap the wrap at whatever is left above the footer. footY is the footer's
    // own top edge (it is drawn TC_DATUM downwards), so it is already the
    // content limit - reserving another smallH on top of it threw away a usable
    // line. One line stays reserved while anything can still follow this entry:
    // the "+N more" footnote is the only hint that the list is truncated, and
    // letting the text fill the last gap would silently delete it. The final
    // entry of a complete list has nothing to warn about, so it gets the lot.
    // The reserve is smallH + 4, not smallH: the footnote is preceded by the
    // same 4 px gap that separates entries, and reserving only its glyph box
    // leaves it 2 px short of fitting in the worst case.
    const bool moreCanFollow = (i + 1 < total) || s.hmsOverflow;
    const int16_t wrapFloor = moreCanFollow ? (int16_t)(footY - (smallH + 4)) : footY;

    // A block is only worth starting if its two header lines AND one line of its
    // sentence fit under the very floor the wrap will measure against. Gating on
    // footY instead was wrong in both directions: it let an entry claim the two
    // header lines and then find no room at all for its text, and the wasted
    // height pushed the "+N more" footnote off the screen - the truncation
    // marker disappearing is exactly what the reserve above exists to prevent.
    // Header lines advance y by smallH + 1 each and one wrapped line consumes
    // smallH + 2, hence 3 * smallH + 4.
    if (y + 3 * smallH + 4 > wrapFloor) break;

    char label[32], codeStr[HMS_CODE_STR_LEN];
    uint16_t hlColor = CLR_RED;
    hmsEntryLines(attr, code, label, sizeof(label), codeStr, sizeof(codeStr), &hlColor);

    // The colour bar spans both header lines - it marks the entry, not the word.
    tft.fillRect(margin, y + 3, 4, 2 * (smallH + 1) - 5, hlColor);
    setFont(tft, FONT_SMALL);
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(hlColor, bg);
    char hlClip[64];
    tft.drawString(ellipsizeToWidth(tft, label, maxW - 10, hlClip, sizeof(hlClip)),
                   margin + 8, y);
    y += smallH + 1;
    tft.setTextColor(CLR_TEXT_DIM, bg);
    tft.drawString(codeStr, margin + 8, y);
    y += smallH + 1;

    // Never past 4 lines - one long sentence must not push every other entry off
    // the screen. n lines occupy n * (smallH + 2) - 2 px, so this exact form
    // leaves a 2 px gap above the floor and nothing more. The block-start test
    // above guarantees at least one line fits, so this is never zero.
    int16_t roomLines = (wrapFloor - y) / (smallH + 2);
    if (roomLines > 4) roomLines = 4;
    const uint8_t lines = drawWrappedText(hmsEntryText(p.config.serial, attr, code), margin + 8, y,
                                          maxW - 10, smallH + 2, (uint8_t)roomLines,
                                          CLR_TEXT, bg, /*centered=*/false);
    y += lines * (smallH + 2) + 4;
    shown++;
  }

  const uint8_t hidden = (uint8_t)(total - shown + (s.hmsOverflow ? s.hmsTotal - s.hmsCount : 0));
  // Fits when the glyph box ends at or before the footer's top edge.
  if (hidden > 0 && y + smallH <= footY) {
    char more[20];
    snprintf(more, sizeof(more), "+%u more", (unsigned)hidden);
    setFont(tft, FONT_SMALL);
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(CLR_TEXT_DIM, bg);
    tft.drawString(more, margin + 8, y);
  }
#endif
  tft.setTextDatum(MC_DATUM);
}

#endif  // HAS_HMS_UI

// Screens the edge glow may animate on. Finish and failure announcements are
// tied to the print dashboard, but an error can be raised on a printer that is
// merely idle - and opening the error screen must not cancel the very glow that
// announced the error. So an error episode gets those two screens as well.
static bool glowScreenEligible() {
  if (currentScreen == SCREEN_FINISHED || currentScreen == SCREEN_PRINTING) return true;
  if (glowTestRunning()) return true;
  return glowIsErrorEpisode() &&
         (currentScreen == SCREEN_IDLE || currentScreen == SCREEN_HMS);
}

// ---------------------------------------------------------------------------
//  Main update (called from loop)
// ---------------------------------------------------------------------------
#if HAS_UI_LVGL
static bool screenCaptureActive();
#endif

void updateDisplay() {
  // Night blackout (nightBrightness == 0): paint the panel black once and stop
  // rendering for the rest of the window. Backlight 0 alone is not enough -
  // boards with no backlight pin (7-pin round GC9A01) have no dimming at all,
  // so blanking the framebuffer is what actually makes them dark. SCREEN_OFF is
  // excluded because it is already a blackout and owns its own backlight.
  {
    static bool prevBlackout = false;
    // SCREEN_POWER_CONFIRM is excluded too: its PC_SENDING phase waits on the
    // renderer to report the frame drawn, so blanking it mid-handshake would
    // stall the modal until morning.
    bool blackout = (currentScreen != SCREEN_OFF) &&
                    (currentScreen != SCREEN_POWER_CONFIRM) &&
                    (currentScreen != SCREEN_PORTAL_PIN) &&
                    (currentScreen != SCREEN_TOUCH_TEST) && isNightBlackout();
    if (blackout != prevBlackout) {
      prevBlackout = blackout;
      setBacklight(getEffectiveBrightness());
      tft.fillScreen(blackout ? TFT_BLACK : dispSettings.bgColor);
      markFrameDirty();
      if (!blackout) {
        // Woken: repaint the live screen from scratch this tick.
        forceRedraw = true;
        lastDisplayUpdate = 0;
        triggerDisplayTransition();  // caches went stale while we were dark
      }
    }
    if (blackout) return;
  }

#if !DISPLAY_IS_ROUND
  // Shimmer runs at its own cadence (~40fps), independent of display refresh.
  // Round displays have no top LED bar (the rim ring replaces it), no shimmer.
  bool shimmer = currentScreen == SCREEN_PRINTING && !glowIsActive();
#if HAS_UI_LVGL
  if (uiLvglOwnsScreen()) shimmer = false;
#endif
  if (shimmer) {
    // The glow band owns the top edge while it runs - shimmer would fight it.
    // Card has no LED bar; it shimmers its own progress bar instead.
    if (cardShownLast) {
      if (tickCardShimmer()) markFrameDirty();
      if (tickCardMarquee()) markFrameDirty();
    } else {
      BambuState& sh = displayedPrinter().state;
      tickProgressShimmer(tft, 0, sh.progress, sh.printing);
      markFrameDirty();
    }
  }
  if (cardShownLast && tickCardColon()) markFrameDirty();
  if ((currentScreen == SCREEN_IDLE || currentScreen == SCREEN_DRY_PEEK) &&
      isPrinterConfigured(rotState.displayIndex)) {
    BambuState& sh = displayedPrinter().state;
    if (sh.ams.anyDrying) {
      uint8_t dp = 0;
      AmsUnit* du = nullptr;
      for (uint8_t i = 0; i < sh.ams.unitCount; i++) {
        if (sh.ams.units[i].dryRemainMin > 0) { du = &sh.ams.units[i]; break; }
      }
      if (du && du->dryTotalMin > 0 && du->dryRemainMin <= du->dryTotalMin)
        dp = 100 - (uint8_t)((uint32_t)du->dryRemainMin * 100 / du->dryTotalMin);
      tickProgressShimmer(tft, 0, dp, true);
      markFrameDirty();
    }
  }
  // Pong clock runs at ~50fps, independent of display refresh
#if HAS_UI_LVGL
  const bool classicPong = !uiLvglOwnsScreen();
#else
  const bool classicPong = true;
#endif
  if (classicPong && currentScreen == SCREEN_CLOCK && dispSettings.pongClock) {
    tickPongClock();
    markFrameDirty();
  }

  // Edge glow: animates on the finished screen and on the printing screen
  // (kept up after finish via kps, or showing FAILED). Paces itself like the
  // shimmer; any other screen dismisses it (sleep, clock, modals, dry peek).
  // The web-UI test preview runs on whatever screen is up.
  if (glowScreenEligible()) {
    if (glowTick(tft, rotState.displayIndex, false)) markFrameDirty();
  } else if (glowIsArmed()) {
    // Armed covers the dark reminder pause: leaving the eligible screens
    // cancels the whole reminder cycle, not just a band mid-draw.
    glowDismiss();
  }
  if (glowConsumeCleanup()) {
    // Band pixels were handed back - repaint the base screen underneath,
    // bypassing the throttle so the edges don't sit blank for a tick.
    forceRedraw = true;
    lastDisplayUpdate = 0;
    markFrameDirty();
  }
#endif // !DISPLAY_IS_ROUND

#if DISPLAY_IS_ROUND
  // Until the throttled pass below repaints, the frame still shows the previous
  // screen (or a blank one) - no animation may draw on top of it.
  const bool baseFrameReady = currentScreen == prevScreen && !forceRedraw;

  // Experimental progress-arc shimmer, per skin: Rim + Rings sweep the full
  // circle (Rings on its outer progress ring), Speedo sweeps its 240-deg arc.
  // Suppressed while the glow owns the rim ring - both draw the outer band.
  if (baseFrameReady && currentScreen == SCREEN_PRINTING && !glowIsActive()) {
    BambuState& sh = displayedPrinter().state;
    uint16_t ringColor = roundProgressColor(sh);
    const int16_t cx = SCREEN_W / 2;
    // Sweep in every printer state, not just while printing: gating on
    // sh.printing froze the bright band mid-ring when FINISH landed with the
    // dashboard still up (e.g. sitting at 100%). Paused/failed rings shimmer
    // in their override tint, which also keeps the band matching the ring.
    switch (dispSettings.roundSkin) {
      case 1:  // Speedo
        tickSpeedoShimmer(tft, cx, cx, LY_RND_SPD_R, LY_RND_SPD_T,
                          sh.progress, ringColor, true);
        break;
      case 2:  // Rings (outer progress ring)
        tickRimShimmer(tft, cx, cx, LY_RND_RGS_R1, LY_RND_RGS_T,
                       sh.progress, ringColor, true);
        break;
      default: // Rim
        tickRimShimmer(tft, cx, cx, LY_RND_RING_R, LY_RND_RING_T,
                       sh.progress, ringColor, true);
        break;
    }
    markFrameDirty();
  }

  // Edge glow ring - same eligibility + dismissal contract as the rectangular
  // panels (see the !DISPLAY_IS_ROUND block above). Drawn after the shimmer so
  // it owns the rim band while active; cleanup forces a base repaint that
  // restores the gold rim / progress ring underneath.
  if (glowScreenEligible()) {
    if (baseFrameReady && glowTick(tft, rotState.displayIndex, false)) markFrameDirty();
  } else if (glowIsArmed()) {
    glowDismiss();
  }
  if (glowConsumeCleanup()) {
    forceRedraw = true;
    lastDisplayUpdate = 0;
    markFrameDirty();
  }
#endif

  unsigned long now = millis();
  unsigned long interval = gaugesAnimating ? GAUGE_ANIM_MS : DISPLAY_UPDATE_MS;
  if (now - lastDisplayUpdate < interval) return;
  lastDisplayUpdate = now;

  // Detect screen change
  if (currentScreen != prevScreen) {
    // Restore backlight when leaving SCREEN_OFF or SCREEN_CLOCK
    if ((prevScreen == SCREEN_OFF || prevScreen == SCREEN_CLOCK) &&
        currentScreen != SCREEN_OFF && currentScreen != SCREEN_CLOCK) {
      setBacklight(getEffectiveBrightness());
    }
    // Reset text size in case Pong clock left it scaled up
    tft.setTextSize(1);
    tft.fillScreen(currentScreen == SCREEN_OFF ? TFT_BLACK : dispSettings.bgColor);
    markFrameDirty();
    forceRedraw = true;
    if (currentScreen == SCREEN_CONNECTING_WIFI || currentScreen == SCREEN_CONNECTING_MQTT) {
      connectScreenStart = millis();
    }
    resetActiveClockCache();
    if (currentScreen == SCREEN_CLOCK) {
      setBacklight(getEffectiveBrightness());  // dim for screensaver
    }
    prevScreen = currentScreen;
  }

  // Grid-mode toggles (landscape-8 / portrait-9): flipping either mid-frame
  // leaves pixels from the previous layout on screen (the AMS sidebar, the
  // AMS strip, or a now-unused column/row) until something else forces a
  // redraw. Treat it like a screen change so the next frame paints clean.
  static bool prev8Slots = dispSettings.landscape8Slots;
  static bool prev9Slots = dispSettings.portrait9Slots;
  if (prev8Slots != dispSettings.landscape8Slots ||
      prev9Slots != dispSettings.portrait9Slots) {
    tft.fillScreen(dispSettings.bgColor);
    markFrameDirty();
    forceRedraw = true;
    // The clock ignores forceRedraw (private digit cache), so reset it after the
    // fillScreen or it stays blank until the next minute/hour roll.
    resetActiveClockCache();
    prev8Slots = dispSettings.landscape8Slots;
    prev9Slots = dispSettings.portrait9Slots;
  }

  if (!cardSkinActive()) cardRelease();   // style switched off: give the RAM back on any screen
  cardShownNow = false;
#if HAS_TOUCH_ZONES
  if (forceRedraw) touchZonesClear();     // renderers re-register on this pass
#endif
  // On the large screens LVGL draws these itself (a screenshot still wants them).
#if HAS_UI_LVGL
  const bool lvglDraws = uiLvglOwnsScreen() && !screenCaptureActive();
#else
  const bool lvglDraws = false;
#endif
  switch (currentScreen) {
    case SCREEN_SPLASH:
      // Splash shown in initDisplay(), auto-advance handled by main.cpp
      break;

    case SCREEN_AP_MODE:
      if (forceRedraw && !lvglDraws) drawAPMode();
      break;

    case SCREEN_CONNECTING_WIFI:
      if (!lvglDraws) drawConnectingWiFi();
      break;

    case SCREEN_WIFI_CONNECTED:
      if (!lvglDraws) drawWiFiConnected();
      break;

    case SCREEN_CONNECTING_MQTT:
      if (!lvglDraws) drawConnectingMQTT();
      break;

    case SCREEN_OTA_UPDATE:
      if (!lvglDraws) drawOtaUpdate();
      break;

    case SCREEN_IDLE:
      if (!lvglDraws) drawIdle();
      break;

    case SCREEN_DRY_PEEK:
      // Same renderer as the idle drying screen (#150). updateDisplay() already
      // cleared the panel and set forceRedraw on the state change, so the
      // renderer's prev* caches repaint from scratch on entry and the print
      // screen repaints in full on the way out.
      if (!lvglDraws) drawIdleDrying(displayedPrinter());
      break;

    case SCREEN_PRINTING:
      if (!lvglDraws) drawPrinting();
      break;

    case SCREEN_SPLIT:
      drawSplit();
      break;

    case SCREEN_CAMERA:
#if BOARD_HAS_CAMERA
      drawCameraFullscreen();
#endif
      break;

    case SCREEN_POWER_CONFIRM:
      if (!lvglDraws) drawPowerConfirm();
      break;

    case SCREEN_HMS:
#if HAS_HMS_UI
      if (!lvglDraws) drawHmsScreen();
#endif
      break;

    case SCREEN_PORTAL_PIN:
      if (!lvglDraws) drawPortalPin();
      break;

    case SCREEN_TOUCH_TEST:
#if HAS_TOUCH_ZONES
      drawTouchTest();
#endif
      break;

    case SCREEN_AMS_DETAIL:
#if HAS_TOUCH_ZONES
      drawAmsDetail();
#endif
      break;

    case SCREEN_FINISHED:
      if (!lvglDraws) drawFinished();
      break;

    case SCREEN_CLOCK:
#if DISPLAY_IS_ROUND
      // No pong on round: rectangular walls don't fit the circle. The pong
      // setting is simply ignored and the watch-face clock always draws.
      drawClock();
#else
      if (!dispSettings.pongClock && !lvglDraws) drawClock();
      // Pong clock is ticked before the throttle (above)
#endif
      break;

    case SCREEN_OFF:
      if (forceRedraw) {
        tft.fillScreen(TFT_BLACK);
        markFrameDirty();
        setBacklight(0);
        triggerDisplayTransition();  // clear gauge cache so wake shows fresh data
      }
      break;
  }

  cardShownLast = cardShownNow;

#if !DISPLAY_IS_ROUND
  // The base screen may have just repainted over the band (forceRedraw, gauge
  // updates) - put it back in the same frame so the glow keeps the edge.
  if (glowIsActive() && glowScreenEligible()) {
    if (glowTick(tft, rotState.displayIndex, true)) markFrameDirty();
  }
#endif

  // Save state for next smart-redraw comparison
  memcpy(&prevState, &displayedPrinter().state, sizeof(BambuState));
  forceRedraw = false;
}

// Screenshot: re-render the current screen into a PSRAM sprite by retargeting
// tft_ptr (the JC frame-sprite trick), then repaint the real target from scratch.
static lgfx::LGFX_Sprite* g_shot = nullptr;
static lgfx::LovyanGFX* g_shotPrev = nullptr;
#if HAS_UI_LVGL
static bool screenCaptureActive() { return g_shot != nullptr; }
#endif

bool screenCaptureBegin(const uint16_t** buf, int16_t* w, int16_t* h) {
  if (g_shot || currentScreen == SCREEN_POWER_CONFIRM) return false;  // modal waits on a real frame
  const int16_t sw = tft.width(), sh = tft.height();
  // LovyanGFX falls back to internal RAM when PSRAM is short - never allow that.
  if (!psramFound() ||
      heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < (size_t)sw * sh * 2 + 4) return false;
  g_shot = new (std::nothrow) lgfx::LGFX_Sprite(tft_ptr);
  if (!g_shot) return false;
  g_shot->setPsram(true);
  g_shot->setColorDepth(16);
  if (!g_shot->createSprite(sw, sh)) { delete g_shot; g_shot = nullptr; return false; }
  tft.waitDMA();
  g_shot->setTextDatum(tft.getTextDatum());
  g_shotPrev = tft_ptr;
  tft_ptr = g_shot;
  setFont(tft, FONT_NONE);         // font cache is target-agnostic: reload into the sprite
  triggerDisplayTransition();
  lastDisplayUpdate = 0;
  updateDisplay();
  *buf = static_cast<const uint16_t*>(g_shot->getBuffer());
  *w = sw;
  *h = sh;
  return true;
}

void screenCaptureEnd() {
  if (!g_shot) return;
  setFont(tft, FONT_NONE);         // unloads the sprite's VLW
  tft_ptr = g_shotPrev;
  delete g_shot;
  g_shot = nullptr;
  triggerDisplayTransition();      // caches now describe the sprite, not the panel
  lastDisplayUpdate = 0;
}
