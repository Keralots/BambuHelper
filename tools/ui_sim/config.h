// Stands in for include/config.h when the LVGL screens are built on a PC.
// UI_SIM_800x480 picks the 4.3" panel instead of the 7" one.
#pragma once
#define HAS_UI_LVGL 1
#ifdef UI_SIM_800x480
#define PANEL_IS_MIPI_DSI 0
#else
#define PANEL_IS_MIPI_DSI 1
#endif
