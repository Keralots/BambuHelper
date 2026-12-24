#ifndef UI_LVGL_H
#define UI_LVGL_H

#include "config.h"

#if HAS_UI_LVGL
#include <stdint.h>

// LVGL frontend of the large-screen boards. LVGL runs in its own task, so a
// blocking network call in loop() never freezes the screen; only that task may
// call lv_*. The classic screens still draw, into a 480x480 canvas in PSRAM
// that this frontend shows wherever it has no screen of its own.

// Panel up, touch up, task started. Called once from initDisplay().
bool uiLvglBegin();

// End of a loop() pass: hands rows y0..y1 of the classic canvas over (y0 > y1 =
// nothing new). False = the UI is busy, offer the same rows again next pass.
bool uiLvglLoopTick(const uint16_t* canvas, int16_t y0, int16_t y1);

// Redraws the upload progress from within a blocked loop().
void uiLvglShowUpload();

// Finger state for the classic button logic; only touches on the canvas count.
// Unknown = the controller did not answer: not a release, and never a hold.
enum class UiTouch : uint8_t { Up, Down, Unknown };
UiTouch uiLvglCanvasTouch();

// The LVGL frontend draws the screen loop() is on, so the classic one need not.
bool uiLvglOwnsScreen();

// The frame being shown, native RGB565; nullptr before the first one.
const uint16_t* uiLvglFrame(int16_t* w, int16_t* h);

// Health numbers for /status and the bring-up screen.
struct UiHealth {
  uint16_t fps;           // frames shown in the last second
  uint16_t renderMaxMs;   // slowest frame of the last 10 s, without the refresh wait
  uint32_t loopMaxMs;     // longest loop() pass of the last 10 s
  uint32_t loopWorstMs;   // ... since boot
  uint32_t missedSync;    // frames that saw no refresh within 100 ms
};
UiHealth uiLvglHealth();

#endif  // HAS_UI_LVGL
#endif  // UI_LVGL_H
