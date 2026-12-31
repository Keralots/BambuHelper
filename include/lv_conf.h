// LVGL 9.5 configuration of the HAS_UI_LVGL boards (ESP32-P4, ESP32-S31). Everything not
// set here keeps the default of lv_conf_internal.h.
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH             16

// On the board from PSRAM, src/ui_lvgl/lv_mem_psram.cpp. tools/ui_sim has only malloc.
#ifdef ESP_PLATFORM
#define LV_USE_STDLIB_MALLOC       LV_STDLIB_CUSTOM
#else
#define LV_USE_STDLIB_MALLOC       LV_STDLIB_CLIB
#endif
#define LV_USE_STDLIB_STRING       LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF      LV_STDLIB_CLIB

#define LV_DEF_REFR_PERIOD         16
#define LV_DPI_DEF                 170     // 7" 1024x600
#define LV_USE_OS                  LV_OS_NONE
#define LV_USE_DRAW_SW_ASM         LV_DRAW_SW_ASM_NONE

#define LV_USE_LOG                 1
#define LV_LOG_LEVEL               LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF              1

#define LV_FONT_MONTSERRAT_14      1
#define LV_FONT_MONTSERRAT_20      1
#define LV_FONT_MONTSERRAT_28      1

#define LV_USE_QRCODE              1

#define LV_BUILD_EXAMPLES          0
#define LV_BUILD_DEMOS             0

#endif  // LV_CONF_H
