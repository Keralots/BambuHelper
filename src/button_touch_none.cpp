// Fallback touch backend: compiled when NO explicit USE_* driver is selected.
// Two sub-cases (see button_touch_backend.h):
//   - a board that exposes a LovyanGFX-handled resistive panel via TOUCH_CS but
//     no dedicated driver -> poll getTouch() on the panel device. Used by
//     cyd_2432s024 (#186, XPT2046 shared with the LCD bus); cyd/tzt define
//     USE_XPT2046, which wins over TOUCH_CS.
//   - no touchscreen at all (esp32s3, esp32c3, the round/DIY envs) -> a true no-op.
#include "button_touch_backend.h"

#if (defined(USE_XPT2046) + defined(USE_CST816) + defined(USE_CST328) \
     + defined(USE_FT5X06) + defined(USE_FT6336) + defined(USE_AXS_TOUCH) + defined(USE_ST77922_TOUCH) \
     + defined(USE_GT911) + defined(USE_CST92XX) + defined(USE_STOPWATCH_TOUCH) + defined(USE_CHSC6540)) == 0

#if defined(TOUCH_CS)

#include "display_ui.h"  // displayDevice() for getTouch()

void touchInit() {}

TouchPoll touchPoll() {
  uint16_t tx, ty;
  bool down = displayDevice().getTouch(&tx, &ty);
  return {TouchEvent::None, down};
}

#else  // no touchscreen at all

void touchInit() {}

TouchPoll touchPoll() {
  return {TouchEvent::None, false};
}

#endif  // TOUCH_CS

#endif  // no explicit driver
