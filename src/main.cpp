#include <Arduino.h>
#include "display_ui.h"
#include "thumb_fetch.h"
#include "settings.h"
#include "wifi_manager.h"
#include "web_server.h"
#include "ssdp_discovery.h"
#include "bambu_mqtt.h"
#include "config.h"
#include "bambu_state.h"
#include "button.h"
#include "knob.h"
#include "buzzer.h"
#include "led.h"
#include "display_edge_glow.h"
#include "display_card.h"       // cardAmsPeekToggle
#include "hms_lookup.h"
#include "portal_auth.h"
#include "touch_zones.h"
#include "tasmota.h"
#include "hosted_mem.h"
#include "tls_mem.h"
#include <esp_heap_caps.h>
#include "battery.h"
#include "camera_client.h"
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <time.h>

static unsigned long splashEnd = 0;
static unsigned long finishScreenStart = 0;
static bool finishActive = false;          // guards finishScreenStart against millis() wrap
static unsigned long idleClockStart = 0;   // when all printers became idle
static bool idleClockActive = false;       // guards idleClockStart against millis() wrap
static bool manualClock = false;           // SCREEN_CLOCK opened by a swipe, see manualClockShown()
#if BOARD_HAS_CLOCK_KEY
static bool manualScreenOff = false;       // SCREEN_OFF opened by Key B hold
#endif
static bool finishDismissedByWake = false;  // true once user taps to wake while printer is GCODE_FINISH; cleared on printer state change
// Tap override of the finish-vs-AMS-drying screen (#183): +1 drying, -1 finish,
// 0 automatic. Only applies to the slot it was set on.
static int8_t  finishDryView = 0;
static uint8_t finishDryViewSlot = 0xFF;
static unsigned long connectingScreenStart = 0;  // for stuck-state timeout
static PrinterGcodeState prevGcodeStateId[MAX_ACTIVE_PRINTERS] = { GCODE_UNKNOWN };
static bool prevGcodeStateSeen[MAX_ACTIVE_PRINTERS] = { false };
#if defined(BAT_EN) && defined(BOARD_BTN_1) && defined(BOARD_BTN_3)
static unsigned long boardShutdownHoldStart = 0;
#endif
#if defined(BOARD_BTN_1)
static bool lastBoardBtn = false;
static bool boardBtnStable = false;
static unsigned long boardBtnChangeMs = 0;
static unsigned long boardBtnPressStartMs = 0;
#endif

// --- Button-driven plug power control (#136) --------------------------------
static const uint32_t POWER_MULTICLICK_MS         = 450;   // double/triple-click window
static const uint32_t POWER_CONFIRM_HOLD_MS       = 1500;  // hold-to-confirm duration
static const uint32_t POWER_CONFIRM_INACTIVITY_MS = 10000; // auto-cancel on no input
static const uint32_t POWER_RESULT_MS             = 1200;  // success/fail flash duration
static const uint32_t POWER_OFF_HOLD_OPEN_MS      = 300;   // #177: hold on "Printer Off" opens confirm

enum PowerConfirmPhase { PC_WAIT_RELEASE = 0, PC_ARMED = 1, PC_SENDING = 2, PC_RESULT = 3 };

// Multi-click buffer (only armed when a plug is mapped to the shown printer).
static uint8_t  pcPendingClicks = 0;
static uint8_t  pcPendingSlot   = 0;
static uint32_t pcLastTapMs     = 0;

// Confirm-modal snapshot (frozen at open, never recomputed per frame).
static PowerConfirmPhase pcPhase = PC_WAIT_RELEASE;
static uint8_t     pcSlot            = 0;
static uint8_t     pcPlug            = 0xFF;
static bool        pcDesiredOn       = false;
static bool        pcWasPrinting     = false;
static bool        pcResultOk        = false;
static ScreenState pcPriorScreen     = SCREEN_IDLE;
static uint32_t    pcPressStartMs    = 0;
static uint32_t    pcLastActivityMs  = 0;
static uint32_t    pcResultUntilMs   = 0;
static float       pcProgress        = 0.0f;
static bool        pcPrevHeld        = false;
static volatile bool pcSendingDrawn  = false;

// AMS drying peek (#150): tapping during a print brings the drying screen up for
// a few seconds, then it closes itself. 10 s is what the issue asked for and is
// what a single drying unit still gets; see openDryPeek() for the multi-unit case.
static const uint32_t DRY_PEEK_MS = 10000;
static uint32_t dryPeekUntilMs = 0;

static bool isPrinterActivityStateFresh(uint8_t slot) {
  if (slot >= MAX_ACTIVE_PRINTERS || !isPrinterConfigured(slot)) return false;
  BambuState& s = printers[slot].state;
  if (s.connected) return true;
  if (s.lastUpdate == 0) return false;

  unsigned long staleMs = isCloudMode(printers[slot].config.mode)
                          ? (unsigned long)BAMBU_STALE_TIMEOUT * 5UL
                          : (unsigned long)BAMBU_STALE_TIMEOUT;
  return millis() - s.lastUpdate <= staleMs;
}

static bool isPrinterActiveForDisplay(uint8_t slot) {
  if (!isPrinterActivityStateFresh(slot)) return false;
  BambuState& s = printers[slot].state;
  return s.printing || s.ams.anyDrying;
}

static bool anyPrinterPrinting() {
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (isPrinterActivityStateFresh(i) && printers[i].state.printing) {
      return true;
    }
  }
  return false;
}

static bool anyPrinterDrying() {
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (isPrinterActivityStateFresh(i) && printers[i].state.ams.anyDrying) {
      return true;
    }
  }
  return false;
}

static bool isSleepStickyScreen(ScreenState state) {
  return state == SCREEN_CLOCK || state == SCREEN_OFF;
}

static void transitionToClockOrOff() {
  if (dpSettings.keepDisplayOn) return;  // screensaver disabled - never sleep
  manualClock = false;                   // an ordinary screensaver from here on
  setClockFullBright(false);             // manual clock handed over: dim it
  finishDryView = 0;
  if (dpSettings.showClockAfterFinish || buttonType == BTN_DISABLED) {
    setScreenState(SCREEN_CLOCK);
  } else {
    setScreenState(SCREEN_OFF);
  }
}

static bool handleSplashPhase() {
  // Hold splash for 2s
  if (splashEnd > 0 && millis() > splashEnd) {
    splashEnd = 0;
    initWiFi();
    initWebServer();
    initBambuMqtt();
    initButton();
    initBuzzer();
    initLed();
    tasmotaInit();
  }

  if (splashEnd > 0) {
    delay(10);
    return true;
  }

  return false;
}

static void cycleDisplayedPrinterFromButton(bool back = false) {
  uint8_t idx = rotState.displayIndex;
  for (uint8_t a = 1; a <= MAX_ACTIVE_PRINTERS; a++) {
    uint8_t next = (idx + (back ? MAX_ACTIVE_PRINTERS - a : a)) % MAX_ACTIVE_PRINTERS;
    if (isPrinterConfigured(next) && next != idx) {
      rotState.displayIndex = next;
      triggerDisplayTransition();
      unsigned long now = millis();
      rotState.lastRotateMs = now;  // reset auto-rotate timer
      // Suppress Smart snap-to-active so user can peek at an idle slot while
      // another printer is printing/drying. Window matches the rotate interval.
      rotState.displayHoldUntilMs = now + rotState.intervalMs;
      finishActive = false;
      // If switching to a cloud printer in UNKNOWN state, try a refresh
      requestCloudRefresh(next);
      break;
    }
  }
}

static bool wasBoardButtonPressed() {
#if defined(BOARD_BTN_1)
  bool raw = (digitalRead(BOARD_BTN_1) == LOW);
  if (raw != lastBoardBtn) {
    boardBtnChangeMs = millis();
    lastBoardBtn = raw;
  }
  if ((millis() - boardBtnChangeMs) < 50) return false;
  bool result = false;
  if (raw && !boardBtnStable) {
    result = true;
    boardBtnPressStartMs = millis();
  } else if (!raw && boardBtnStable) {
    boardBtnPressStartMs = 0;
  }
  boardBtnStable = raw;
  return result;
#else
  return false;
#endif
}

static bool isBoardButtonHeld() {
#if defined(BOARD_BTN_1)
  return boardBtnStable;
#else
  return false;
#endif
}

static uint32_t boardButtonHoldDurationMs() {
#if defined(BOARD_BTN_1)
  if (!boardBtnStable || boardBtnPressStartMs == 0) return 0;
  return (uint32_t)(millis() - boardBtnPressStartMs);
#else
  return 0;
#endif
}

static bool isBoardButton3Held() {
#if defined(BOARD_BTN_3)
  return digitalRead(BOARD_BTN_3) == LOW;
#else
  return false;
#endif
}

// Open the AMS drying peek (#150) for the shown printer, if it has anything to
// show. Single entry point on purpose: there are two call sites (tap from the
// print screen, and tapping out of the camera) and both MUST arm the deadline -
// setting the screen state without it leaves a stale value and the expiry check
// closes the peek on the very next loop.
//
// state.printing is required rather than just "the print screen is up": with
// keepPrintScreen the dashboard is also shown while idle, and the sticky branch
// in updateDisplayedPrinterScreenState() demands real printing, so mismatched
// predicates would open a peek that immediately closes.
static bool openDryPeek() {
  PrinterSlot& p = displayedPrinter();
  if (!p.state.printing || !p.state.ams.anyDrying) return false;

  // Restart the drying screen's unit rotation. Its timer free-runs on the idle
  // screen at a 60 s dwell and keeps aging while no peek is up, so without this
  // the unit you land on is down to wall-clock luck and two peeks a few seconds
  // apart show the same one.
  resetDryingRotation();

  // Size the window so every drying unit gets a turn. One unit keeps the 10 s
  // promised in #150; beyond that each unit gets DRY_PEEK_DWELL_MS, which is
  // also the cadence the renderer steps at while SCREEN_DRY_PEEK is up. Without
  // this a 3-AMS printer showed exactly one unit per tap and the user had to
  // wait out a full idle-screen rotation between taps to see the other two -
  // which is the "check the drying during a long print" the issue asked for.
  const uint32_t units = dryingUnitCount(p.state.ams);
  const uint32_t span  = units * DRY_PEEK_DWELL_MS;
  dryPeekUntilMs = millis() + (span > DRY_PEEK_MS ? span : DRY_PEEK_MS);
  setScreenState(SCREEN_DRY_PEEK);
  return true;
}

// Leave the peek. Auto-rotation is frozen while it is up but lastRotateMs keeps
// aging, and the minimum rotate interval is also 10s - without this reset the
// user taps to check drying and lands on a different printer the moment it
// closes.
static void closeDryPeek() {
  rotState.lastRotateMs = millis();
  setScreenState(SCREEN_PRINTING);
}

// --- Overlay open / close ------------------------------------------------------
// The base screen is remembered across stacked overlays. Ready and Print complete
// are restored as such: re-deriving them from SCREEN_PRINTING would lose the
// running finish window or bring a dismissed finish screen back.
static ScreenState overlayPrior = SCREEN_PRINTING;

static bool isOverlayScreen(ScreenState s) {
  return s == SCREEN_HMS || s == SCREEN_AMS_DETAIL || s == SCREEN_PORTAL_PIN ||
         s == SCREEN_TOUCH_TEST;
}

static void openOverlay(ScreenState overlay) {
  ScreenState cur = getScreenState();
  if (!isOverlayScreen(cur)) overlayPrior = cur;
  setScreenState(overlay);
}

// Anything else goes through SCREEN_PRINTING and the state machine.
// rotState: auto-rotation was frozen while lastRotateMs kept aging.
static void closeOverlay() {
  rotState.lastRotateMs = millis();
  const bool keep = overlayPrior == SCREEN_IDLE || overlayPrior == SCREEN_FINISHED ||
                    overlayPrior == SCREEN_AP_MODE || isSleepStickyScreen(overlayPrior);
  setScreenState(keep ? overlayPrior : SCREEN_PRINTING);
}

// A finish is about to move the display: drop the overlay and let the state
// machine start a fresh finish screen.
static void closeOverlayForFinish() {
  closeOverlay();
  setScreenState(SCREEN_PRINTING);
  finishActive = false;
}

// --- Clock on demand (swipe down) --------------------------------------------
// SCREEN_CLOCK opened over a live screen. Unlike the screensaver it stays up during
// a print; a tap, a new print, a finish or an error alert closes it. An idle
// printer hands it over to the normal sleep timeout.
#if HAS_TOUCH_ZONES
static uint8_t manualClockPrinting = 0;   // slots already printing, bit per slot

static uint8_t printingMask() {
  uint8_t m = 0;
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++)
    if (isPrinterConfigured(i) && printers[i].state.printing) m |= (uint8_t)(1u << i);
  return m;
}

// The flag dies with the screen: whatever replaces the clock ends it.
static bool manualClockShown() {
  if (getScreenState() != SCREEN_CLOCK) manualClock = false;
  return manualClock;
}

static bool openManualClock() {
  ScreenState cur = getScreenState();
  if (cur != SCREEN_IDLE && cur != SCREEN_PRINTING && cur != SCREEN_FINISHED &&
      cur != SCREEN_SPLIT) return false;
  openOverlay(SCREEN_CLOCK);
  manualClock = true;
  setClockFullBright(true);               // #213: not the dimmed screensaver look
  idleClockActive = false;                // full sleep window from here
  manualClockPrinting = printingMask();
  return true;
}

static void closeManualClock() {
  manualClock = false;
  idleClockActive = false;
  if (finishActive) finishScreenStart = millis();   // else Print complete could time out at once
  closeOverlay();
}

// True when a print started since the last call (or since the clock opened).
static bool manualClockPrintStarted() {
  const uint8_t m = printingMask();
  const bool started = (m & ~manualClockPrinting) != 0;
  manualClockPrinting = m;
  return started;
}
#else
static inline bool manualClockShown() { return false; }
#endif

// --- Printer error detail (SCREEN_HMS) --------------------------------------
// Tapped up while the displayed printer has an HMS entry or a print_error.
// Sticky against the auto state machine while it is up; closes on tap, on the
// error clearing, or on the window running out.
static uint32_t hmsScreenUntilMs = 0;
static bool     hmsScreenHold = false;   // "until dismissed": no window at all

// windowMs == 0 means hold until the user taps out or the error clears.
static bool openHmsScreen(uint32_t windowMs) {
  if (!hmsScreenAvailable()) return false;
  hmsScreenHold = (windowMs == 0);
  hmsScreenUntilMs = millis() + windowMs;
  openOverlay(SCREEN_HMS);
  // An alert that woke the panel does not put it back to sleep.
  if (isSleepStickyScreen(overlayPrior)) overlayPrior = SCREEN_PRINTING;
  return true;
}

// True once the tapped-up window has run out. Held screens never expire on
// time - they still close when the error clears or the user taps.
static bool hmsScreenExpired() {
  return !hmsScreenHold && (long)(millis() - hmsScreenUntilMs) >= 0;
}

static void closeHmsScreen() { closeOverlay(); }

// --- AMS unit detail (SCREEN_AMS_DETAIL) -------------------------------------
// Opened by a tap on an AMS unit's zone; closes on a tap, after 30 s, or when
// the unit goes away. Same close shape as the error screen.
#if HAS_TOUCH_ZONES
static uint8_t amsDetailUnit = 0;
uint8_t amsDetailUnitIndex() { return amsDetailUnit; }

static const uint32_t AMS_DETAIL_MS = 30000;
static uint32_t amsDetailUntilMs = 0;

static bool amsDetailValid() {
  if (displayedPrinterOff()) return false;   // only stale AMS data behind the overlay
  const AmsState& a = displayedPrinter().state.ams;
  return a.present && amsDetailUnit < a.trayUnitCount && a.units[amsDetailUnit].present;
}

static bool amsDetailExpired() { return (long)(millis() - amsDetailUntilMs) >= 0; }

static bool openAmsDetail(uint8_t unit) {
  ScreenState cur = getScreenState();
  if (cur != SCREEN_IDLE && cur != SCREEN_PRINTING && cur != SCREEN_FINISHED) return false;
  amsDetailUnit = unit;
  if (!amsDetailValid()) return false;
  amsDetailUntilMs = millis() + AMS_DETAIL_MS;
  openOverlay(SCREEN_AMS_DETAIL);
  return true;
}

static void closeAmsDetail() { closeOverlay(); }
#endif

// --- Portal sign-in PIN (SCREEN_PORTAL_PIN) -----------------------------------
// Opened when a browser asks for an on-screen PIN, closed when it expires, is
// used, or the user taps.
static void handlePortalPinScreen() {
  const char* pin = portalAuthScreenPin();
  ScreenState cur = getScreenState();
  if (pin && cur != SCREEN_PORTAL_PIN) {
    // OTA and the plug confirm own the screen; the PIN stays valid meanwhile.
    if (cur == SCREEN_OTA_UPDATE || cur == SCREEN_POWER_CONFIRM || cur == SCREEN_SPLASH) return;
    openOverlay(SCREEN_PORTAL_PIN);
    setBacklight(getEffectiveBrightness());
  } else if (!pin && cur == SCREEN_PORTAL_PIN) {
    closeOverlay();
    setBacklight(getEffectiveBrightness());
  }
}

// --- Touch test screen (SCREEN_TOUCH_TEST) -----------------------------------
// Same open/close shape as the PIN screen; the portal asks for it, a 2 s hold,
// the portal or 3 min without a touch closes it.
#if HAS_TOUCH_ZONES
static void handleTouchTestScreen() {
  const bool want = touchTestWanted();
  ScreenState cur = getScreenState();
  if (want && cur != SCREEN_TOUCH_TEST) {
    if (cur == SCREEN_OTA_UPDATE || cur == SCREEN_POWER_CONFIRM || cur == SCREEN_SPLASH ||
        cur == SCREEN_PORTAL_PIN) return;
    openOverlay(SCREEN_TOUCH_TEST);
    setBacklight(getEffectiveBrightness());
  } else if (!want && cur == SCREEN_TOUCH_TEST) {
    closeOverlay();
    setBacklight(getEffectiveBrightness());
  }
}
#else
static inline void handleTouchTestScreen() {}
#endif

// --- Finish vs AMS drying (#183) --------------------------------------------
// Automatic choice is unchanged: the finish screen keeps the display for its
// configured window, then drying takes over. A tap overrides it either way.
static bool finishWindowElapsed() {
  return (dpSettings.finishDisplayMins == 0) ||
         (millis() - finishScreenStart >
          (unsigned long)dpSettings.finishDisplayMins * 60000UL);
}

static bool finishShowsDrying() {
  if (finishDryView != 0 && finishDryViewSlot == rotState.displayIndex)
    return finishDryView > 0;
  return finishWindowElapsed();
}

// The situation the toggle applies to: shown printer done printing, dryer running.
static bool finishDryChoiceActive() {
  if (!isPrinterActivityStateFresh(rotState.displayIndex)) return false;
  BambuState& s = displayedPrinter().state;
  return s.gcodeStateId == GCODE_FINISH && !s.printing && s.ams.anyDrying;
}

static void applyFinishDryView() {
  if (finishShowsDrying()) {
    setScreenState(SCREEN_IDLE);
    finishActive = false;
  } else {
    setScreenState(dpSettings.keepPrintScreen ? SCREEN_PRINTING : SCREEN_FINISHED);
    finishScreenStart = millis();
    finishActive = true;
  }
  idleClockActive = false;
}

// Existing on-press behavior, factored out so it can be invoked either on
// press-edge (LED disabled path: unchanged behavior) or on release-edge
// (LED enabled path: deferred until tap/hold disambiguation completes).
static void doTapActions() {
  ScreenState cur = getScreenState();

  // Night blackout: lift it first so the setBacklight() calls below resolve to
  // the wake level instead of 0. On a live screen (IDLE / PRINTING / ...) the
  // press then stops here - it would otherwise fall through into the tap cycle
  // and shuffle screens nobody can see. A sleep-sticky screen keeps its own
  // wake, which is the behavior the user already knows.
  if (isNightBlackout()) {
    nightWake();
    if (!isSleepStickyScreen(cur)) return;
  }

#if HAS_TOUCH_ZONES
  if (manualClockShown()) { closeManualClock(); return; }
#endif

  if (isSleepStickyScreen(cur)) {
#if BOARD_HAS_CLOCK_KEY
    manualScreenOff = false;
#endif
    setBacklight(getEffectiveBrightness());
    finishActive = false;
    idleClockActive = false;
    resetMqttBackoff();
    deferMqttReconnect();  // skip blocking reconnect this iteration so screen wakes instantly
    setScreenState(SCREEN_IDLE);  // state machine will correct on next loop
    // If the displayed printer is in GCODE_FINISH, user has now dismissed
    // the finished-print banner by waking — don't let the state machine
    // bounce IDLE → FINISHED → CLOCK in the next iteration. Cleared when
    // the printer moves away from GCODE_FINISH (new print starts).
    // Skip when keepPrintScreen is set: that mode wants the kept print
    // dashboard restored on wake, not the dismissed-finish idle screen.
    if (!dpSettings.keepPrintScreen &&
        isAnyPrinterConfigured() && isWiFiConnected() && !isAPMode()) {
      if (displayedPrinter().state.gcodeStateId == GCODE_FINISH) {
        finishDismissedByWake = true;
        // Waking dismissed the finish banner - a glow latched while the
        // display slept must not fire later for this slot. keepPrintScreen
        // never reaches here, so its glow-on-wake behavior is untouched.
        glowClearSlot(rotState.displayIndex);
      }
    }
    return;
  }

#if HAS_TOUCH_ZONES
  if (cur == SCREEN_AMS_DETAIL) { closeAmsDetail(); return; }
#endif

  // Printer error detail. First stop in the tap cycle while an error stands -
  // it is the thing the user reached for the button about - and tapping out of
  // it continues into camera / drying rather than dead-ending, so those stay
  // reachable on a printer sitting on a permanent code.
  if (cur == SCREEN_HMS) {
#if BOARD_HAS_CAMERA
    if (cameraDisplayedHasCameraTile() && cameraCanStreamDisplayedPrinter()) {
      setScreenState(SCREEN_CAMERA);
      return;
    }
#endif
    if (openDryPeek()) return;
    closeHmsScreen();
    if (getActiveConnCount() >= 2) {
      setScreenState(SCREEN_PRINTING);   // other printer: derive its screen from scratch
      cycleDisplayedPrinterFromButton();
    }
    return;
  }
  if ((cur == SCREEN_PRINTING || cur == SCREEN_IDLE || cur == SCREEN_FINISHED) &&
      hmsScreenAlerting() && openHmsScreen(HMS_SCREEN_MS)) return;

#if BOARD_HAS_CAMERA
  // Camera tap toggle (#120). On a multi-printer setup the camera sits in the
  // tap cycle for the printer that carries the tile: tapping that printer opens
  // fullscreen, and tapping out advances to the next printer (so the cycle keeps
  // moving instead of stranding the user here until the next auto-rotate).
  if (cur == SCREEN_CAMERA) {
    // Keep the drying peek reachable on camera boards by making it the next
    // stop in the cycle: printing -> camera -> drying -> printing (+ next).
    if (openDryPeek()) return;
    setScreenState(SCREEN_PRINTING);
    if (getActiveConnCount() >= 2) cycleDisplayedPrinterFromButton();
    return;
  }
  if (cur == SCREEN_PRINTING && cameraDisplayedHasCameraTile() &&
      cameraCanStreamDisplayedPrinter()) {
    setScreenState(SCREEN_CAMERA);
    return;
  }
#endif

  // AMS drying peek (#150). During a print the tap has no job on a
  // single-printer setup, so it brings up the drying view for a few seconds.
  // Tapping out advances the printer when more than one is connected, matching
  // how the camera tile behaves.
  if (cur == SCREEN_DRY_PEEK) {
    closeDryPeek();
    if (getActiveConnCount() >= 2) cycleDisplayedPrinterFromButton();
    return;
  }
  if (cur == SCREEN_PRINTING && openDryPeek()) return;

  // Idle drying screen with several units (#203): each tap shows the next one.
  // Same rotation reset as closeDryPeek(), so the printer stays put meanwhile.
  // The large screen shows them all at once.
  if (!HAS_UI_LVGL && cur == SCREEN_IDLE && dryingTapNextUnit()) {
    rotState.lastRotateMs = millis();
    return;
  }

  // Finish / AMS drying toggle (#183). Tapping out returns to the automatic
  // choice and advances the printer, the same shape as the camera and peek stops.
  if (finishDryChoiceActive() &&
      (cur == SCREEN_FINISHED || cur == SCREEN_IDLE ||
       (cur == SCREEN_PRINTING && dpSettings.keepPrintScreen && finishActive))) {
    bool wasOverridden = (finishDryView != 0 &&
                          finishDryViewSlot == rotState.displayIndex);
    if (wasOverridden) {
      finishDryView = 0;
      applyFinishDryView();
      if (getActiveConnCount() >= 2) cycleDisplayedPrinterFromButton();
    } else {
      finishDryViewSlot = rotState.displayIndex;
      finishDryView = finishShowsDrying() ? -1 : 1;
      applyFinishDryView();
    }
    return;
  }

  // AMS page (Cards): a stop on Ready / Print complete; the next tap moves on.
  // Left out when a double tap or a hold already opens it.
  if (cardOnScreen() && (cur == SCREEN_IDLE || cur == SCREEN_FINISHED) &&
      dispSettings.gestDouble != GD_AMS && dispSettings.gestHold != GH_AMS &&
      cardAmsPeekToggle(displayedPrinter().state)) return;

  if (getActiveConnCount() >= 2) {
    cycleDisplayedPrinterFromButton();
    return;
  }

  if (isCloudMode(displayedPrinter().config.mode) &&
      !displayedPrinter().state.printing) {
    requestCloudRefresh(rotState.displayIndex);
  }
}

// --- Button-driven plug power control (#136) --------------------------------
// The multi-click watcher is armed only when the setting is on, a plug is mapped
// to the shown printer, and the screen is a single-printer browseable one. When
// disarmed the tap path stays bit-for-bit unchanged (zero latency).
static bool powerControlAvailableForSlot(uint8_t slot) {
  if (!dispSettings.buttonPowerControl) return false;
  if (tasmotaControlPlugForSlot(slot) == 0xFF) return false;
  ScreenState s = getScreenState();
  // SCREEN_CONNECTING_MQTT is the screen shown for a powered-OFF local printer -
  // the primary "turn the plug on" case (#136), so it must be armed there too.
  return (s == SCREEN_IDLE || s == SCREEN_PRINTING || s == SCREEN_FINISHED ||
          s == SCREEN_CONNECTING_MQTT);
}

// preArmedHold (#177): the "Printer Off" screen opens this on a single hold, so
// arm immediately, force ON, and seed the press start from the in-flight hold -
// one continuous press fills the ring, no double-click and no wait-for-release.
static void openPowerConfirm(uint8_t slot, bool preArmedHold = false, uint32_t heldMs = 0) {
  pcSlot = slot;
  pcPlug = tasmotaControlPlugForSlot(slot);
  TasmotaPlugStatsView v;
  tasmotaGetStats(pcPlug, &v);
  // Mirror the web-UI inference: Shelly/Kasa report relay state; Tasmota infers from watts.
  bool currentOn = v.powerStateKnown ? v.powerOn : (v.online && v.watts > 0.5f);
  pcDesiredOn      = preArmedHold ? true : !currentOn;
  pcWasPrinting    = isPrintingGcodeState(printers[slot].state.gcodeStateId);
  pcPriorScreen    = getScreenState();
  pcProgress       = 0.0f;
  pcLastActivityMs = millis();
  pcSendingDrawn   = false;
  pcPrevHeld       = true;               // finger is already down at open
  if (preArmedHold) {
    pcPhase        = PC_ARMED;
    uint32_t hm    = (heldMs < 60000) ? heldMs : 0;   // guard a stale hold value
    pcPressStartMs = millis() - hm;                    // ring continues the hold
  } else {
    pcPhase        = PC_WAIT_RELEASE;    // require a finger release before arming
    pcPressStartMs = 0;
  }
  setScreenState(SCREEN_POWER_CONFIRM);
}

// --- Gestures (Hardware > Button & touch gestures) ---------------------------
static const uint32_t GESTURE_HOLD_MS = 600;
#if HAS_KNOB
static const int KNOB_MIN_BRIGHTNESS = 10;   // as the portal slider
#endif

static bool amsGestureAvailable() {
  ScreenState s = getScreenState();
  return cardOnScreen() && (s == SCREEN_IDLE || s == SCREEN_FINISHED);   // not drying / printer off
}

static bool nextPrinterGestureAvailable() {
  ScreenState s = getScreenState();
  return getActiveConnCount() >= 2 &&
         (s == SCREEN_IDLE || s == SCREEN_PRINTING || s == SCREEN_FINISHED);
}

// The multi-click buffer is armed only when the double-tap action can run here,
// so every other screen keeps a zero-latency tap.
static bool doubleTapArmedForSlot(uint8_t slot) {
  switch (dispSettings.gestDouble) {
    case GD_PLUG: return powerControlAvailableForSlot(slot);
    case GD_AMS:  return amsGestureAvailable();
    case GD_NEXT: return nextPrinterGestureAvailable();
    default:      return false;
  }
}

static void runDoubleTap(uint8_t slot) {
  switch (dispSettings.gestDouble) {
    case GD_PLUG: openPowerConfirm(slot); break;
    case GD_AMS:  cardAmsPeekToggle(displayedPrinter().state); break;
    case GD_NEXT: cycleDisplayedPrinterFromButton(); break;
    default:      break;
  }
}

static void runSingleTap() {
  ScreenState cur = getScreenState();
  // Waking and closing an open overlay work the same whatever the mapping.
  bool passThrough = isNightBlackout() || isSleepStickyScreen(cur) ||
                     cur == SCREEN_HMS || cur == SCREEN_DRY_PEEK || cur == SCREEN_AMS_DETAIL;
#if BOARD_HAS_CAMERA
  if (cur == SCREEN_CAMERA) passThrough = true;
#endif
  if (passThrough || dispSettings.gestTap == GT_SMART) { doTapActions(); return; }
  switch (dispSettings.gestTap) {
    case GT_NEXT:
      if (getActiveConnCount() >= 2) cycleDisplayedPrinterFromButton();
      break;
    case GT_AMS:
      if (amsGestureAvailable()) cardAmsPeekToggle(displayedPrinter().state);
      else doTapActions();
      break;
    default:                                         // GT_WAKE: nothing on a live screen
      break;
  }
}

#if HAS_TOUCH_ZONES
// A tap on a registered zone runs that zone's action at once - no multi-click
// wait. Ids without an action fall through to the normal gestures.
static bool runZoneTap() {
  uint8_t id, arg;
  if (pcPendingClicks || !touchZoneOfPress(&id, &arg)) return false;
  switch (id) {
    case TZ_AMS_UNIT: return openAmsDetail(arg);
    case TZ_AMS_TRAY: return openAmsDetail(arg >> 5);
    case TZ_AMS_GAUGE: {
      int8_t u = amsUnitOfGauge(arg);
      return u >= 0 && openAmsDetail((uint8_t)u);
    }
    default:          return false;
  }
}
#endif

// Entry for every tap. Buffers clicks only when a double-tap action is armed for
// the shown printer; otherwise the tap is dispatched immediately with no pending
// state and no rotation-hold.
static void registerTap(bool fromTouch) {
#if HAS_TOUCH_ZONES
  if (fromTouch && runZoneTap()) return;
#else
  (void)fromTouch;
#endif
  uint8_t slot = rotState.displayIndex;
  if (!doubleTapArmedForSlot(slot)) {
    runSingleTap();
    return;
  }
  uint32_t now = millis();
  if (pcPendingClicks == 0) {
    pcPendingSlot = slot;   // frozen at click 1
    // Hold the shown printer for the window so rotation/snap can't drift the target.
    rotState.displayHoldUntilMs = now + POWER_MULTICLICK_MS + 200;
  }
  if (pcPendingClicks < 255) pcPendingClicks++;
  pcLastTapMs = now;
}

#if HAS_TOUCH_ZONES
// Swipe up = AMS: the Cards AMS page where it exists (Ready / Print complete),
// else the detail screen of the feeding unit (or the first one).
static bool swipeUpAms() {
  if (amsGestureAvailable() && !cardAmsPageShown())
    return cardAmsPeekToggle(displayedPrinter().state);
  const AmsState& a = displayedPrinter().state.ams;
  const uint8_t u = (a.activeTray < AMS_MAX_TRAYS) ? a.activeTray / AMS_TRAYS_PER_UNIT : 0;
  return openAmsDetail(u) || (u && openAmsDetail(0));
}

// Swipe down closes what swipe up opened; from a live screen it opens the clock.
static bool swipeDown() {
  if (getScreenState() == SCREEN_AMS_DETAIL) { closeAmsDetail(); return true; }
  if (amsGestureAvailable() && cardAmsPageShown()) {
    cardAmsPeekToggle(displayedPrinter().state);
    return true;
  }
  return openManualClock();
}

// Touchscreen release: swipes where they have a job, anything else is a tap
// (a stroke that wandered off skips the zone under it).
static void touchRelease() {
  const int8_t sx = touchStrokeSwipeX(), sy = touchStrokeSwipeY();
  if (sx && nextPrinterGestureAvailable()) {
    pcPendingClicks = 0;
    cycleDisplayedPrinterFromButton();
    return;
  }
  if ((sy < 0 && swipeUpAms()) || (sy > 0 && swipeDown())) {
    pcPendingClicks = 0;
    return;
  }
  registerTap(!touchStrokeMoved());
}
#endif

// Modal input state machine. Called every loop while SCREEN_POWER_CONFIRM is up.
static void handlePowerConfirmInput(bool held) {
  uint32_t now = millis();
  switch (pcPhase) {
    case PC_WAIT_RELEASE:
      pcProgress = 0.0f;
      if (!held) {                  // consume the opening release, then arm
        pcPhase          = PC_ARMED;
        pcPrevHeld       = false;
        pcLastActivityMs = now;
      }
      return;

    case PC_ARMED: {
      bool pressEdge   = (held && !pcPrevHeld);
      bool releaseEdge = (!held && pcPrevHeld);
      pcPrevHeld = held;
      if (pressEdge) {
        pcPressStartMs   = now;
        pcLastActivityMs = now;
      }
      if (held) {
        uint32_t hm = now - pcPressStartMs;
        pcProgress = (float)hm / (float)POWER_CONFIRM_HOLD_MS;
        if (pcProgress > 1.0f) pcProgress = 1.0f;
        if (hm >= POWER_CONFIRM_HOLD_MS) {     // hold-to-confirm: fire while held
          pcProgress     = 1.0f;
          pcSendingDrawn = false;
          pcPhase        = PC_SENDING;
        }
      } else {
        pcProgress = 0.0f;
        if (releaseEdge) {                      // short tap -> cancel
          setScreenState(pcPriorScreen);
          pcPhase = PC_WAIT_RELEASE;
          return;
        }
        if (now - pcLastActivityMs > POWER_CONFIRM_INACTIVITY_MS) {
          setScreenState(pcPriorScreen);        // inactivity timeout -> cancel
          pcPhase = PC_WAIT_RELEASE;
        }
      }
      return;
    }

    case PC_SENDING:
    case PC_RESULT:
      return;   // driven by handlePowerConfirmService() after the frame flush
  }
}

#if BOARD_HAS_CLOCK_KEY
// Clock key (M5Stack StopWatch: Key B, the upper-right blue button):
//   - Short press: toggle Clock on demand (or wake from sleep/off, or close overlay)
//   - Hold (>= 800 ms): turn AMOLED screen off until any tap or button press wakes it
static void handleClockKey() {
  static bool     lastRaw = false;
  static bool     stable  = false;
  static uint32_t changeMs = 0;
  static uint32_t pressStartMs = 0;
  static bool     holdFired = false;
  static bool     wokeOnPress = false;
  constexpr uint32_t KEYB_DEBOUNCE_MS = 50;
  constexpr uint32_t KEYB_HOLD_OFF_MS = 800;

  bool raw = (digitalRead(BOARD_BTN_2) == LOW);
  uint32_t now = millis();
  if (raw != lastRaw) {
    changeMs = now;
    lastRaw = raw;
  }
  if (now - changeMs < KEYB_DEBOUNCE_MS) return;

  bool pressEdge   = (raw && !stable);
  bool releaseEdge = (!raw && stable);
  stable = raw;

  if (pressEdge) {
    if (glowIsArmed()) glowDismiss();   // same as any other press
    pressStartMs = changeMs;            // real press edge, before the debounce
    holdFired    = false;
    wokeOnPress  = false;
    ScreenState cur = getScreenState();
    if (isNightBlackout() || cur == SCREEN_OFF) {
      wokeOnPress = true;
      doTapActions();
    }
    return;
  }

  if (stable && !holdFired && !wokeOnPress && (now - pressStartMs) >= KEYB_HOLD_OFF_MS) {
    holdFired = true;
    ScreenState cur = getScreenState();
    // Setup screens would not come back after the wake; PIN and touch test
    // reopen themselves at once.
    if (cur == SCREEN_OTA_UPDATE || cur == SCREEN_POWER_CONFIRM || cur == SCREEN_SPLASH ||
        cur == SCREEN_AP_MODE || cur == SCREEN_CONNECTING_WIFI ||
        cur == SCREEN_PORTAL_PIN || cur == SCREEN_TOUCH_TEST) return;
    manualClock = false;
    manualScreenOff = true;
    finishActive = false;
    idleClockActive = false;
    setScreenState(SCREEN_OFF);
    return;
  }

  if (releaseEdge && !holdFired && !wokeOnPress) {
    ScreenState cur = getScreenState();
    if (cur == SCREEN_CLOCK || cur == SCREEN_AMS_DETAIL ||
        cur == SCREEN_HMS   || cur == SCREEN_DRY_PEEK) {
      doTapActions();
      return;
    }
#if HAS_TOUCH_ZONES
    if (openManualClock()) return;
#endif
  }
}
#endif

static void handleWakeButton() {
#if BOARD_HAS_CLOCK_KEY
  handleClockKey();
#endif
  // Both edge pollers MUST be called every loop unconditionally - each owns its
  // own debounce + held-state machine, and skipping a call would freeze it.
  bool touchPress = wasButtonPressed();
  bool boardPress = wasBoardButtonPressed();

  // Any press acknowledges the edge glow on the raw edge, before tap/hold
  // decoding - the press still performs its normal action below. Armed, not
  // active: a press during the dark reminder pause must cancel the reminder
  // cycle too, not just a band that is currently drawing.
  if ((touchPress || boardPress) && glowIsArmed()) glowDismiss();

  bool held = isButtonHeld() || isBoardButtonHeld();
  uint32_t touchHoldMs = buttonHoldDurationMs();
  uint32_t boardHoldMs = boardButtonHoldDurationMs();
  uint32_t holdMs = (touchHoldMs > boardHoldMs) ? touchHoldMs : boardHoldMs;
  bool suppressDim = isBoardButton3Held();
#if TOUCH_WAKE_LONGPRESS
  // Resistive panels (CYD, TZT) register a wake touch as a long press that
  // easily crosses the 300ms hold threshold. That would ramp the LED (default
  // direction is up, toward max), save it, and consume the press so the screen
  // never wakes. Suppress dimming while asleep so the touch only wakes.
  // Most capacitive panels get crisp short taps and keep hold-to-dim on the
  // screensaver, but AXS15231B requires the same suppression as XPT2046.
  if (isSleepStickyScreen(getScreenState())) suppressDim = true;
#endif

  // #177: on the "Printer Off" screen, a hold means power-on (handled below), so
  // suppress LED-dim there - the hold must never start a dim session, whether or
  // not the LED is configured. Scoped to this screen; dim is normal everywhere else.
  bool offScreenNow = tasmotaPrinterOffForSlot(rotState.displayIndex) &&
                      powerControlAvailableForSlot(rotState.displayIndex);
  if (offScreenNow) suppressDim = true;

  // Tap/hold disambiguation state (LED-enabled path). Hoisted so the power-confirm
  // intercept can keep them in sync and avoid a stray release-edge tap on close.
  static bool wasHeldPrev = false;
  static bool holdConsumedThisPress = false;
  // Touchscreen tap pending its release (HAS_TOUCH_ZONES). Every intercept below
  // drops it: the release it swallows must not come back as a tap afterwards.
  static bool touchArmed = false;
  (void)touchArmed;

  // Plug power-confirm modal (#136) owns all input while up. Still tick the dimmer
  // (suppressed) so its 2 s save-debounce keeps draining and no dim session starts,
  // then hand off and return before the normal tap/hold logic.
  if (getScreenState() == SCREEN_POWER_CONFIRM) {
    ledHoldDimUpdate(held, holdMs, /*suppressDim=*/true);
    if (touchPress || boardPress) { buzzerPlayClick(); ledOnUserInteraction(); }
    handlePowerConfirmInput(held);
    wasHeldPrev = held;
    holdConsumedThisPress = false;
    touchArmed = false;
    return;
  }

#if HAS_TOUCH_ZONES
  // Touch test: presses only record taps; a 2 s still hold closes it (dragging
  // does not). The closing hold is swallowed until release - no dim, no tap.
  static bool ttSwallow = false;
  if (ttSwallow) {
    ledHoldDimUpdate(held, holdMs, /*suppressDim=*/true);
    if (!held) ttSwallow = false;
    wasHeldPrev = false;
    holdConsumedThisPress = false;
    touchArmed = false;
    return;
  }
  if (getScreenState() == SCREEN_TOUCH_TEST) {
    ledHoldDimUpdate(held, holdMs, /*suppressDim=*/true);
    // Edge-managed backends can report the press before its first position.
    static bool ttTapPending = false;
    if (touchPress) ttTapPending = true;
    else if (!isButtonHeld()) ttTapPending = false;
    if (ttTapPending && touchTestNoteTap()) ttTapPending = false;
    if (touchTestActivity(isButtonHeld())) {
      touchTestRequest(false);
      ttSwallow = true;
    }
    wasHeldPrev = held;
    holdConsumedThisPress = false;
    touchArmed = false;
    return;
  }
#endif

  // Portal PIN screen: any press hides it, nothing else.
  if (getScreenState() == SCREEN_PORTAL_PIN) {
    ledHoldDimUpdate(held, holdMs, /*suppressDim=*/true);
    if (touchPress || boardPress) { buzzerPlayClick(); portalAuthDismissScreen(); }
    wasHeldPrev = held;
    holdConsumedThisPress = false;
    touchArmed = false;
    return;
  }

  // Night blackout on a live screen: the panel is dark, so swallow the press as
  // a wake before it reaches the multi-click buffer or the tap cycle - a
  // double-click here would open the power-confirm modal over a screen the user
  // cannot see. Sleep-sticky screens fall through to their existing wake (which
  // lifts the blackout itself, in doTapActions). Placed after the modal
  // intercept so one already up keeps working, and the dimmer is still ticked
  // (suppressed) so its 2 s save debounce keeps draining and no dim session
  // starts - a hold in the dark must not ramp the LED and write it to NVS.
  if (isNightBlackout() && !isSleepStickyScreen(getScreenState())) {
    ledHoldDimUpdate(held, holdMs, /*suppressDim=*/true);
    if (touchPress || boardPress) {
      buzzerPlayClick();
      ledOnUserInteraction();
      nightWake();
    }
    wasHeldPrev = held;
    holdConsumedThisPress = false;
    touchArmed = false;
    return;
  }

  // Flush a buffered multi-click once the window closes: 1 click = the tap
  // gesture, 2+ = the double-tap gesture for the frozen target slot.
  if (pcPendingClicks > 0 && (millis() - pcLastTapMs) > POWER_MULTICLICK_MS) {
    uint8_t n = pcPendingClicks;
    pcPendingClicks = 0;
    if (n >= 2) { runDoubleTap(pcPendingSlot); return; }
    runSingleTap();
  }

  // Hold gesture: LED dimming only when it is mapped there.
  const bool holdLed = dispSettings.gestHold == GH_LED && ledSettings.enabled;
  const bool holdAms = dispSettings.gestHold == GH_AMS && cardSkinActive();

  // A finger that moves is swiping, not holding: no hold gesture may start.
#if HAS_TOUCH_ZONES
  const bool swiping = isButtonHeld() && touchStrokeMoved();
#else
  const bool swiping = false;
#endif

  // Tick the dimmer every loop regardless of state - it owns the 2 s save debounce.
  bool holdConsumed = ledHoldDimUpdate(held, holdMs, suppressDim || !holdLed || swiping);

  // #177: a single hold on the "Printer Off" screen opens the power-confirm modal
  // pre-armed for ON (no double-click, no wait-for-release). suppressDim above kept
  // holdConsumed false, so this hold is ours to claim; a short tap still cycles.
  static bool offHoldFired = false;
  if (offScreenNow) {
    if (!held) offHoldFired = false;
    else if (!offHoldFired && !swiping && holdMs >= POWER_OFF_HOLD_OPEN_MS) {
      offHoldFired = true;
      pcPendingClicks = 0;                 // drop any tap buffered before the hold
      openPowerConfirm(rotState.displayIndex, /*preArmedHold=*/true, holdMs);
      wasHeldPrev = held;
      holdConsumedThisPress = false;
      return;
    }
  } else {
    offHoldFired = false;
  }

  // Hold = AMS page: fires once per press; the release is then not a tap.
  static bool amsHoldFired = false;
  if (!held) {
    amsHoldFired = false;
  } else if (holdAms && !suppressDim && !swiping && !amsHoldFired && holdMs >= GESTURE_HOLD_MS &&
             amsGestureAvailable()) {
    amsHoldFired = true;
    pcPendingClicks = 0;
    cardAmsPeekToggle(displayedPrinter().state);
  }
  if (amsHoldFired) holdConsumed = true;

  // No hold gesture in use: take the ORIGINAL press-edge path (with the
  // multi-click shim). holdConsumed is always false here.
  if (!holdLed && !holdAms) {
#if HAS_TOUCH_ZONES
    // The touchscreen resolves on release instead, so a swipe is never also a
    // tap; feedback still comes on the press. Board buttons keep the press edge.
    // Armed only by a press edge seen here: a press an earlier intercept took
    // (PIN, blackout wake, ...) must not tap again when the finger lifts.
    if (touchPress || boardPress) {
      buzzerPlayClick();
      ledOnUserInteraction();
    }
    if (boardPress) registerTap(false);
    if (touchPress) touchArmed = true;
    if (touchArmed && !isButtonHeld()) {
      touchArmed = false;
      touchRelease();
    }
#else
    if (touchPress || boardPress) {
      buzzerPlayClick();
      ledOnUserInteraction();
      registerTap(touchPress);
    }
#endif
    return;
  }

  // A hold gesture is in use: tap/hold disambiguation, the tap fires on release.
  static bool pressWasTouch = false;
  if (touchPress || boardPress) {
    // Press edge - immediate feedback (preserves today's snappy feel).
    buzzerPlayClick();
    ledOnUserInteraction();
    holdConsumedThisPress = false;
    pressWasTouch = touchPress;
  }

  if (holdConsumed) holdConsumedThisPress = true;

  bool releaseEdge = (wasHeldPrev && !held);
  wasHeldPrev = held;

  if (releaseEdge && !holdConsumedThisPress) {
    // Was a tap - fire deferred actions (sub-100 ms perceived delay).
#if HAS_TOUCH_ZONES
    if (pressWasTouch) touchRelease();
    else registerTap(false);
#else
    registerTap(pressWasTouch);
#endif
  }
}

#if HAS_KNOB
// Turning the knob. Brightness changes the level in force right now, so at night it
// is the night level that moves; it is written to flash once the knob rests.
static void handleKnob() {
  static uint32_t saveAtMs = 0;
  if (saveAtMs && (int32_t)(millis() - saveAtMs) >= 0) {
    saveAtMs = 0;
    saveBrightness();
  }
  const int16_t n = knobTake();
  if (n == 0 || dispSettings.gestKnob == GK_NONE) return;

  const ScreenState cur = getScreenState();
  if (cur == SCREEN_POWER_CONFIRM || cur == SCREEN_TOUCH_TEST || cur == SCREEN_PORTAL_PIN) return;
  ledOnUserInteraction();
  if (isNightBlackout() || isSleepStickyScreen(cur)) { doTapActions(); return; }

  if (dispSettings.gestKnob == GK_NEXT) {
    if (nextPrinterGestureAvailable()) cycleDisplayedPrinterFromButton(n < 0);
    return;
  }
  const bool night = isNightModeActive();
  if (night && dpSettings.nightBrightness == 0) return;   // woken blackout: the zero stays
  uint8_t& level = night ? dpSettings.nightBrightness : brightness;
  int v = level;
  for (int i = abs(n); i > 0; i--) v = constrain(v + (n > 0 ? 1 : -1) * max(4, v / 8), KNOB_MIN_BRIGHTNESS, 255);
  level = (uint8_t)v;
  setBacklight(getEffectiveBrightness());
  saveAtMs = millis() + 2000;
}
#endif

// Accessor for the renderer (display_ui.cpp). Read-only snapshot; never mutates
// the confirm state. offline is read live for the badge only.
bool powerConfirmGetView(PowerConfirmView* out) {
  if (!out || getScreenState() != SCREEN_POWER_CONFIRM) return false;
  out->name      = printers[pcSlot].config.name;
  out->desiredOn = pcDesiredOn;
  out->warn      = pcWasPrinting;
  out->progress  = pcProgress;
  out->phase     = (int)pcPhase;
  out->resultOk  = pcResultOk;
  TasmotaPlugStatsView v;
  tasmotaGetStats(pcPlug, &v);
  out->offline = !v.online;
  return true;
}

void powerConfirmMarkSendingDrawn() { pcSendingDrawn = true; }

// Runs after updateDisplay()+flushFrame() so the "Sending..." frame is committed
// before the blocking relay command, and the result flash shows before close.
static void handlePowerConfirmService() {
  if (getScreenState() != SCREEN_POWER_CONFIRM) return;
  uint32_t now = millis();
  if (pcPhase == PC_SENDING) {
    if (!pcSendingDrawn) return;   // wait until the frame is on screen
    pcResultOk = tasmotaSetPower(pcPlug, pcDesiredOn);
    buzzerPlay(pcResultOk ? BUZZ_CONNECTED : BUZZ_ERROR);
    pcPhase         = PC_RESULT;
    pcResultUntilMs = now + POWER_RESULT_MS;
  } else if (pcPhase == PC_RESULT) {
    if ((long)(now - pcResultUntilMs) >= 0) {
      setScreenState(pcPriorScreen);
      pcPhase = PC_WAIT_RELEASE;
    }
  }
}

static void handleBoardPowerOff() {
#if defined(BAT_EN) && defined(BOARD_BTN_1) && defined(BOARD_BTN_3)
  bool leftPressed = (digitalRead(BOARD_BTN_1) == LOW);
  bool rightPressed = (digitalRead(BOARD_BTN_3) == LOW);

  if (!leftPressed || !rightPressed) {
    boardShutdownHoldStart = 0;
    return;
  }

  if (boardShutdownHoldStart == 0) {
    boardShutdownHoldStart = millis();
    return;
  }

  if (millis() - boardShutdownHoldStart < 1500) return;

  Serial.println("Power off requested by built-in buttons");
  setBacklight(0);
  delay(50);

  // Drive BAT_EN low and hold it through deep sleep
  digitalWrite(BAT_EN, LOW);
  gpio_hold_en((gpio_num_t)BAT_EN);
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
  delay(200);
  esp_deep_sleep_start();
#endif
}

static void handleDisplayedPrinterFinishState(ScreenState current, BambuState& s) {
  // Fire the print-finished notification on the GCODE_FINISH transition itself,
  // independent of the screen-state gate below. Otherwise sleep-sticky screens
  // (clock / display off) silently swallow the alert.
  if (!s.finishBuzzerPlayed) {
    buzzerPlay(BUZZ_PRINT_FINISHED);
    ledStartFinishEffect();
    s.finishBuzzerPlayed = true;
  }

  if (current != SCREEN_FINISHED && !isSleepStickyScreen(current) &&
      !(current == SCREEN_IDLE && s.ams.anyDrying && finishShowsDrying()) &&
      !(current == SCREEN_PRINTING && finishActive && dpSettings.keepPrintScreen) &&
      !(current == SCREEN_IDLE && finishDismissedByWake)) {
    setScreenState(dpSettings.keepPrintScreen ? SCREEN_PRINTING : SCREEN_FINISHED);
    finishScreenStart = millis();
    finishActive = true;
  }
  ledSetActivity(LED_ACT_FINISHED);

  // Door acknowledge: wait for door open before starting timeout
  bool waitingForDoor = dpSettings.doorAckEnabled && s.doorSensorPresent &&
                        !s.doorAcknowledged;
  if (waitingForDoor && s.doorOpen) {
    s.doorAcknowledged = true;
    finishScreenStart = millis();  // restart timeout from door open moment
    finishActive = true;
    ledStopFinishEffect();  // user came to grab the print, kill the alert
    glowDismiss();
    Serial.println("Door opened - print removal acknowledged, starting timeout");
  }

  // AMS drying started while on finish/kept-print screen - switch to idle so
  // drawIdleDrying() can take over, once the finish screen has had its window
  // (#167) and unless the tap toggle says otherwise (#183).
  if ((current == SCREEN_FINISHED ||
       (current == SCREEN_PRINTING && dpSettings.keepPrintScreen && finishActive)) &&
      s.ams.anyDrying && finishShowsDrying()) {
    setScreenState(SCREEN_IDLE);
    finishActive = false;
    idleClockActive = false;
  }
}

static void handleDisplayedPrinterIdleState(ScreenState current, const BambuState& s) {
  // SCREEN_CLOCK and SCREEN_OFF are sticky - only button press or
  // new print (s.printing -> SCREEN_PRINTING) exits them. keepDisplayOn is the
  // exception (#180): a screen that slept before the setting changed has to
  // recover on its own, or a buttonless board stays on the clock forever.
  if (isSleepStickyScreen(current) && !dpSettings.keepDisplayOn) return;

  ScreenState target = (dpSettings.keepPrintScreen && !s.ams.anyDrying)
                       ? SCREEN_PRINTING : SCREEN_IDLE;
  if (current != target) {
    if (current == SCREEN_CONNECTING_MQTT) buzzerPlay(BUZZ_CONNECTED);
    setScreenState(target);
    finishActive = false;
    idleClockActive = false;
  }
}

static void handleDisplayedPrinterConnectedState(ScreenState current, BambuState& s) {
  if (s.gcodeStateId != GCODE_FINISH) {
    finishDismissedByWake = false;
    if (finishDryViewSlot == rotState.displayIndex) finishDryView = 0;
  }
  if (s.printing) {
    if (current != SCREEN_PRINTING) {
      setScreenState(SCREEN_PRINTING);
    }
    if (finishActive) {
      finishActive = false;
      idleClockActive = false;
    }
    s.finishBuzzerPlayed = false;  // reset for next finish event
    s.doorAcknowledged = false;    // reset door ack for next finish
    ledStopFinishEffect();         // new print starts - kill any leftover alert
    ledSetActivity(s.gcodeStateId == GCODE_PAUSE ? LED_ACT_PAUSED : LED_ACT_PRINTING);
    return;
  }

  if (s.gcodeStateId == GCODE_FINISH) {
    handleDisplayedPrinterFinishState(current, s);
    return;
  }

  // Idle / failed / unknown
  if (s.gcodeStateId == GCODE_FAILED) {
    ledSetActivity(LED_ACT_FAILED);
  } else {
    ledSetActivity(LED_ACT_IDLE);
  }
  handleDisplayedPrinterIdleState(current, s);
}

static void updateDisplayedPrinterScreenState() {
  ScreenState current = getScreenState();

  // Default activity for early-return paths (no printer / OTA / disconnected).
  // handleDisplayedPrinterConnectedState() overrides for live-state branches.
  ledSetActivity(LED_ACT_IDLE);

  if (!isAnyPrinterConfigured()) {
    if (current != SCREEN_IDLE && current != SCREEN_OFF) {
      setScreenState(SCREEN_IDLE);
      finishActive = false;
    }
    return;
  }

  if (isOtaAutoInProgress()) {
    if (current != SCREEN_OTA_UPDATE) {
      setScreenState(SCREEN_OTA_UPDATE);
    }
    return;
  }

  // Plug power-confirm modal (#136) is sticky: hold it against the auto state
  // machine (dismissed only by the modal's own input / timeout). Placed after OTA
  // so an auto-OTA still preempts it.
  if (current == SCREEN_POWER_CONFIRM) return;
  if (current == SCREEN_PORTAL_PIN) return;   // closed by handlePortalPinScreen()
  if (current == SCREEN_TOUCH_TEST) return;   // closed by handleTouchTestScreen()

  // Printer error detail is sticky for its window: hold it against the auto
  // state machine until the user taps out, the error clears, or the window runs
  // down. Above camera and the drying peek so neither steals it; below OTA and
  // power-confirm, which both outrank it. Not the only expiry check -
  // handleDisplaySleepTimeouts() runs even when WiFi is down, where this
  // function is never called at all.
  if (current == SCREEN_HMS) {
    if (!hmsScreenExpired() && hmsScreenAvailable()) {
      // Override the LED_ACT_IDLE default set at the top of this function: a
      // print may still be running behind the screen.
      BambuState& hs = displayedPrinter().state;
      if (hs.printing)
        ledSetActivity(hs.gcodeStateId == GCODE_PAUSE ? LED_ACT_PAUSED
                                                      : LED_ACT_PRINTING);
      return;
    }
    closeHmsScreen();
    return;
  }

#if HAS_TOUCH_ZONES
  // AMS unit detail: sticky for its window, like the error screen.
  if (current == SCREEN_AMS_DETAIL) {
    if (!amsDetailExpired() && amsDetailValid()) {
      BambuState& as = displayedPrinter().state;
      if (as.printing)
        ledSetActivity(as.gcodeStateId == GCODE_PAUSE ? LED_ACT_PAUSED
                                                      : LED_ACT_PRINTING);
      return;
    }
    closeAmsDetail();
    return;
  }
#endif

#if BOARD_HAS_CLOCK_KEY
  // Manual screen-off (Key B hold): stays dark even while printing or with
  // keepDisplayOn until the user wakes it via touch or button.
  if (manualScreenOff) {
    if (current != SCREEN_OFF) manualScreenOff = false;
    else return;
  }
#endif
#if HAS_TOUCH_ZONES
  // Clock on demand: above the drying wake and split, which would both take it down.
  if (manualClockShown()) {
    if (manualClockPrintStarted()) { closeManualClock(); return; }
    BambuState& cs = displayedPrinter().state;
    if (cs.printing)
      ledSetActivity(cs.gcodeStateId == GCODE_PAUSE ? LED_ACT_PAUSED : LED_ACT_PRINTING);
    else if (cs.gcodeStateId == GCODE_FINISH)
      handleDisplayedPrinterFinishState(current, cs);   // LED + door ack; leaves the clock up
    else if (cs.gcodeStateId == GCODE_FAILED)
      ledSetActivity(LED_ACT_FAILED);
    return;
  }
#endif

#if BOARD_HAS_CAMERA
  // Camera fullscreen (#120) is sticky: entered/exited only by tap. Hold it
  // until the user taps out or the printer can no longer stream, then drop back
  // to the normal flow (which re-derives the screen next loop).
  if (current == SCREEN_CAMERA) {
    if (cameraCanStreamDisplayedPrinter()) return;
    setScreenState(SCREEN_PRINTING);
    return;
  }
#endif

  // AMS drying peek (#150) is sticky for its timeout: hold it against the auto
  // state machine, then drop back and let the normal flow re-derive next loop.
  // Placed above the drying-wake and split branches so neither steals it.
  // Note this is not the only expiry check - handleDisplaySleepTimeouts() runs
  // even when WiFi is down, where this function is never called at all.
  if (current == SCREEN_DRY_PEEK) {
    bool expired = (long)(millis() - dryPeekUntilMs) >= 0;
    if (!expired &&
        isPrinterActivityStateFresh(rotState.displayIndex) &&
        displayedPrinter().state.printing &&
        displayedPrinter().state.ams.anyDrying) {
      // Override the LED_ACT_IDLE default set at the top of this function: a
      // print is still running behind the peek, so the status LED must not drop
      // out of its printing animation for the ten seconds the screen is up.
      ledSetActivity(displayedPrinter().state.gcodeStateId == GCODE_PAUSE
                     ? LED_ACT_PAUSED : LED_ACT_PRINTING);
      return;
    }
    closeDryPeek();
    return;
  }

  // Global drying-wake: if any fresh printer state is drying, leave sleep-sticky
  // screens regardless of which slot is currently displayed. Point displayIndex
  // at the dryer so the rendered drying screen reflects real state.
  // Suppressed while a display hold is in effect (manual peek or fresh finish) so
  // the held slot is not stolen by a dryer in another slot.
  unsigned long nowMs = millis();
  bool displayHold =
      rotState.displayHoldUntilMs != 0 &&
      (long)(rotState.displayHoldUntilMs - nowMs) > 0;
  if (!displayHold && isSleepStickyScreen(current) && anyPrinterDrying()) {
    uint8_t displayed = rotState.displayIndex < MAX_ACTIVE_PRINTERS
                        ? rotState.displayIndex : 0;
    if (!isPrinterActivityStateFresh(displayed) ||
        !printers[displayed].state.ams.anyDrying) {
      for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
        if (isPrinterActivityStateFresh(i) && printers[i].state.ams.anyDrying) {
          rotState.displayIndex = i;
          triggerDisplayTransition();
          break;
        }
      }
    }
    setScreenState(SCREEN_IDLE);
    setBacklight(getEffectiveBrightness());
    finishActive = false;
    idleClockActive = false;
    return;
  }

  // Split (dual-printer) screen: when the checkbox is on and the layout
  // supports it, show two active printers together instead of rotating. Composes
  // with the rotation mode - below 2 active printers the normal single-printer
  // logic runs. Suppressed during a display hold so a fresh finish / manual peek
  // keeps its single-printer screen for one interval.
  if ((rotState.splitEnabled || rotState.splitForce) && displaySupportsSplit() && !displayHold) {
    uint8_t a = 0, b = 0;
    bool engage = false;
    if (rotState.splitForce) {
      // Testing override: always split the first two configured slots, even
      // when idle/disconnected, so the layout can be checked without two prints.
      uint8_t cfg[MAX_ACTIVE_PRINTERS];
      uint8_t cfgCount = 0;
      for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
        if (isPrinterConfigured(i)) cfg[cfgCount++] = i;
      }
      if (cfgCount >= 2) { a = cfg[0]; b = cfg[1]; engage = true; }
    } else {
      uint8_t active[MAX_ACTIVE_PRINTERS];
      uint8_t activeCount = 0;
      for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
        if (isPrinterActiveForDisplay(i)) active[activeCount++] = i;
      }
      if (activeCount >= 2) { a = active[0]; b = active[1]; engage = true; }
    }
    if (engage) {
      bool pairChanged = (current != SCREEN_SPLIT) ||
                         (rotState.displayIndex != a) || (rotState.splitIndexB != b);
      rotState.displayIndex = a;
      rotState.splitIndexB  = b;
      if (pairChanged) triggerDisplayTransition();  // clear caches for the new pair
      // Wake the panel only on entry (night dimming stays handled by
      // checkNightMode()); avoids a redundant backlight write every loop.
      if (current != SCREEN_SPLIT) setBacklight(getEffectiveBrightness());
      setScreenState(SCREEN_SPLIT);
      finishActive = false;
      idleClockActive = false;
      return;
    }
  }

  BambuState& s = displayedPrinter().state;
  if (!s.connected) {
    uint8_t displayed = rotState.displayIndex < MAX_ACTIVE_PRINTERS
                        ? rotState.displayIndex : 0;
    if (isPrinterActiveForDisplay(displayed)) {
      handleDisplayedPrinterConnectedState(current, s);
      return;
    }
    // A WiFi/MQTT blip during/after a finish would otherwise leave the
    // "user dismissed the post-finish banner" flag sticky forever — and
    // when the printer reconnects on the NEXT print (still GCODE_FINISH
    // briefly at handover), the finish screen would be silently skipped.
    finishDismissedByWake = false;
    if (current != SCREEN_CONNECTING_MQTT && !isSleepStickyScreen(current)) {
      setScreenState(SCREEN_CONNECTING_MQTT);
      finishActive = false;
      connectingScreenStart = millis();
    }
    return;
  }

  handleDisplayedPrinterConnectedState(current, s);
}

static void handleDisplaySleepTimeouts() {
  // Idle/Connecting -> Clock/Off: if all printers are idle or disconnected,
  // transition to clock or off after finishDisplayMins timeout.
  // Covers both SCREEN_IDLE (printer connected but not printing) and
  // SCREEN_CONNECTING_MQTT (printer offline/unreachable at startup).
  ScreenState cur = getScreenState();

  // AMS drying peek (#150) auto-close. This runs unconditionally, unlike
  // updateDisplayedPrinterScreenState() which is gated on WiFi being up - a
  // normal STA drop does not change the screen and AP fallback can be 15 min
  // away, so without this the peek would sit there for the whole outage.
  if (cur == SCREEN_DRY_PEEK && (long)(millis() - dryPeekUntilMs) >= 0) {
    closeDryPeek();
    cur = getScreenState();
  }

  // Same for the error screen, and for the same reason.
  if (cur == SCREEN_HMS && (hmsScreenExpired() || !hmsScreenAvailable())) {
    closeHmsScreen();
    cur = getScreenState();
  }
#if HAS_TOUCH_ZONES
  if (cur == SCREEN_AMS_DETAIL && (amsDetailExpired() || !amsDetailValid())) {
    closeAmsDetail();
    cur = getScreenState();
  }
#endif

  if ((cur == SCREEN_FINISHED || (cur == SCREEN_PRINTING && dpSettings.keepPrintScreen)) &&
      !dpSettings.keepDisplayOn && finishActive) {
    BambuState& fs = displayedPrinter().state;
    bool waitingForDoor = dpSettings.doorAckEnabled && fs.doorSensorPresent &&
                          !fs.doorAcknowledged;
    if (!waitingForDoor) {
      bool timeoutReached = (dpSettings.finishDisplayMins > 0) &&
          (millis() - finishScreenStart > (unsigned long)dpSettings.finishDisplayMins * 60000UL);
      bool immediateClockTransition = (dpSettings.finishDisplayMins == 0) &&
          (dpSettings.showClockAfterFinish || buttonType == BTN_DISABLED);
      if ((timeoutReached || immediateClockTransition) && !anyPrinterPrinting()) {
        transitionToClockOrOff();
        finishActive = false;
      }
    }
  }

  if ((cur == SCREEN_IDLE || cur == SCREEN_CONNECTING_MQTT || manualClockShown() ||
       (cur == SCREEN_PRINTING && dpSettings.keepPrintScreen)) &&
      !dpSettings.keepDisplayOn && dpSettings.finishDisplayMins > 0) {
    // Don't sleep while AMS is drying - the drying screen is useful
    if (!anyPrinterPrinting() && !anyPrinterDrying()) {
      if (!idleClockActive) {
        idleClockStart = millis();
        idleClockActive = true;
      }
      if (millis() - idleClockStart > (unsigned long)dpSettings.finishDisplayMins * 60000UL) {
        transitionToClockOrOff();
      }
    } else {
      idleClockActive = false;
    }
  } else if (cur != SCREEN_IDLE && cur != SCREEN_CONNECTING_MQTT) {
    idleClockActive = false;
  }
}

static void handleConnectingScreenRecovery() {
  // Stuck-state timeout: recover if stuck in a connecting screen too long.
  // Skipped when the screensaver is disabled (#180): the clock is off-limits
  // then, and IDLE only bounces straight back here on the next loop.
  if (dpSettings.keepDisplayOn) return;
  ScreenState curConn = getScreenState();
  if (curConn == SCREEN_CONNECTING_WIFI || curConn == SCREEN_CONNECTING_MQTT) {
    if (connectingScreenStart == 0) connectingScreenStart = millis();
    if (millis() - connectingScreenStart > DISPLAY_STATE_TIMEOUT_MS) {
      Serial.println("[MAIN] State timeout, recovering from connecting screen");
      connectingScreenStart = 0;
      if (dpSettings.showClockAfterFinish) {
        setScreenState(SCREEN_CLOCK);
      } else {
        setScreenState(SCREEN_IDLE);
      }
    }
  } else {
    connectingScreenStart = 0;
  }
}

// Schedule a chamber-light-off for a slot if the given automation flag is set.
// The off is published later by processLightTimers() once the delay elapses.
// A delay of 0 fires on the next loop (due = now, but never the 0 sentinel).
static void scheduleLightOff(uint8_t slot, uint8_t flag) {
  PrinterConfig& cfg = printers[slot].config;
  if (!(cfg.lightFlags & flag)) return;
  unsigned long due = millis() + (unsigned long)cfg.lightOffDelayMin * 60000UL;
  if (due == 0) due = 1;  // 0 means "none pending"
  printers[slot].state.lightOffDueMs = due;
}

// Fire any chamber-light-off whose delay has elapsed. Called once per loop.
static void processLightTimers() {
  unsigned long now = millis();
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (!isPrinterConfigured(i)) continue;
    BambuState& ps = printers[i].state;
    if (ps.lightOffDueMs != 0 && (long)(now - ps.lightOffDueMs) >= 0) {
      ps.lightOffDueMs = 0;
      requestLightCommand(i, false);
    }
  }
}

#if HAS_HMS_UI
// Per-slot error-alert edge tracking. Deliberately not folded into
// handleGcodeStateTransitions(): an error appears and clears with gcode_state
// parked on RUNNING, so it is a different axis with a different edge.
static uint32_t prevErrorBadgeId[MAX_ACTIVE_PRINTERS] = { 0 };
static bool     prevErrorBadgeSeen[MAX_ACTIVE_PRINTERS] = { false };
// Tracked separately from the id: the alert channels are started by a rising
// edge but have to be stopped by the falling one, and "no badge" is several
// different ids (the cancel bit rides in the same word).
static bool     prevErrorBadgeActive[MAX_ACTIVE_PRINTERS] = { false };

// Alert channels + auto-present. Fires once per new error, across all slots,
// not just the one on screen - the alert hardware is global and an error on the
// printer you are not looking at is exactly the one you need told about.
static void handleErrorAlerts() {
  if (!dispSettings.hmsEnabled) {
    // Switching the feature off takes the badge off every surface at once, so
    // an episode still running is announcing something nothing else shows.
    bool wasAlerting = false;
    for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
      if (!prevErrorBadgeActive[i]) continue;
      prevErrorBadgeActive[i] = false;
      wasAlerting = true;
      glowClearError(i);
    }
    if (wasAlerting) ledStopErrorEpisode();
    return;
  }

  uint8_t  alertSlot  = 0xFF;
  uint8_t  alertSev   = 0xFF;   // lower is worse: 1 fatal .. 3 common
  uint16_t alertColor = CLR_RED;
  bool     anyActive  = false;

  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (!isPrinterConfigured(i)) continue;
    const BambuState& ps = printers[i].state;
    const uint32_t id = errorBadgeId(ps);
    const ErrorBadge b = errorBadgeFor(ps);
    if (b.active) anyActive = true;

    // First sight initialises without firing. Booting, or reconnecting, into a
    // standing error is not news - the HMS domain has the baseline rule for
    // this, and print_error has nothing else.
    if (!prevErrorBadgeSeen[i]) {
      prevErrorBadgeSeen[i] = true;
      prevErrorBadgeId[i] = id;
      prevErrorBadgeActive[i] = b.active;
      continue;
    }

    // Recovery edge. The badge is level-driven and disappears on its own, but
    // the alert channels are episodes: the glow's reminder duration modes never
    // end by themselves, so a cleared fault left the band red over the rest of
    // the print and over the finish screen after it (issue #165).
    if (prevErrorBadgeActive[i] && !b.active) glowClearError(i);
    prevErrorBadgeActive[i] = b.active;

    const bool isNew = b.active && id != prevErrorBadgeId[i];
    prevErrorBadgeId[i] = id;
    if (!isNew) continue;

    // Worst severity wins; a tie goes to the lower slot.
    if (alertSlot == 0xFF || b.severity < alertSev) {
      alertSlot  = i;
      alertSev   = b.severity;
      alertColor = errorSeverityColor(b.severity);
    }
  }

  // One status LED serves every slot, so it may only be silenced once no
  // configured printer is showing a badge at all - otherwise a two-printer
  // setup would have the recovered one switch off the other's strobe. Placed
  // before the early return so a recovery with no new alert still reaches it.
  if (!anyActive) ledStopErrorEpisode();

  if (alertSlot == 0xFF) return;

  const uint8_t mask = dispSettings.hmsAlertMask;
  // Dropped silently if another melody is already playing (buzzer.cpp) - an
  // error landing inside a finish jingle loses, which is the right way round.
  if (mask & 0x02) buzzerPlay(BUZZ_ERROR);
  if (mask & 0x01) glowNotifyEvent(alertSlot, GLOW_EV_ERROR, alertColor);
  if (mask & 0x04) ledStartErrorEpisode();

  if (dispSettings.hmsAutoPresent == 0) return;
  const ScreenState cur = getScreenState();
  // OTA and the power-confirm modal are not interruptible: one is writing
  // flash, the other is holding a frozen target the user is confirming.
  if (cur == SCREEN_OTA_UPDATE || cur == SCREEN_POWER_CONFIRM || cur == SCREEN_PORTAL_PIN ||
      cur == SCREEN_TOUCH_TEST) return;
  // Leaving SCREEN_OFF / SCREEN_CLOCK restores the backlight unconditionally,
  // so the wake bit cannot gate the backlight - it gates whether we change
  // screens from a sleeping display at all.
  const bool asleep = isSleepStickyScreen(cur) && !manualClockShown();
  if (asleep && !(mask & 0x08)) return;

  if (rotState.displayIndex != alertSlot) {
    rotState.displayIndex = alertSlot;
    triggerDisplayTransition();
  }
  // Hold the slot so auto-rotation does not pull the erroring printer out from
  // under the screen the moment it closes.
  rotState.displayHoldUntilMs = millis() + rotState.intervalMs;
  if (asleep) setBacklight(getEffectiveBrightness());
  openHmsScreen(dispSettings.hmsAutoPresent == 2 ? 0 : HMS_AUTO_PRESENT_MS);
}
#endif  // HAS_HMS_UI

static void handleGcodeStateTransitions() {
  // Per-slot transition tracking. All transition checks must happen BEFORE
  // updating prevGcodeStateId[i] at the end - so a single combined helper
  // is the only safe way to handle multiple transition-driven behaviors.
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (!isPrinterConfigured(i)) continue;
    BambuState& ps = printers[i].state;

    if (prevGcodeStateSeen[i]) {
      if (ps.gcodeStateId == GCODE_FAILED && prevGcodeStateId[i] != GCODE_FAILED) {
        buzzerPlay(BUZZ_ERROR);
        glowNotifyEvent(i, GLOW_EV_FAILED);
        scheduleLightOff(i, LIGHT_OFF_ON_FAILED);
      }
      if (ps.gcodeStateId == GCODE_FINISH && prevGcodeStateId[i] != GCODE_FINISH) {
        // Edge glow arms on this per-slot FINISH edge. This includes the first
        // real report after boot (UNKNOWN -> FINISH) for a printer already
        // sitting in FINISH at power-on: that fires the glow intentionally, to
        // match the LED + buzzer finish announce, which the screen path
        // (handleDisplayedPrinterFinishState, via finishBuzzerPlayed) already
        // fires on boot-on-finished. Boot celebration is consistent across all
        // three, not a stale-state bug.
        glowNotifyEvent(i, GLOW_EV_FINISH);
        if (buzzerSettings.bedCooldownAlert) {
          ps.bedCooldownAlertArmed = true;
        }
        // Completion time (#158). Only stamp a finish whose print start we
        // actually saw - otherwise this edge could be a reconnect re-reporting
        // an old FINISH, or the first report from a printer that was already
        // done, and we would record "now" as the completion time. When we
        // cannot date a finish, show nothing rather than the previous print's
        // time. Deliberately not folded into the finishBuzzerPlayed latch
        // below: updateDisplayedPrinterScreenState() runs earlier in the loop
        // and has already set that flag for the printer that is on screen.
        if (!ps.finishTimeLatched) {
          time_t nowEpoch = time(nullptr);
          ps.finishEpoch = (nowEpoch > NTP_SYNCED_EPOCH) ? (uint32_t)nowEpoch : 0;
          ps.finishTimeLatched = true;
        } else {
          ps.finishEpoch = 0;
        }
        // Announce the finish even if this slot is not the one on screen: fire the
        // one-shot per-slot alert, snap the display to the finished slot, and hold
        // it there for one rotation interval so the finish screen is seen. The
        // finish screen itself is set by the displayed-printer path next loop.
        if (!ps.finishBuzzerPlayed) {
          buzzerPlay(BUZZ_PRINT_FINISHED);
          ledStartFinishEffect();
          ps.finishBuzzerPlayed = true;
        }
        // Suppress the display-snap side effects while the power-confirm modal is
        // up (they would steal the frozen target / drop the modal), and while the
        // display is in a sleep-sticky screen (clock / off). In sleep-sticky the
        // finish screen is intentionally kept asleep (handleDisplayedPrinterFinishState),
        // so waking the backlight here would light a blank panel that nothing turns
        // back off - the "turn display off after finish" case, most visible when a
        // second printer finishes after the first already put the panel to sleep.
        // The one-shot alert + light + Tasmota bookkeeping below still run.
        // A clock opened by hand is not a sleeping panel: the finish takes it down.
        if (manualClockShown()) closeOverlayForFinish();
        if (getScreenState() != SCREEN_POWER_CONFIRM &&
            !isSleepStickyScreen(getScreenState())) {
          // A finish outranks the drying peek (#150): this branch moves
          // displayIndex, and leaving the peek up would render another
          // printer's drying data under it. Close it and let the state machine
          // land on the finish screen.
          if (getScreenState() == SCREEN_DRY_PEEK) closeDryPeek();
          // Same for the error and AMS detail screens: they are bound to the
          // printer that was on screen when they opened.
          if (getScreenState() == SCREEN_HMS || getScreenState() == SCREEN_AMS_DETAIL)
            closeOverlayForFinish();
          if (rotState.displayIndex != i) {
            rotState.displayIndex = i;
            triggerDisplayTransition();
          }
          setBacklight(getEffectiveBrightness());
          rotState.displayHoldUntilMs = millis() + rotState.intervalMs;
        }
        scheduleLightOff(i, LIGHT_OFF_ON_FINISH);
      }
      if ((prevGcodeStateId[i] == GCODE_FINISH || prevGcodeStateId[i] == GCODE_FAILED) &&
          ps.gcodeStateId != GCODE_FINISH && ps.gcodeStateId != GCODE_FAILED) {
        glowClearSlot(i);  // printer moved on - drop its pending/active glow
      }
      if (isPrintingGcodeState(ps.gcodeStateId) &&
          !isPrintingGcodeState(prevGcodeStateId[i])) {
        ps.bedCooldownAlertArmed = false;
        ps.finishBuzzerPlayed = false;  // per-slot reset so a hidden printer's next finish still beeps
        ps.finishEpoch = 0;
        ps.finishTimeLatched = false;   // arm: this print's finish is ours to stamp
        if (printers[i].config.lightFlags & LIGHT_ON_AT_START)
          requestLightCommand(i, true);  // also cancels any pending auto-off
      }

      // Per-slot Tasmota print start/end edges — independent of which printer
      // is on screen, so dual-plug stats stay accurate even when displaying
      // the other printer.
      uint8_t plug = tasmotaPlugForPrinterSlot(i);
      if (plug != 0xFF) {
        bool wasPrinting = isPrintingGcodeState(prevGcodeStateId[i]);
        bool isPrinting  = isPrintingGcodeState(ps.gcodeStateId);
        if (isPrinting && !wasPrinting) {
          tasmotaMarkPrintStart(plug, prevGcodeStateId[i] == GCODE_UNKNOWN);
        }
        if (isPrinting && ps.taskId[0]) tasmotaTrackPrint(plug, ps.taskId, ps.subtaskName);
        if (ps.gcodeStateId == GCODE_FINISH && prevGcodeStateId[i] != GCODE_FINISH) {
          tasmotaMarkPrintEnd(plug);
        }
      }
    }
    prevGcodeStateId[i] = ps.gcodeStateId;
    prevGcodeStateSeen[i] = true;
  }
}

static void handleBedCooldownBuzzers() {
  // Option disabled - clear all armed flags so re-enabling later doesn't
  // fire a stale alert (e.g. user toggles off, bed cools below threshold,
  // user toggles back on -> would otherwise trigger immediately).
  if (!buzzerSettings.bedCooldownAlert) {
    for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
      printers[i].state.bedCooldownAlertArmed = false;
    }
    return;
  }
  if (buzzerIsPlaying()) return;  // wait for finish melody to clear

  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (!isPrinterConfigured(i)) continue;
    BambuState& ps = printers[i].state;
    if (!ps.bedCooldownAlertArmed) continue;
    if (!ps.connected) continue;

    // Door-open ack per slot: user came to grab the print, cancel pending alert.
    if (dpSettings.doorAckEnabled && ps.doorSensorPresent && ps.doorOpen) {
      ps.bedCooldownAlertArmed = false;
      continue;
    }

    // Defensive: a new print is running, kill the armed state.
    if (isPrintingGcodeState(ps.gcodeStateId)) {
      ps.bedCooldownAlertArmed = false;
      continue;
    }

    if (ps.bedTemp <= 0.5f) continue;  // MQTT data sanity
    if (ps.bedTemp > (float)buzzerSettings.bedCooldownThresholdC) continue;

    buzzerPlay(BUZZ_BED_COOLDOWN);
    ps.bedCooldownAlertArmed = false;  // fire-and-forget (quiet hours = silent skip)
    break;  // one alert per loop tick
  }
}

// ---------------------------------------------------------------------------
//  Display rotation logic (multi-printer)
// ---------------------------------------------------------------------------
static bool slotListContains(const uint8_t slots[], uint8_t count, uint8_t slot) {
  for (uint8_t i = 0; i < count; i++) {
    if (slots[i] == slot) return true;
  }
  return false;
}

static void rotateWithinSlots(const uint8_t slots[], uint8_t count, unsigned long now) {
  uint8_t current = rotState.displayIndex;
  for (uint8_t attempt = 1; attempt <= MAX_ACTIVE_PRINTERS; attempt++) {
    uint8_t next = (current + attempt) % MAX_ACTIVE_PRINTERS;
    for (uint8_t c = 0; c < count; c++) {
      if (slots[c] == next && next != current) {
        rotState.displayIndex = next;
        triggerDisplayTransition();
        rotState.lastRotateMs = now;
        return;
      }
    }
  }

  rotState.lastRotateMs = now;
}

static void handleRotation() {
  // Split view owns the screen while it is active - never rotate underneath it.
  if (getScreenState() == SCREEN_SPLIT) return;
  if (rotState.mode == ROTATE_OFF) return;
  if (getActiveConnCount() < 2) return;

  // Don't rotate when display is in clock, off, or finished state,
  // UNLESS a printer is actively printing or drying (wake up to show it)
  ScreenState scr = getScreenState();
  if (scr == SCREEN_CLOCK || scr == SCREEN_OFF || scr == SCREEN_FINISHED) {
    if (!anyPrinterPrinting() && !anyPrinterDrying()) return;
    // A printer became active - wake display and let rotation proceed
    setBacklight(getEffectiveBrightness());
  }

  unsigned long now = millis();

  // Keep a manually-peeked or freshly-finished slot on screen for one interval:
  // suppress both the Smart snap-to-active and within-active rotation.
  bool displayHold =
      rotState.displayHoldUntilMs != 0 &&
      (long)(rotState.displayHoldUntilMs - now) > 0;
  if (displayHold) return;

  // Gather candidates
  uint8_t connectedCandidates[MAX_ACTIVE_PRINTERS];
  uint8_t connectedCount = 0;
  uint8_t activeCandidates[MAX_ACTIVE_PRINTERS];
  uint8_t activeCount = 0;

  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (!isPrinterConfigured(i)) continue;
    if (printers[i].state.connected) connectedCandidates[connectedCount++] = i;
    if (isPrinterActiveForDisplay(i)) activeCandidates[activeCount++] = i;
  }

  if (rotState.mode == ROTATE_SMART) {
    if (activeCount > 0) {
      // Active slots (printing or AMS drying) hide idle slots in Smart mode.
      // A single active printer snaps immediately, independent of the timer.
      if (activeCount == 1 ||
          !slotListContains(activeCandidates, activeCount, rotState.displayIndex)) {
        if (rotState.displayIndex != activeCandidates[0]) {
          rotState.displayIndex = activeCandidates[0];
          triggerDisplayTransition();
        }
        rotState.lastRotateMs = now;
        return;
      }

      if (now - rotState.lastRotateMs < rotState.intervalMs) return;
      rotateWithinSlots(activeCandidates, activeCount, now);
      return;
    }
  }

  if (connectedCount == 0) return;
  if (now - rotState.lastRotateMs < rotState.intervalMs) return;

  // No active Smart candidates, or ROTATE_AUTO: cycle connected printers.
  rotateWithinSlots(connectedCandidates, connectedCount, now);
}

// ---------------------------------------------------------------------------
void setup() {
#if defined(BAT_EN)
  // Waveshare ESP32-S3-Touch-LCD-1.54 needs BAT_EN high to keep running
  // after releasing the center PWR button when booting from battery.
  gpio_hold_dis((gpio_num_t)BAT_EN);  // release hold from previous deep sleep
  pinMode(BAT_EN, OUTPUT);
  digitalWrite(BAT_EN, HIGH);
#endif
#if HAS_KNOB
  knobInit();
#endif
#if defined(BOARD_BTN_1)
  pinMode(BOARD_BTN_1, INPUT_PULLUP);
#endif
#if defined(BOARD_BTN_2)
  pinMode(BOARD_BTN_2, INPUT_PULLUP);
#endif
#if defined(BOARD_BTN_3)
  pinMode(BOARD_BTN_3, INPUT_PULLUP);
#endif
  Serial.begin(115200);
  Serial.printf("\n=== BambuHelper %s Starting ===\n", FW_VERSION);
#if HAS_UI_LVGL
  // The core keeps mallocs up to 4 KB in internal RAM: LVGL's objects, and lwIP
  // queues of up to 64 KB per connection - one portal page load took all of it.
  heap_caps_malloc_extmem_enable(128);
#endif
#if WIFI_VIA_COPROCESSOR
  hostedMemoryBegin();
#endif
  tlsMemoryBegin();

  loadSettings();
  recordBootSlotVersion();  // names this slot's fw for the OTA rollback UI
  initDisplay();
  Battery::begin();
  splashEnd = millis() + 2000;
  startWiFiDuringSplash();
  setBacklight(brightness);
}

void loop() {
  if (handleSplashPhase()) {
    flushFrame();  // commit splash draws to panel (no-op on non-JC boards)
    return;
  }

  handleWiFi();
  handleWebServer();
  ssdpTick();  // closes SSDP scan sockets when the window elapses (no-op otherwise)
  handleBoardPowerOff();
  handleWakeButton();
#if HAS_KNOB
  handleKnob();
#endif

  if (isWiFiConnected() && !isAPMode()) {
    updateDisplayedPrinterScreenState();
  }

  handleDisplaySleepTimeouts();
  handleConnectingScreenRecovery();
  handleGcodeStateTransitions();
#if HAS_HMS_UI
  handleErrorAlerts();
#endif
  processLightTimers();
  handleBedCooldownBuzzers();

  buzzerTick();
  Battery::tick();
  // LED follows the panel into sleep: any path into SCREEN_OFF (after-finish
  // "turn display off", printer powered off) suspends the status LED; any wake
  // restores it. Synced on the boundary crossing only.
  {
    static bool ledSleepSynced = false;
    bool screenOff = (getScreenState() == SCREEN_OFF);
    if (screenOff != ledSleepSynced) {
      ledSleepSynced = screenOff;
      ledSetSuspended(screenOff);
    }
  }
  // LED off during night mode (opt-in): dark for the whole night window,
  // independent of the panel sleep state above.
  {
    static bool ledNightSynced = false;
    bool nightOff = ledSettings.nightOff && isNightModeActive();
    if (nightOff != ledNightSynced) {
      ledNightSynced = nightOff;
      ledSetNightSuspended(nightOff);
    }
  }
  ledTick();
  checkNightMode();

#if BOARD_HAS_CAMERA
  // Camera (#120) lifecycle (cheap, non-blocking): open the 2nd TLS socket only
  // while the camera UI is on screen (fullscreen, or printing screen with a
  // visible camera tile) and the printer can stream; close it otherwise so heap
  // returns to baseline, or if rotation moved the displayed printer out from
  // under an open stream. The blocking socket work runs in the tail below.
  {
    bool wantCamera = cameraCanStreamDisplayedPrinter() &&
        (getScreenState() == SCREEN_CAMERA ||
         (getScreenState() == SCREEN_PRINTING && cameraDisplayedHasCameraTile()));
    if (cameraActive() && (!wantCamera || !cameraStreamingDisplayed())) cameraStop();
    if (wantCamera && !cameraActive())                                  cameraBegin();
  }
#endif

  thumbService();
  handlePortalPinScreen();
  handleTouchTestScreen();
  updateDisplay();

  // MQTT and rotation after display update - TLS reconnect can block for
  // several seconds so we handle it last to keep UI responsive.
  // Skip during auto-OTA: that path already holds a TLS session to GitHub
  // and a concurrent second TLS session to Bambu Cloud is unsupported.
  if (isWiFiConnected() && !isAPMode() && isAnyPrinterConfigured() && !isOtaAutoInProgress()) {
    handleBambuMqtt();
    // Freeze auto-rotation while the camera fullscreen or the power-confirm modal
    // is up so the displayed printer (and its stream / target) does not drift.
    if (getScreenState() != SCREEN_CAMERA &&
        getScreenState() != SCREEN_POWER_CONFIRM &&
        getScreenState() != SCREEN_HMS &&
        getScreenState() != SCREEN_PORTAL_PIN &&
        getScreenState() != SCREEN_TOUCH_TEST &&
        getScreenState() != SCREEN_AMS_DETAIL &&
        !manualClockShown() &&
        getScreenState() != SCREEN_DRY_PEEK) handleRotation();
  }

  // Commit the framebuffer sprite to the panel. On JC3248W535 this is a
  // ~20ms QSPI push (300 KB @ 32MHz QIO); on all other boards it's a no-op
  // since draws go directly to the panel.
  flushFrame();

  // Plug power-confirm (#136): fire the blocking relay command only after the
  // "Sending..." frame is committed, and time out the result flash. Runs after
  // flushFrame() for the same reason cameraService() does.
  handlePowerConfirmService();

#if BOARD_HAS_CAMERA
  // Blocking camera socket work (connect can stall up to the TLS timeout) runs
  // dead last - AFTER flushFrame() - so on the framebuffer board (JC3248W535,
  // where draws are only visible once pushed) a stalled connect never delays the
  // already-rendered frame, only the start of the next loop.
  cameraService();
#endif
}
