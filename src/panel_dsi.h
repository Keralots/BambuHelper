#ifndef PANEL_DSI_H
#define PANEL_DSI_H

#include "config.h"

#if PANEL_IS_MIPI_DSI
#include <stdint.h>

// MIPI-DSI video-mode panel: two PSRAM framebuffers, scanned continuously.
static const int16_t DSI_W = 1024;
static const int16_t DSI_H = 600;

// Powers the panel up and starts the scan (black). Call it on the core the
// presenting task is pinned to: the refresh interrupt lands there.
bool panelDsiBegin();
void panelDsiPrepareRestart();         // dark panel across a chip reset
uint16_t* panelDsiBuffer(uint8_t i);   // 0 or 1, native RGB565

// Shows `fb` from the next refresh on and returns once the scan has left the
// other buffer. False when no refresh came within 100 ms.
bool panelDsiPresent(const uint16_t* fb);

#endif  // PANEL_IS_MIPI_DSI
#endif  // PANEL_DSI_H
