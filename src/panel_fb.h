#ifndef PANEL_FB_H
#define PANEL_FB_H

#include "config.h"

#if HAS_UI_LVGL
#include <stdint.h>

// Panel scanned continuously from two PSRAM framebuffers: MIPI-DSI video mode
// (ESP32-P4, panel_dsi.cpp) or parallel RGB (ESP32-S31, panel_rgb.cpp).
#define UI_1024x600  PANEL_IS_MIPI_DSI   // 7"; else 800x480 on 4.3", where the text shrinks less than the rest
#if UI_1024x600
static const int16_t PANEL_W = 1024;
static const int16_t PANEL_H = 600;
#else
static const int16_t PANEL_W = 800;
static const int16_t PANEL_H = 480;
#endif

// Powers the panel up and starts the scan (black). Call it on the core the
// presenting task is pinned to: the refresh interrupt lands there.
bool panelFbBegin();
void panelFbPrepareRestart();         // dark panel across a chip reset
uint16_t* panelFbBuffer(uint8_t i);   // 0 or 1, native RGB565

// Shows `fb` from the next refresh on and returns once the scan has left the
// other buffer. False when no refresh came within 100 ms.
bool panelFbPresent(const uint16_t* fb);

#endif  // HAS_UI_LVGL
#endif  // PANEL_FB_H
