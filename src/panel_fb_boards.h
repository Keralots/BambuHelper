#ifndef PANEL_FB_BOARDS_H
#define PANEL_FB_BOARDS_H

// Per-board facts of the panels behind panel_fb.h: supplies, reset, video timing,
// init commands and the pins the board already uses. Included by panel_dsi.cpp,
// panel_rgb.cpp and the pin resolvers (button / buzzer / LED).

#include <stdint.h>
#include "config.h"

#if PANEL_IS_MIPI_DSI

struct DsiInitCmd {
  uint8_t  cmd;
  uint8_t  data[14];
  uint8_t  len;
  uint16_t delayMs;
};

#if defined(BOARD_IS_WS_P4_7B)
// Waveshare ESP32-P4-WIFI6-Touch-LCD-7B: EK79007. Values proven on this board
// by the TouchDeck firmware.
#define DSI_PIN_EN_1V8       -1
#define DSI_PIN_EN_3V3       -1
#define DSI_PIN_RST          33
#define DSI_RST_AFTER_BUS    0
#define DSI_RST_WAIT_MS      20
#define DSI_LANE_MBPS        1000
#define DSI_DPI_CLK_MHZ      52      // ~60 Hz
#define DSI_HSYNC            10
#define DSI_HBP              160
#define DSI_HFP              160
#define DSI_VSYNC            1
#define DSI_VBP              23
#define DSI_VFP              12
// The glass is mounted upside down: MADCTL 0x02 turns the scan by 180 in the
// panel, the touch coordinates are turned to match.
#define PANEL_TOUCH_FLIP       1
static constexpr DsiInitCmd DSI_INIT[] = {
  {0xB2, {0x10}, 1, 0}, {0x80, {0x8B}, 1, 0}, {0x81, {0x78}, 1, 0},
  {0x82, {0x84}, 1, 0}, {0x83, {0x88}, 1, 0}, {0x84, {0xA8}, 1, 0},
  {0x85, {0xE3}, 1, 0}, {0x86, {0x88}, 1, 0}, {0x36, {0x02}, 1, 0},
  {0x11, {}, 0, 120},
};

inline bool panelBoardPinReserved(uint8_t p) {
  return (p >= 7 && p <= 19) ||              // I2C, I2S, C6 SDIO
         p == 21 || p == 22 ||               // CAN
         (p >= 24 && p <= 27) ||             // USB, RS485
         (p >= 32 && p <= 45) ||             // backlight, LCD reset, straps, UART0, microSD
         p == 53 || p == 54 || p > 54;       // amplifier, C6 reset
}

#elif defined(BOARD_IS_VIEWE_P4_7)
// VIEWE UEP4S070H1024V600C-WBA: JD9165BA. Values from the vendor BSP
// (VIEWESMART/7-1024X600-ESP32-P4-C6-TOUCH-DISPLAY) and schematic, run on
// hardware here. The panel stays dark until both supply enables are high.
#define DSI_PIN_EN_1V8       4
#define DSI_PIN_EN_3V3       5
#define DSI_PIN_RST          22
#define DSI_RST_AFTER_BUS    1       // vendor order: lanes up, then reset
#define DSI_RST_WAIT_MS      120
#define DSI_LANE_MBPS        600
#define DSI_DPI_CLK_MHZ      50
#define DSI_HSYNC            20
#define DSI_HBP              136
#define DSI_HFP              160
#define DSI_VSYNC            2
#define DSI_VBP              12
#define DSI_VFP              20
#define PANEL_TOUCH_FLIP       0
static constexpr DsiInitCmd DSI_INIT[] = {   // 0x30 picks the register page
  {0x36, {0x00}, 1, 0},
  {0x30, {0x00}, 1, 0}, {0xF7, {0x49, 0x61, 0x02, 0x00}, 4, 0},
  {0x30, {0x01}, 1, 0}, {0x04, {0x0C}, 1, 0}, {0x05, {0x08}, 1, 0},
  {0x0B, {0x11}, 1, 0},                      // 2 lanes
  {0x20, {0x04}, 1, 0}, {0x1F, {0x00}, 1, 0}, {0x23, {0x38}, 1, 0},
  {0x28, {0x18}, 1, 0}, {0x29, {0x29}, 1, 0}, {0x2A, {0x01}, 1, 0},
  {0x2B, {0x29}, 1, 0}, {0x2C, {0x01}, 1, 0},
  {0x30, {0x02}, 1, 0}, {0x00, {0x05}, 1, 0}, {0x01, {0x22}, 1, 0},
  {0x02, {0x08}, 1, 0}, {0x03, {0x12}, 1, 0}, {0x04, {0x16}, 1, 0},
  {0x05, {0x64}, 1, 0}, {0x06, {0x00}, 1, 0}, {0x07, {0x00}, 1, 0},
  {0x08, {0x78}, 1, 0}, {0x09, {0x00}, 1, 0}, {0x0A, {0x04}, 1, 0},
  {0x0B, {0x16, 0x17, 0x0B, 0x0D, 0x0D, 0x0D, 0x11, 0x10, 0x07, 0x07, 0x09}, 11, 0},
  {0x0C, {0x09, 0x1E, 0x1E, 0x1C, 0x1C, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D}, 11, 0},
  {0x0D, {0x0A, 0x05, 0x0B, 0x0D, 0x0D, 0x0D, 0x11, 0x10, 0x06, 0x06, 0x08}, 11, 0},
  {0x0E, {0x08, 0x1F, 0x1F, 0x1D, 0x1D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D}, 11, 0},
  {0x0F, {0x0A, 0x05, 0x0D, 0x0B, 0x0D, 0x0D, 0x11, 0x10, 0x1D, 0x1D, 0x1F}, 11, 0},
  {0x10, {0x1F, 0x08, 0x08, 0x06, 0x06, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D}, 11, 0},
  {0x11, {0x16, 0x17, 0x0D, 0x0B, 0x0D, 0x0D, 0x11, 0x10, 0x1C, 0x1C, 0x1E}, 11, 0},
  {0x12, {0x1E, 0x09, 0x09, 0x07, 0x07, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D}, 11, 0},
  {0x13, {0x00, 0x00, 0x00, 0x00}, 4, 0}, {0x14, {0x00, 0x00, 0x41, 0x41}, 4, 0},
  {0x15, {0x00, 0x00, 0x00, 0x00}, 4, 0}, {0x17, {0x00}, 1, 0},
  {0x18, {0x85}, 1, 0}, {0x19, {0x06, 0x09}, 2, 0}, {0x1A, {0x05, 0x08}, 2, 0},
  {0x1B, {0x0A, 0x04}, 2, 0}, {0x26, {0x00}, 1, 0}, {0x27, {0x00}, 1, 0},
  {0x30, {0x06}, 1, 0},                      // gamma
  {0x12, {0x3F, 0x26, 0x27, 0x35, 0x2D, 0x34, 0x3F, 0x3F, 0x3F, 0x35, 0x2A, 0x20, 0x16, 0x08}, 14, 0},
  {0x13, {0x3F, 0x26, 0x28, 0x35, 0x27, 0x29, 0x29, 0x2F, 0x35, 0x2F, 0x26, 0x20, 0x16, 0x08}, 14, 0},
  {0x30, {0x0A}, 1, 0}, {0x02, {0x4F}, 1, 0}, {0x0B, {0x40}, 1, 0},
  {0x30, {0x0D}, 1, 0}, {0x0D, {0x04}, 1, 0}, {0x10, {0x0C}, 1, 0},
  {0x11, {0x0C}, 1, 0}, {0x12, {0x0C}, 1, 0}, {0x13, {0x0C}, 1, 0},
  {0x30, {0x00}, 1, 0}, {0x11, {}, 0, 120}, {0x29, {}, 0, 20},
};

inline bool panelBoardPinReserved(uint8_t p) {
  return p <= 1 ||                           // 32 kHz crystal
         (p >= 4 && p <= 8) ||               // panel supplies, C6, I2C
         (p >= 11 && p <= 27) ||             // RS485, TE, C6 SDIO, touch, LCD, USB, mic
         (p >= 30 && p <= 45) ||             // WS2812, amplifier, straps, UART0, microSD
         p >= 54;                            // C6 reset
}

#else
#error "MIPI-DSI board without an entry in panel_fb_boards.h"
#endif

#elif PANEL_IS_ESP_LCD_RGB
// VIEWE UES31S043H800V480C-U: ST7262, no init commands. Pins and timing from the
// vendor BSP (VIEWESMART/Viewe-esp32-components, bsp_ues31s043h800v480c_u 1.0.2);
// the factory firmware runs the same 22 MHz.
#define RGB_PIN_PCLK         40
#define RGB_PIN_HSYNC        44
#define RGB_PIN_VSYNC        45
#define RGB_PIN_DE           43
// B0..B7, G0..G7, R0..R7; the two low bits of each colour are not wired.
static constexpr int8_t RGB_PIN_DATA[24] = {
  -1, -1, 14, 15, 16, 17, 18, 19,
  -1, -1,  8,  9, 10, 11, 12, 13,
  -1, -1,  2,  3,  4,  5,  6,  7,
};
#define RGB_PCLK_HZ          22000000    // ~54 Hz
#define RGB_PCLK_ACTIVE_NEG  1
#define RGB_HSYNC            4
#define RGB_HBP              8
#define RGB_HFP              8
#define RGB_VSYNC            4
#define RGB_VBP              8
#define RGB_VFP              8
#define PANEL_TOUCH_FLIP     0

// Free on the header: 33, 34, 55, 56. GPIO46 drives a buzzer the board is sold
// without. Everything else is wired on the board.
inline bool panelBoardPinReserved(uint8_t p) {
  return !(p == 33 || p == 34 || p == 46 || p == 55 || p == 56);
}

#endif  // PANEL_IS_MIPI_DSI
#endif  // PANEL_FB_BOARDS_H
