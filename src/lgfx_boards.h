#ifndef LGFX_BOARDS_H
#define LGFX_BOARDS_H

// =============================================================================
//  LovyanGFX board-specific configurations
// =============================================================================
//
// One board variant compiles per build, selected by the BOARD_IS_* / DISPLAY_*
// flags set in platformio.ini / boards/*.ini. Each variant defines an LGFX
// device class plus a single file-scope `_tft_instance` (CYD uses a union +
// reference so the V2/Classic panel can be chosen at runtime in initDisplay()).
// The SenseCAP block also defines its PCA9535 IO-expander pin macros, which
// initDisplay() uses for the reset sequence.
//
// NOTE: this header intentionally defines file-scope `static` objects and is
// meant to be included exactly once, by display_ui.cpp. Do not include it
// elsewhere or each translation unit gets its own panel instance.

#include <LovyanGFX.hpp>

#if defined(BOARD_IS_DIY)
// --- Generic DIY SPI display (issue #153/#151) -------------------------------
// Pins/driver/geometry come from -D flags, resolved + validated in
// diy_display_config.h (pulled in via config.h, re-included here for clarity;
// #pragma once makes it a no-op the second time). This branch is FIRST in the
// chain so a DIY env that also sets BOARD_IS_C3 (to keep the C3 WiFi/Improv
// fixes) still gets the DIY panel class - specialized-first, same convention as
// BOARD_IS_C3_ROUND preceding BOARD_IS_C3.
#include "config.h"
#if   defined(DIY_PANEL_GC9A01)
  using DiyPanel = lgfx::Panel_GC9A01;
#elif defined(DIY_PANEL_ST7789)
  using DiyPanel = lgfx::Panel_ST7789;
#elif defined(DIY_PANEL_ILI9341)
  using DiyPanel = lgfx::Panel_ILI9341;
#elif defined(DIY_PANEL_ST7796)
  using DiyPanel = lgfx::Panel_ST7796;
#endif

class LGFX_DIY : public lgfx::LGFX_Device {
  DiyPanel      _panel;
  lgfx::Bus_SPI _bus;
public:
  LGFX_DIY() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = DIY_SPI_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = DIY_FREQ_WRITE;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = DIY_PIN_SCLK;
      cfg.pin_mosi   = DIY_PIN_MOSI;
      cfg.pin_miso   = DIY_PIN_MISO;
      cfg.pin_dc     = DIY_PIN_DC;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = DIY_PIN_CS;
      cfg.pin_rst  = DIY_PIN_RST;
      cfg.pin_busy = -1;
      cfg.memory_width  = DIY_MEM_W;
      cfg.memory_height = DIY_MEM_H;
      cfg.panel_width   = DIY_PANEL_W;
      cfg.panel_height  = DIY_PANEL_H;
      cfg.offset_x      = DIY_OFFSET_X;
      cfg.offset_y      = DIY_OFFSET_Y;
      cfg.offset_rotation = DIY_OFFSET_ROTATION;
      cfg.invert        = DIY_INVERT;
      cfg.rgb_order     = DIY_RGB_ORDER;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_DIY _tft_instance;

#elif defined(BOARD_IS_S3_ZERO)
// --- Waveshare ESP32-S3-Zero + external ST7789 240x240 -----------------------
class LGFX_S3Zero : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_S3Zero() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 12;
      cfg.pin_mosi   = 11;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 9;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 10;
      cfg.pin_rst  = 8;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;   // ST7789 chip GRAM is 240x320
#if defined(BOARD_PANEL_320)
      cfg.panel_width   = 240;
      cfg.panel_height  = 320;   // 2.0" 240x320 modules (e.g. GMT020-02-8P)
#else
      cfg.panel_width   = 240;
      cfg.panel_height  = 240;   // default 1.3"/1.54" 240x240 modules
#endif
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_S3Zero _tft_instance;

#elif defined(BOARD_IS_S3_ROUND)
// --- ESP32-S3 Super Mini + GC9A01 1.28" round 240x240 ------------------------
// Bare 7-pin SPI module, same wiring as the ST7789 S3 map (SCL=12, SDA=11,
// DC=9, CS=10, RES=8). GC9A01 GRAM is a full 240x240 square; the corners are
// simply not visible, so overdraw outside the inscribed circle is harmless.
class LGFX_S3_ROUND : public lgfx::LGFX_Device {
  lgfx::Panel_GC9A01  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_S3_ROUND() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 12;
      cfg.pin_mosi   = 11;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 9;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 10;
      cfg.pin_rst  = 8;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 240;
      cfg.panel_width   = 240;
      cfg.panel_height  = 240;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      cfg.invert        = true;   // GC9A01 modules ship color-inverted
      cfg.rgb_order     = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_S3_ROUND _tft_instance;

#elif defined(BOARD_IS_S3)
// --- ESP32-S3 Super Mini + ST7789 240x240 ------------------------------------
class LGFX_S3 : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_S3() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 12;
      cfg.pin_mosi   = 11;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 9;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 10;
      cfg.pin_rst  = 8;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;   // ST7789 chip GRAM is 240x320; visible rows 0-239
      cfg.panel_width   = 240;
      cfg.panel_height  = 240;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_S3 _tft_instance;

#elif defined(DISPLAY_CYD)
// --- ESP32-2432S028 (CYD) + ILI9341 240x320 ---------------------------------
// Two hardware variants exist:
//   - V2 (default): Panel_ILI9341_2 + color inversion — matches the TFT_eSPI
//     ILI9341_2_DRIVER + TFT_INVERSION_ON used on `main`.
//   - Classic: plain Panel_ILI9341, no color inversion — for units that show
//     mirrored/rotated image on V2.
// Selected at runtime from DisplaySettings.cydPanelClassic (persisted in
// Preferences).
template <class PanelT, bool InvertColors, uint8_t RotationOffset>
class LGFX_CYD_Impl : public lgfx::LGFX_Device {
  PanelT          _panel;
  lgfx::Bus_SPI   _bus;
#if defined(BOARD_IS_CYD_2432S024)
  lgfx::Touch_XPT2046 _touch;
#endif
public:
  LGFX_CYD_Impl() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = VSPI_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 27000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 14;
      cfg.pin_mosi   = 13;
#if defined(BOARD_IS_CYD_2432S024)
      cfg.pin_miso   = 12;  // shared with the XPT2046 DOUT
#else
      cfg.pin_miso   = -1;
#endif
      cfg.pin_dc     = 2;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs    = 15;
#if defined(BOARD_IS_CYD_2432S024)
      cfg.pin_rst   = -1;   // GPIO12 is the bus MISO here
#else
      cfg.pin_rst   = 12;
#endif
      cfg.pin_busy  = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;
      cfg.panel_width   = 240;
      cfg.panel_height  = 320;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.offset_rotation = RotationOffset;
#if defined(BOARD_IS_CYD_2432S024)
      cfg.invert        = false;  // S024 panel is native INVOFF (#186)
#else
      cfg.invert        = InvertColors;
#endif
      cfg.rgb_order     = false;
      cfg.readable      = false;
      _panel.config(cfg);
    }
#if defined(BOARD_IS_CYD_2432S024)
    // #186: XPT2046 sits on the LCD bus (2432S024 layout), not the stock CYD
    // soft-SPI pins. Explicit pins: VSPI is default_spi_host, and -1 there makes
    // LovyanGFX re-begin SPI on 18/19/23 and steal the panel's pins.
    {
      auto cfg = _touch.config();
      cfg.spi_host   = VSPI_HOST;
      cfg.pin_sclk   = 14;
      cfg.pin_mosi   = 13;
      cfg.pin_miso   = 12;
      cfg.pin_cs     = TOUCH_CS;
      cfg.pin_int    = -1;  // IRQ pin unconfirmed (21 measured, 36 on the S024 spec) - poll instead
      cfg.bus_shared = true;
      cfg.freq       = 2500000;
      cfg.x_min = 300; cfg.x_max = 3600;
      cfg.y_min = 300; cfg.y_max = 3600;
      _touch.config(cfg);
      _panel.setTouch(&_touch);
    }
#endif
    setPanel(&_panel);
  }
};
using LGFX_CYD_V2      = LGFX_CYD_Impl<lgfx::Panel_ILI9341_2, true,  6>;
using LGFX_CYD_Classic = LGFX_CYD_Impl<lgfx::Panel_ILI9341,   false, 2>;
// One of these is placement-new'd into _tft_storage in initDisplay() based on
// dispSettings.cydPanelClassic. Alignment covers both; size covers the larger.
union LGFX_CYD_Storage {
  LGFX_CYD_V2      v2;
  LGFX_CYD_Classic classic;
  LGFX_CYD_Storage() : v2() {}   // default-construct V2 for static-init safety
  ~LGFX_CYD_Storage() {}
};
static LGFX_CYD_Storage   _tft_storage;
// _tft_instance is a reference to the base LGFX_Device for the currently
// constructed variant. Defaults to V2; rebound via placement-new in
// initDisplay() if the user selected Classic.
static lgfx::LGFX_Device& _tft_instance = _tft_storage.v2;

#elif defined(BOARD_IS_TZT_2432)
// --- TZT L1435-2.4 (ESP32 + ST7789V 240x320) -------------------------------
// Same SPI/CS/DC pinout as CYD, but ST7789V driver. Backlight is on GPIO27
// (set via BACKLIGHT_PIN). RST is not wired on the typical TZT variant - if a
// future user reports init failure we may need to switch pin_rst to 12.
class LGFX_TZT_2432 : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_TZT_2432() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = VSPI_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 27000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 14;
      cfg.pin_mosi   = 13;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 2;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs    = 15;
      cfg.pin_rst   = -1;
      cfg.pin_busy  = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;
      cfg.panel_width   = 240;
      cfg.panel_height  = 320;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.offset_rotation = 0;
      cfg.invert        = true;
      cfg.rgb_order     = false;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_TZT_2432 _tft_instance;

#elif defined(BOARD_IS_WS200)
// --- Waveshare ESP32-S3-Touch-LCD-2 (2.0" ST7789 240x320) --------------------
class LGFX_WS200 : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_WS200() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 80000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 39;
      cfg.pin_mosi   = 38;
      cfg.pin_miso   = 40;
      cfg.pin_dc     = 42;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 45;
      cfg.pin_rst  = -1;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;
      cfg.panel_width   = 240;
      cfg.panel_height  = 320;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_WS200 _tft_instance;

#elif defined(BOARD_IS_WS280)
// --- Waveshare ESP32-S3-Touch-LCD-2.8 (2.8" ST7789 240x320) -----------------
// Community / untested. Pins from Waveshare wiki "Internal Hardware Connection".
// LCD signals are direct ESP32-S3 GPIOs (no IO expander), separate from main I2C.
class LGFX_WS280 : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_WS280() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 80000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 40;
      cfg.pin_mosi   = 45;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 41;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 42;
      cfg.pin_rst  = 39;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;
      cfg.panel_width   = 240;
      cfg.panel_height  = 320;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_WS280 _tft_instance;

#elif defined(BOARD_IS_WS154)
// --- Waveshare ESP32-S3-Touch-LCD-1.54 (1.54" ST7789 240x240) ---------------
class LGFX_WS154 : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_WS154() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 80000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 38;
      cfg.pin_mosi   = 39;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 45;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 21;
      cfg.pin_rst  = 40;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;   // ST7789 chip GRAM is 240x320; visible rows 0-239
      cfg.panel_width   = 240;
      cfg.panel_height  = 240;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_WS154 _tft_instance;

#elif defined(BOARD_IS_WS350)
// --- Waveshare ESP32-S3-Touch-LCD-3.5 (3.5" ST7796 320x480 IPS) -------------
// ST7796 over plain 4-wire SPI -> native LovyanGFX Panel_ST7796 (no Arduino_GFX
// wrapper, unlike jc3248w535's AXS15231B QSPI). Two board quirks:
//   - LCD reset is NOT on a GPIO; it hangs off the TCA9554 I2C IO expander
//     (P1). So pin_rst = -1 here, and initDisplay() pulses the expander before
//     init() (see the BOARD_IS_WS350 block there).
//   - CS is hardwired on the board (the Waveshare demo uses LCD_CS = -1), so
//     pin_cs = -1.
// invert = true: the panel is IPS and the demo inits ST7796 with IPS=true,
// which sends INVON (0x21). LovyanGFX sends the same when cfg.invert is set.
// (UNTESTED on hardware - flip if colors come out inverted.)
class LGFX_WS350 : public lgfx::LGFX_Device {
  lgfx::Panel_ST7796  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_WS350() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;   // conservative; demo drives ST7796 at SPI default
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 5;
      cfg.pin_mosi   = 1;
      cfg.pin_miso   = 2;
      cfg.pin_dc     = 3;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = -1;   // hardwired on-board (demo uses LCD_CS=-1)
      cfg.pin_rst  = -1;   // reset is on the TCA9554 expander - see initDisplay()
      cfg.pin_busy = -1;
      cfg.memory_width  = 320;
      cfg.memory_height = 480;
      cfg.panel_width   = 320;
      cfg.panel_height  = 480;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      cfg.invert        = true;   // IPS panel (demo: ST7796 IPS=true -> INVON)
      cfg.rgb_order     = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_WS350 _tft_instance;

#elif defined(BOARD_IS_SC05X)
// --- Panlee / Smartpanle SC05_X (ZX2D80CE02S, 2.8" ST7789 240x320) ---------
// Vendor model mapping:
//   SC05_X / ZX2D80CE02S / WT32S3-28S PRO
// This is a 240x320 ST7789 panel on an 8-bit 8080 bus. Do not confuse it with
// the 3.5" WT32-SC01 Plus (ZX3D50CE08S), which is 320x480 ST7796 and uses a
// completely different pin map.
class Panel_SC05X_ST7789 : public lgfx::Panel_ST7789 {
protected:
  const uint8_t* getInitCommands(uint8_t listno) const override {
    static constexpr uint8_t list0[] = {
      0x11, 0 + CMD_INIT_DELAY, 120,    // Exit sleep mode
      0x36, 1, 0x00,
      0x3A, 1, 0x05,
      0xB2, 5, 0x0C, 0x0C, 0x00, 0x33, 0x33,
      0xB7, 1, 0x46,
      0xBB, 1, 0x1B,
      0xC0, 1, 0x2C,
      0xC2, 1, 0x01,
      0xC3, 1, 0x0F,
      0xC4, 1, 0x20,
      0xC6, 1, 0x0F,
      0xD0, 2, 0xA4, 0xA1,
      0xD6, 1, 0xA1,
      0xE0, 14, 0xF0, 0x00, 0x06, 0x04, 0x05, 0x05, 0x31, 0x44, 0x48, 0x36, 0x12, 0x12, 0x2B, 0x34,
      0xE1, 14, 0xF0, 0x0B, 0x0F, 0x0F, 0x0D, 0x26, 0x31, 0x43, 0x47, 0x38, 0x14, 0x14, 0x2C, 0x32,
      0x21, 0,
      0x29, 0,
      0x2C, 0,
      0xFF, 0xFF,
    };

    return listno == 0 ? list0 : nullptr;
  }
};

class LGFX_SC05X : public lgfx::LGFX_Device {
  Panel_SC05X_ST7789 _panel;
  lgfx::Bus_Parallel8 _bus;
public:
  LGFX_SC05X() {
    {
      auto cfg = _bus.config();
      cfg.port       = 0;          // LCD_CAM (only 0 on ESP32-S3)
      cfg.freq_write = 20000000;   // vendor PanelLan config uses 20 MHz
      cfg.pin_wr     = 17;         // LCD_WR
      cfg.pin_rd     = -1;
      cfg.pin_rs     = 18;         // LCD_RS (D/C)
      cfg.pin_d0     = 16;
      cfg.pin_d1     = 40;
      cfg.pin_d2     = 15;
      cfg.pin_d3     = 7;
      cfg.pin_d4     = 41;
      cfg.pin_d5     = 42;
      cfg.pin_d6     = 2;
      cfg.pin_d7     = 1;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = -1;
      cfg.pin_rst  = 3;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;
      cfg.panel_width   = 240;
      cfg.panel_height  = 320;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.offset_rotation = 2;
      cfg.dummy_read_pixel = 8;
      cfg.dummy_read_bits  = 1;
      cfg.readable      = false;
      cfg.invert        = true;
      cfg.rgb_order     = true;
      cfg.dlen_16bit    = false;
      cfg.bus_shared    = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_SC05X _tft_instance;

#elif defined(BOARD_IS_SC01PLUS)
// --- Panlee WT32-SC01 Plus (3.5" ST7796 320x480 IPS, 8-bit 8080 parallel) -----
// First parallel-bus board in the tree: ST7796 over lgfx::Bus_Parallel8 (ESP32-S3
// LCD_CAM). Pin map is dual-source confirmed - sukesh-ak's LovyanGFX config and
// the official Panlee "WT32-SC01 PLUS" datasheet (Tab.5 LCD Interface) agree on
// every pin. Two notes vs ws_lcd_350:
//   - LCD reset is a real GPIO (4, multiplexed with touch reset), so pin_rst = 4
//     and NO initDisplay() reset block is needed (ws_lcd_350 pulses a TCA9554).
//   - CS is hardwired on the board (the datasheet exposes no LCD_CS), so pin_cs = -1.
// invert = true: ST7796 IPS, same assumption as ws_lcd_350 (UNTESTED on hardware -
// flip if colors come out inverted). freq_write is 20MHz: some panels latch nothing
// at 40MHz (#214).
class LGFX_SC01PLUS : public lgfx::LGFX_Device {
  lgfx::Panel_ST7796   _panel;
  lgfx::Bus_Parallel8  _bus;
public:
  LGFX_SC01PLUS() {
    {
      auto cfg = _bus.config();
      cfg.port       = 0;          // LCD_CAM (only 0 on ESP32-S3)
      cfg.freq_write = 20000000;   // 40MHz blanks some panels (#214)
      cfg.pin_wr     = 47;         // LCD_WR
      cfg.pin_rd     = -1;
      cfg.pin_rs     = 0;          // LCD_RS (D/C)
      cfg.pin_d0     = 9;
      cfg.pin_d1     = 46;
      cfg.pin_d2     = 3;
      cfg.pin_d3     = 8;
      cfg.pin_d4     = 18;
      cfg.pin_d5     = 17;
      cfg.pin_d6     = 16;
      cfg.pin_d7     = 15;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = -1;   // hardwired on-board (no LCD_CS in datasheet)
      cfg.pin_rst  = 4;    // LCD_RESET (multiplexed with touch reset)
      cfg.pin_busy = -1;
      cfg.memory_width  = 320;
      cfg.memory_height = 480;
      cfg.panel_width   = 320;
      cfg.panel_height  = 480;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      cfg.invert        = true;   // IPS panel (UNTESTED - flip if inverted)
      cfg.rgb_order     = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_SC01PLUS _tft_instance;

#elif defined(BOARD_IS_JC3248W535)
// --- Guition JC3248W535 + AXS15231B 320x480 ---------------------------------
// Panel_AXS15231B_AGFX wraps moononournation/Arduino_GFX's Arduino_AXS15231B
// driver inside a LovyanGFX Panel_Device subclass. Mainline LovyanGFX has
// neither an AXS15231B panel class nor a QSPI bus, and a hand-rolled custom
// driver didn't produce correct pixels on this hardware. Arduino_GFX does —
// this wrapper lets the whole codebase keep calling the LovyanGFX API on
// `tft` while the physical QSPI traffic is handled by Arduino_GFX.
// Backlight is a simple GPIO-high (LEDC PWM not required for on/off).
#include "lgfx_panel_axs15231b_agfx.hpp"
class LGFX_JC3248W535 : public lgfx::LGFX_Device {
  lgfx::Panel_AXS15231B_AGFX _panel;
public:
  LGFX_JC3248W535() {
    // Panel_AXS15231B_AGFX owns the Arduino_GFX bus+panel internally. Pins
    // are hard-coded in its constructor to the verified JC3248W535 map
    // (CS=45, SCK=47, D0=21, D1=48, D2=40, D3=39) since Arduino_GFX's
    // databus class hard-codes them at construction anyway.
    setPanel(&_panel);
  }
  lgfx::Panel_AXS15231B_AGFX* framePanel() { return &_panel; }
};
static LGFX_JC3248W535 _tft_instance;
#elif defined(BOARD_IS_AMOLED175) || defined(BOARD_IS_M5_STOPWATCH) || \
    defined(BOARD_IS_VIEWE_KNOB150)
// --- CO5300 466x466 round AMOLED over QSPI -----------------------------------
// Used by Waveshare ESP32-S3-Touch-AMOLED-1.75 (BOARD_IS_AMOLED175) and
// M5Stack StopWatch SKU C152 (BOARD_IS_M5_STOPWATCH).
//
// Drawing never reaches this panel directly. Panel_AMOLED drops any draw with an
// odd x or odd width, and LovyanGFX's own AMOLED framebuffer rounds its row
// stride up to 468 px while flushing with a 466 px stride (sheared image). So
// display_ui renders into a 466x466 PSRAM sprite (PANEL_CO5300_FRAME_SPRITE) and
// pushFrame() streams it here at rotation 0. Rotation is applied to the sprite.
//
// The VIEWE UEDX46460015-MD50E (1.5" with a knob) carries the same panel type on
// other pins, with its own init list.
#include <lgfx/v1/panel/Panel_CO5300.hpp>

class Panel_CO5300_466 : public lgfx::Panel_CO5300 {
public:
  Panel_CO5300_466() {
    _cfg.memory_width  = _cfg.panel_width  = 466;
    _cfg.memory_height = _cfg.panel_height = 466;
  }

  const uint8_t* getInitCommands(uint8_t listno) const override {
#if defined(BOARD_IS_M5_STOPWATCH)
    // Init sequence from M5Stack M5GFX Panel_StopWatch (explicit RGB565 0x3A=0x55)
    static constexpr uint8_t list0[] = {
      0x11, 0 + CMD_INIT_DELAY, 150,         // sleep out
      0xC4, 1, 0x80,                         // QSPI mode
      0x3A, 1, 0x55,                         // RGB565
      0x35, 1, 0x80,                         // TE on
      0x44, 2, 0x01, 0xD2,                   // Tear Effect Line = 466
      0x53, 1, 0x20,
      0x20, 0,                               // INVOFF
      0x36, 1, 0x00,                         // MADCTL
      0x51, 1, 0xC8,                         // brightness (setBacklight takes over)
      0x29, 0 + CMD_INIT_DELAY, 20,          // display on
      0xFF, 0xFF
    };
#else
    static constexpr uint8_t list0[] = {
      // LovyanGFX waits 64 ms after the reset, VIEWE 150. On their board anything
      // sent earlier is dropped, 0xC4 included, and the screen stays black.
      0x00, 0 | CMD_INIT_DELAY, 100,         // NOP
#if defined(BOARD_IS_AMOLED175)
      0xFE, 1, 0x20,                         // page 0x20: Waveshare panel tuning
      0x19, 1, 0x10,
      0x1C, 1, 0xA0,
#endif
      0xFE, 1, 0x00,                         // page 0
      0xC4, 1, 0x80,                         // QSPI mode
      0x3A, 1, 0x55,                         // RGB565
#if defined(BOARD_IS_AMOLED175)
      0x35, 1, 0x00,                         // TE on
      0x53, 1, 0x20,
      0x51, 1, 0xC8,                         // brightness (setBacklight takes over)
      0x63, 1, 0xFF,
#else                                        // the VIEWE list waits 10 ms after each
      0x35, 1 | CMD_INIT_DELAY, 0x00, 10,
      0x53, 1 | CMD_INIT_DELAY, 0x20, 10,
      0x51, 1 | CMD_INIT_DELAY, 0xC8, 10,
      0x63, 1 | CMD_INIT_DELAY, 0xFF, 10,
#endif
      0x2A, 4, 0x00, 0x06, 0x01, 0xD7,       // CASET 6..471
      0x2B, 4 | CMD_INIT_DELAY, 0x00, 0x00, 0x01, 0xD1, 120,  // RASET 0..465
      0x11, CMD_INIT_DELAY, 255,             // sleep out, 500 ms
      0x29, CMD_INIT_DELAY, 20,              // display on
      0xFF, 0xFF
    };
#endif
    return (listno == 0) ? list0 : nullptr;
  }

  // Stream a full native-orientation frame (RGB565 as LovyanGFX stores it,
  // stride == panel width). Rows are staged through internal DMA buffers
  // because the source lives in PSRAM - same scheme as
  // Panel_AMOLED_Framebuffer::display(), with the correct stride.
  bool pushFrame(const uint8_t* src) {
    static constexpr uint32_t ROWS = 4;
    const uint32_t w = _cfg.panel_width, h = _cfg.panel_height;
    const size_t rowBytes = w * 2;
    uint8_t* buf[2] = { _bus->getDMABuffer(rowBytes * ROWS),
                        _bus->getDMABuffer(rowBytes * ROWS) };
    if (!buf[0] || !buf[1]) return false;   // DMA heap starved: retry next tick

    beginTransaction();
    setWindow(0, 0, w - 1, h - 1);
    start_qspi();
    uint32_t y = 0;
    for (int i = 0; y < h; ++i) {
      const uint32_t n = (h - y) < ROWS ? (h - y) : ROWS;
      uint8_t* lb = buf[i & 1];
      memcpy(lb, src + y * rowBytes, n * rowBytes);
      _bus->writeBytes(lb, n * rowBytes, false, true);
      y += n;
    }
    endTransaction();
    return true;
  }
};

#if !defined(BOARD_IS_VIEWE_KNOB150)
class LGFX_AMOLED175 : public lgfx::LGFX_Device {
  Panel_CO5300_466 _panel;
  lgfx::Bus_SPI    _bus;
public:
  LGFX_AMOLED175() {
    {
      auto cfg = _bus.config();
      cfg.spi_host    = SPI2_HOST;
      cfg.spi_mode    = 0;
      cfg.freq_write  = 40000000;
#if defined(BOARD_IS_M5_STOPWATCH)
      cfg.freq_read   = 1000000;
      cfg.pin_sclk    = 40;
      cfg.pin_io0     = 41;
      cfg.pin_io1     = 42;
      cfg.pin_io2     = 46;
      cfg.pin_io3     = 45;
#else
      cfg.freq_read   = 16000000;
      cfg.pin_sclk    = 38;
      cfg.pin_io0     = 4;
      cfg.pin_io1     = 5;
      cfg.pin_io2     = 6;
      cfg.pin_io3     = 7;
#endif
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
#if defined(BOARD_IS_M5_STOPWATCH)
      cfg.pin_cs       = 39;
      cfg.pin_rst      = -1;   // reset via M5IOE1 IO5 in initDisplay()
#else
      cfg.pin_cs       = 12;
      cfg.pin_rst      = 39;
#endif
      cfg.panel_width  = 466;
      cfg.panel_height = 466;
      cfg.memory_width  = 466;
      cfg.memory_height = 466;
      cfg.offset_x     = 6;   // column gap; Panel_AMOLED adds it in setWindow()
      cfg.offset_y     = 0;
      cfg.readable     = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
  bool pushFrame(const void* src) {
    return _panel.pushFrame(static_cast<const uint8_t*>(src));
  }
};
static LGFX_AMOLED175 _tft_instance;
#else
class LGFX_VIEWE_KNOB150 : public lgfx::LGFX_Device {
  Panel_CO5300_466 _panel;
  lgfx::Bus_SPI    _bus;
protected:
  bool init_impl(bool use_reset, bool use_clear) override {
    lgfx::gpio_hi(17);        // panel supply
    lgfx::pinMode(17, lgfx::pin_mode_t::output);
    return lgfx::LGFX_Device::init_impl(use_reset, use_clear);
  }
public:
  LGFX_VIEWE_KNOB150() {
    {
      auto cfg = _bus.config();
      cfg.spi_host    = SPI2_HOST;
      cfg.spi_mode    = 0;
      cfg.freq_write  = 40000000;
      cfg.freq_read   = 16000000;
      cfg.pin_sclk    = 10;
      cfg.pin_io0     = 13;
      cfg.pin_io1     = 11;
      cfg.pin_io2     = 14;
      cfg.pin_io3     = 9;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs       = 12;
      cfg.pin_rst      = 8;
      cfg.panel_width  = 466;
      cfg.panel_height = 466;
      cfg.memory_width  = 466;
      cfg.memory_height = 466;
      cfg.offset_x     = 6;   // column gap, as in the vendor's CASET
      cfg.offset_y     = 0;
      cfg.readable     = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
  bool pushFrame(const void* src) {
    return _panel.pushFrame(static_cast<const uint8_t*>(src));
  }
};
static LGFX_VIEWE_KNOB150 _tft_instance;
#endif
#elif defined(BOARD_IS_ES3C35P)
// --- LCDwiki ES3C35P + ST77922 320x480 QSPI ----------------------------------
// Panel_ST77922_QSPI owns its SPI device (registers on 1 line, pixels on 4 - a
// combination no stock LovyanGFX / Arduino_GFX bus can produce). Pins are fixed
// inside the panel class: CS=10 SCLK=12 D0=11 D1=13 D2=14 D3=9.
// Same frame-sprite contract as the JC3248W535 block above.
#include "lgfx_panel_st77922_qspi.hpp"
class LGFX_ES3C35P : public lgfx::LGFX_Device {
  lgfx::Panel_ST77922_QSPI _panel;
public:
  LGFX_ES3C35P() { setPanel(&_panel); }
  lgfx::Panel_ST77922_QSPI* framePanel() { return &_panel; }
};
static LGFX_ES3C35P _tft_instance;
#elif defined(BOARD_IS_C3_ROUND)
// --- ESP32-C3 Super Mini + GC9A01 1.28" round 240x240 ------------------------
// Bare 7-pin SPI module, same wiring as the ST7789 C3 map (SCL=21, SDA=20,
// DC=7, CS=6, RES=10). GC9A01 GRAM is a full 240x240 square; the corners are
// simply not visible, so overdraw outside the inscribed circle is harmless.
class LGFX_C3_ROUND : public lgfx::LGFX_Device {
  lgfx::Panel_GC9A01  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_C3_ROUND() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 21;
      cfg.pin_mosi   = 20;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 7;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 6;
      cfg.pin_rst  = 10;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 240;
      cfg.panel_width   = 240;
      cfg.panel_height  = 240;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      cfg.invert        = true;   // GC9A01 modules ship color-inverted
      cfg.rgb_order     = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_C3_ROUND _tft_instance;

#elif defined(BOARD_IS_C3)
// --- ESP32-C3 Super Mini + ST7789 240x240 ------------------------------------
class LGFX_C3 : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789  _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_C3() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 21;
      cfg.pin_mosi   = 20;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 7;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 6;
      cfg.pin_rst  = 10;
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;   // ST7789 chip GRAM is 240x320; visible rows 0-239
      cfg.panel_width   = 240;
      cfg.panel_height  = 240;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_C3 _tft_instance;

#elif defined(BOARD_IS_SENSECAP)
// --- SenseCAP Indicator (ESP32-S3 + ST7701S 480x480 RGB) ---------------------
//
// Hardware:
//   ST7701S 480x480 RGB TFT with SPI init commands
//   PCA9535PW I2C IO expander (addr 0x20) for display CS/RST and touch INT/RST
//   FT5X06 capacitive touch (I2C addr 0x48)
//   Backlight PWM on GPIO45
//
// The display init sequence:
//   1. Initialize I2C bus and PCA9535PW IO expander
//   2. Toggle display reset via IO expander pin 5
//   3. Pull display CS low via IO expander pin 4
//   4. Send ST7701S init commands via SPI (3-wire: CLK=41, MOSI=48)
//   5. Release display CS (high) via IO expander pin 4
//   6. Switch to LCD_CAM RGB parallel mode for pixel data

#include <lgfx/v1/platforms/esp32s3/Panel_RGB.hpp>
#include <lgfx/v1/platforms/esp32s3/Bus_RGB.hpp>

// PCA9535PW I2C IO expander definitions
#define PCA9535_I2C_SDA   39
#define PCA9535_I2C_SCL   40
#define PCA9535_ADDR       0x20
#define PCA9535_PIN_DISP_CS  4   // Display chip select (active LOW)
#define PCA9535_PIN_DISP_RST  5   // Display reset (active LOW)
#define PCA9535_PIN_TOUCH_RST 7 // Touch reset (active LOW)
// IO_EXPANDER flag for LovyanGFX: upper bits of I2C expander GPIO pin
// (pin | 0x40) tells LovyanGFX to use I2C expander for that GPIO
#define IO_EXPANDER 0x40

// Custom panel class for SenseCAP Indicator ST7701S.
// Uses default Panel_ST7701 init commands (0x3A=0x60 RGB666, 0x21 IPS inversion).
// The default LovyanGFX Panel_ST7701 init matches Meshtastic's working config.
// RGB666 (0x60) is correct even with 16-bit bus — the ST7701S maps the 16 data
// lines to its internal 18-bit RGB channels correctly when set to RGB666 mode.
// Using RGB565 (0x50) caused R↔G channel swap because the bit packing differs.
class Panel_ST7701_SenseCAP : public lgfx::Panel_ST7701 {
  // No getInitCommands override — use default Panel_ST7701 init sequence:
  // - 0x3A=0x60 (RGB666 pixel format)
  // - 0x21 (IPS inversion on)
  // - All voltage/gamma registers from default list0
};

class LGFX_SenseCAP : public lgfx::LGFX_Device {
  Panel_ST7701_SenseCAP _panel;
  lgfx::Bus_RGB          _bus;
public:
  LGFX_SenseCAP() {
    // --- Panel config (480x480 ST7701S) ---
    {
      auto cfg = _panel.config();
      cfg.memory_width  = 480;   // Match Meshtastic working config (ST7701S internal column count for 480px panel)
      cfg.memory_height = 480;
      cfg.panel_width   = 480;
      cfg.panel_height  = 480;
      cfg.offset_x    = 0;
      cfg.offset_y  = 0;
      cfg.offset_rotation = 2;  // Panel is mounted 180° rotated — apply 180° offset so rotation 0 = upright
      cfg.invert     = false;  // Default Panel_ST7701 list0 already sends 0x21 (IPS inversion on). Setting this true would send 0x21 AGAIN toggling inversion OFF.
      cfg.pin_rst    = -1;      // RST is via PCA9535PW — managed in initDisplay()
      _panel.config(cfg);
    }
    // --- SPI init pins for ST7701S command interface ---
    // Commands are sent via 3-wire SPI (9-bit) before the RGB data bus starts.
    // CS is routed through the PCA9535PW IO expander (pin 4), so we tell
    // LovyanGFX to use GPIO 4 | IO_EXPANDER (0x44) as the CS pin — this is
    // how Meshtastic configures it too. LovyanGFX will handle CS toggling.
    {
      auto detail = _panel.config_detail();
      detail.pin_cs    = (4 | IO_EXPANDER);  // CS via PCA9535 pin 4 — mverch67 fork handles IO expander GPIO
      detail.pin_sclk  = 41;                 // SPI clock for init commands
      detail.pin_mosi  = 48;                 // SPI data for init commands
      detail.use_psram = 1;                   // Use PSRAM for framebuffer (per Meshtastic working config)
      _panel.config_detail(detail);
    }
    // --- RGB data bus (via LCD_CAM peripheral) ---
    // Pin mapping from Seeed's official SenseCAP Indicator Arduino tutorial
    // and ESPHome ST7701S component. RGB565 = 16-bit, D0-D15.
    {
      auto bus_cfg = _bus.config();
      bus_cfg.panel = &_panel;  // CRITICAL: Bus_RGB needs panel reference for getWriteDepth()

      // Control signals
      bus_cfg.pin_pclk    = 21;
      bus_cfg.pin_vsync   = 17;
      bus_cfg.pin_hsync   = 16;
      bus_cfg.pin_henable = 18;  // DE (Data Enable)

      // RGB565 data pins — matched to Meshtastic 2.7.15 working config
      // R0-R4 = GPIOs 4,3,2,1,0 (d11-d15), G0-G5 = GPIOs 10,9,8,7,6,5 (d5-d10)
      // B0-B4 = GPIOs 15,14,13,12,11 (d0-d4)
      bus_cfg.pin_d0  = 15;  // B0
      bus_cfg.pin_d1  = 14;  // B1
      bus_cfg.pin_d2  = 13;  // B2
      bus_cfg.pin_d3  = 12;  // B3
      bus_cfg.pin_d4  = 11;  // B4
      bus_cfg.pin_d5  = 10;  // G0
      bus_cfg.pin_d6  =  9;  // G1
      bus_cfg.pin_d7  =  8;  // G2
      bus_cfg.pin_d8  =  7;  // G3
      bus_cfg.pin_d9  =  6;  // G4
      bus_cfg.pin_d10 =  5;  // G5
      bus_cfg.pin_d11 =  4;  // R0
      bus_cfg.pin_d12 =  3;  // R1
      bus_cfg.pin_d13 =  2;  // R2
      bus_cfg.pin_d14 =  1;  // R3
      bus_cfg.pin_d15 =  0;  // R4

      // Pixel clock frequency — 6 MHz per Meshtastic working config
      bus_cfg.freq_write = 6000000;

      // Timing — matched to Meshtastic 2.7.15 working config
      bus_cfg.hsync_polarity    = 0;   // Active high (per Meshtastic)
      bus_cfg.hsync_front_porch = 10;
      bus_cfg.hsync_pulse_width = 8;
      bus_cfg.hsync_back_porch  = 50;
      bus_cfg.vsync_polarity    = 0;   // Active high (per Meshtastic)
      bus_cfg.vsync_front_porch = 10;
      bus_cfg.vsync_pulse_width = 8;
      bus_cfg.vsync_back_porch  = 20;
      bus_cfg.pclk_active_neg   = 0;   // PCLK active high (per Meshtastic)
      bus_cfg.de_idle_high      = 1;   // DE idle high (per Meshtastic)
      bus_cfg.pclk_idle_high    = 0;   // PCLK idle low (per Meshtastic)

      _bus.config(bus_cfg);
      _panel.setBus(&_bus);
    }
    setPanel(&_panel);
  }
};
static LGFX_SenseCAP _tft_instance;

#elif defined(BOARD_IS_WS28C)
// --- Waveshare ESP32-S3-Touch-LCD-2.8C (ST7701 480x480 round RGB) -----------
// Issue #171. LCD_CAM RGB bus + 3-wire SPI command interface, same shape as
// the SenseCAP block below-but no IO-expander CS trick: pin_cs = -1 and
// initDisplay() holds the expander's CS bit low across tft.init(). That is why
// this board needs neither the mverch67 LovyanGFX fork nor a framework fork.
//
// Bring-up order (TCA9554 @0x20 via ioExpander*, see display_ui.cpp):
//   GT911 INT low -> TP RST pulse -> LCD RST pulse -> LCD CS low -> tft.init()
//   -> LCD CS high.

#include <lgfx/v1/platforms/esp32s3/Panel_RGB.hpp>
#include <lgfx/v1/platforms/esp32s3/Bus_RGB.hpp>

#ifndef WS28C_PCLK_HZ
#define WS28C_PCLK_HZ 12000000
#endif

// Vendor init list (Display_ST7701.cpp), re-encoded as a LovyanGFX
// command_list: cmd, len, params... ; 0xFF,0xFF terminates; CMD_INIT_DELAY
// (0x80) OR'd into len adds one trailing millisecond byte.
// Derives from Panel_ST7701_Base, not Panel_ST7701 - we replace the stock list
// rather than extend it. The base has already selected bank 0x10 and sent its
// own 0xC0 (LNSET) / 0xC3 (RGBCTRL) when this list starts, so our 0xC0 wins.
// No 0x21: this panel runs inversion OFF.
class Panel_ST7701_WS28C : public lgfx::Panel_ST7701_Base {
protected:
  const uint8_t* getInitCommands(uint8_t listno) const override {
    static constexpr const uint8_t list0[] = {
      0xFF,  5, 0x77, 0x01, 0x00, 0x00, 0x13,
      0xEF,  1, 0x08,

      // Command2 BK0
      0xFF,  5, 0x77, 0x01, 0x00, 0x00, 0x10,
      0xC0,  2, 0x3B, 0x00,
      0xC1,  2, 0x10, 0x0C,
      0xC2,  2, 0x07, 0x0A,
      0xC7,  1, 0x00,
      0xCC,  1, 0x10,
      0xCD,  1, 0x08,
      // Positive / negative gamma
      0xB0, 16, 0x05, 0x12, 0x98, 0x0E, 0x0F, 0x07, 0x07, 0x09,
                0x09, 0x23, 0x05, 0x52, 0x0F, 0x67, 0x2C, 0x11,
      0xB1, 16, 0x0B, 0x11, 0x97, 0x0C, 0x12, 0x06, 0x06, 0x08,
                0x08, 0x22, 0x03, 0x51, 0x11, 0x66, 0x2B, 0x0F,

      // Command2 BK1 - power / VCOM
      0xFF,  5, 0x77, 0x01, 0x00, 0x00, 0x11,
      0xB0,  1, 0x5D,
      0xB1,  1, 0x3E,
      0xB2,  1, 0x81,
      0xB3,  1, 0x80,
      0xB5,  1, 0x4E,
      0xB7,  1, 0x85,
      0xB8,  1, 0x20,
      0xC1,  1, 0x78,
      0xC2,  1, 0x78,
      0xD0,  1, 0x88,
      // Gate / source timing
      0xE0,  3, 0x00, 0x00, 0x02,
      0xE1, 11, 0x06, 0x30, 0x08, 0x30, 0x05, 0x30, 0x07, 0x30,
                0x00, 0x33, 0x33,
      0xE2, 12, 0x11, 0x11, 0x33, 0x33, 0xF4, 0x00, 0x00, 0x00,
                0xF4, 0x00, 0x00, 0x00,
      0xE3,  4, 0x00, 0x00, 0x11, 0x11,
      0xE4,  2, 0x44, 0x44,
      0xE5, 16, 0x0D, 0xF5, 0x30, 0xF0, 0x0F, 0xF7, 0x30, 0xF0,
                0x09, 0xF1, 0x30, 0xF0, 0x0B, 0xF3, 0x30, 0xF0,
      0xE6,  4, 0x00, 0x00, 0x11, 0x11,
      0xE7,  2, 0x44, 0x44,
      0xE8, 16, 0x0C, 0xF4, 0x30, 0xF0, 0x0E, 0xF6, 0x30, 0xF0,
                0x08, 0xF0, 0x30, 0xF0, 0x0A, 0xF2, 0x30, 0xF0,
      0xE9,  2, 0x36, 0x01,
      0xEB,  7, 0x00, 0x01, 0xE4, 0xE4, 0x44, 0x88, 0x40,
      0xED, 16, 0xFF, 0x10, 0xAF, 0x76, 0x54, 0x2B, 0xCF, 0xFF,
                0xFF, 0xFC, 0xB2, 0x45, 0x67, 0xFA, 0x01, 0xFF,
      0xEF,  6, 0x08, 0x08, 0x08, 0x45, 0x3F, 0x54,

      // Back to user command set
      0xFF,  5, 0x77, 0x01, 0x00, 0x00, 0x00,
      0x11, CMD_INIT_DELAY, 120,   // Sleep Out
      0x3A,  1, 0x66,              // RGB666
      0x36,  1, 0x00,
      0x35,  1, 0x00,
      0x29,  0,                    // Display On
      0xFF, 0xFF,
    };
    switch (listno) {
      case 0:  return list0;
      default: return nullptr;
    }
  }
};

class LGFX_WS28C : public lgfx::LGFX_Device {
  Panel_ST7701_WS28C _panel;
  lgfx::Bus_RGB      _bus;
public:
  LGFX_WS28C() {
    {
      auto cfg = _panel.config();
      cfg.memory_width  = 480;
      cfg.memory_height = 480;
      cfg.panel_width   = 480;
      cfg.panel_height  = 480;
      cfg.offset_x        = 0;
      cfg.offset_y        = 0;
      cfg.offset_rotation = 0;   // tester reports if the UI comes up rotated
      cfg.invert          = false;  // vendor list never sends 0x21
      cfg.pin_rst         = -1;     // reset is expander bit0
      _panel.config(cfg);
    }
    {
      // 3-wire SPI command interface. CS is an expander bit, so LovyanGFX is
      // told there is none and initDisplay() owns the CS window.
      auto detail = _panel.config_detail();
      detail.pin_cs    = -1;
      detail.pin_sclk  = 2;
      detail.pin_mosi  = 1;
      detail.use_psram = 1;
      _panel.config_detail(detail);
    }
    {
      auto bus_cfg = _bus.config();
      bus_cfg.panel = &_panel;

      bus_cfg.pin_hsync   = 38;
      bus_cfg.pin_vsync   = 39;
      bus_cfg.pin_henable = 40;   // DE
      bus_cfg.pin_pclk    = 41;

      bus_cfg.pin_d0  =  5;
      bus_cfg.pin_d1  = 45;
      bus_cfg.pin_d2  = 48;
      bus_cfg.pin_d3  = 47;
      bus_cfg.pin_d4  = 21;
      bus_cfg.pin_d5  = 14;
      bus_cfg.pin_d6  = 13;
      bus_cfg.pin_d7  = 12;
      bus_cfg.pin_d8  = 11;
      bus_cfg.pin_d9  = 10;
      bus_cfg.pin_d10 =  9;
      bus_cfg.pin_d11 = 46;
      bus_cfg.pin_d12 =  3;
      bus_cfg.pin_d13 =  8;
      bus_cfg.pin_d14 = 18;
      bus_cfg.pin_d15 = 17;

      // Vendor runs 30 MHz behind a bounce buffer; Bus_RGB has none.
      bus_cfg.freq_write = WS28C_PCLK_HZ;

      // Vendor timings (Display_ST7701.h).
      bus_cfg.hsync_pulse_width = 8;
      bus_cfg.hsync_back_porch  = 10;
      bus_cfg.hsync_front_porch = 50;
      bus_cfg.vsync_pulse_width = 2;
      bus_cfg.vsync_back_porch  = 18;
      bus_cfg.vsync_front_porch = 8;
      bus_cfg.pclk_active_neg   = 0;
      // Not in the vendor config - taken from the SenseCAP ST7701S. These four
      // feed the base class's 0xC3 RGBCTRL byte; flip them first on a rolling
      // or shifted image.
      bus_cfg.hsync_polarity    = 0;
      bus_cfg.vsync_polarity    = 0;
      bus_cfg.de_idle_high      = 1;
      bus_cfg.pclk_idle_high    = 0;

      _bus.config(bus_cfg);
      _panel.setBus(&_bus);
    }
    setPanel(&_panel);
  }
};
static LGFX_WS28C _tft_instance;

#elif defined(BOARD_IS_ES3N28P)
// --- QD electronic 2.8" IPS ESP32-S3 (ILI9341V 240x320 + FT6336) ------------
// Issue #125. ILI9341V over plain 4-wire SPI -> native LovyanGFX Panel_ILI9341.
// Pins from the vendor Arduino demo (spi_dev.h): CS=10 DC=46 BL=45 MOSI=11
// SCLK=12 MISO=13, RST=-1 (the demo never toggles a reset GPIO; relies on POR,
// same as tzt_2432 / ws_lcd_200). IPS panel: the vendor init sends 0x21 (INVON)
// and MADCTL 0x08 (BGR), so invert=true / rgb_order=false here.
// freq_write 40MHz is conservative for first bring-up (the demo runs the bus at
// 80MHz - raise once hardware confirms a stable panel).
// UNTESTED: if colors come out inverted, flip `invert`; if the image is
// mirrored/wrong, try lgfx::Panel_ILI9341_2 (the CYD-V2 variant).
class LGFX_ES3N28P : public lgfx::LGFX_Device {
  lgfx::Panel_ILI9341 _panel;
  lgfx::Bus_SPI       _bus;
public:
  LGFX_ES3N28P() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 12;
      cfg.pin_mosi   = 11;
      cfg.pin_miso   = 13;
      cfg.pin_dc     = 46;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 10;
      cfg.pin_rst  = -1;   // no reset GPIO on this board - relies on POR
      cfg.pin_busy = -1;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;
      cfg.panel_width   = 240;
      cfg.panel_height  = 320;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.offset_rotation = 0;
      cfg.invert        = true;   // IPS panel (vendor init sends 0x21 INVON)
      cfg.rgb_order     = false;  // BGR (vendor MADCTL 0x08)
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_ES3N28P _tft_instance;


#elif defined(BOARD_IS_FNK0104S)
// --- Freenove FNK0104S ESP32-S3 + 4.0" ST7796 SPI 320x480 --------------------
// Hardware pinout confirmed with the working Freenove demo:
//   SCLK=12, MOSI=11, CS=10, DC=46, BL=45; no MISO or LCD reset GPIO.
// The panel's native geometry is 320x480. Landscape (480x320) is selected
// through the normal display rotation setting (rotation 1 or 3).
// FT6336 touch is handled by button_touch_focaltech.cpp on SDA=16/SCL=15.
class LGFX_FNK0104S : public lgfx::LGFX_Device {
  lgfx::Panel_ST7796 _panel;
  lgfx::Bus_SPI      _bus;
public:
  LGFX_FNK0104S() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;  // start conservatively; hardware demo supports 80MHz
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 12;
      cfg.pin_mosi   = 11;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 46;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 10;
      cfg.pin_rst  = -1;          // no dedicated LCD reset GPIO; rely on power-on reset
      cfg.pin_busy = -1;
      cfg.memory_width  = 320;
      cfg.memory_height = 480;
      cfg.panel_width   = 320;
      cfg.panel_height  = 480;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.offset_rotation = 0;
      cfg.invert        = true;  // Freenove demo uses TFT_INVERSION_ON
      cfg.rgb_order     = false;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_FNK0104S _tft_instance;

#elif defined(BOARD_IS_VIEWE350)
// --- VIEWE UEDX32480035E-WB-A + 3.5" ST7365P SPI 320x480 ---------------------
// The ST7365P takes the ST7796 command set. Panel tuning values are the vendor's
// (ESP32_Display_Panel, BOARD_VIEWE_UEDX32480035E_WB_A), except C1/C5 and the gamma
// (E0/E1): the vendor curve crushes the mid greys, which makes smooth fonts look
// jagged. Those four are the stock ST7796 values, compared on the real panel.
class Panel_VIEWE_ST7365P : public lgfx::Panel_ST7796 {
protected:
  const uint8_t* getInitCommands(uint8_t listno) const override {
    static constexpr uint8_t list0[] = {
      0x11, 0 + CMD_INIT_DELAY, 120,    // sleep out
      0xF0, 1, 0xC3,                    // unlock extension commands
      0xF0, 1, 0x96,
      0xB4, 1, 0x01,
      0xB7, 1, 0xC6,
      0xC0, 2, 0x80, 0x04,
      0xC1, 1, 0x06,
      0xC5, 1, 0x18,
      0xE8, 8, 0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33,
      0xE0, 14, 0xF0, 0x09, 0x0B, 0x06, 0x04, 0x15, 0x2F, 0x54, 0x42, 0x3C, 0x17, 0x14, 0x18, 0x1B,
      0xE1, 14, 0xE0, 0x09, 0x0B, 0x06, 0x04, 0x03, 0x2B, 0x43, 0x42, 0x3B, 0x16, 0x14, 0x17, 0x1B,
      0xF0, 1, 0x3C,                    // lock again
      0xF0, 1, 0x69,
      0x29, 0 + CMD_INIT_DELAY, 50,     // display on
      0xFF, 0xFF
    };
    return (listno == 0) ? list0 : nullptr;
  }

  // The stock list reverses the source scan (0xB6 = 80 22 3B) and its MADCTL
  // table relies on that. The vendor list leaves 0xB6 alone and sets MX instead,
  // so flip MX in every rotation or the picture comes out mirrored.
  uint8_t getMadCtl(uint8_t r) const override {
    return lgfx::Panel_ST7796::getMadCtl(r) ^ MAD_MX;
  }
};

class LGFX_VIEWE350 : public lgfx::LGFX_Device {
  Panel_VIEWE_ST7365P _panel;
  lgfx::Bus_SPI       _bus;
protected:
  // IM0/IM1 strap the panel interface and are sampled at reset: both HIGH (IM2
  // is tied high) = 4-wire SPI.
  bool init_impl(bool use_reset, bool use_clear) override {
    for (int pin : {47, 48}) {
      lgfx::gpio_hi(pin);
      lgfx::pinMode(pin, lgfx::pin_mode_t::output);
    }
    return lgfx::LGFX_Device::init_impl(use_reset, use_clear);
  }
public:
  LGFX_VIEWE350() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 80000000;  // as the vendor
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 40;
      cfg.pin_mosi   = 45;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 41;
      cfg.use_lock   = true;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = 42;
      cfg.pin_rst  = 39;
      cfg.pin_busy = -1;
      cfg.memory_width  = 320;
      cfg.memory_height = 480;
      cfg.panel_width   = 320;
      cfg.panel_height  = 480;
      cfg.offset_x      = 0;
      cfg.offset_y      = 0;
      cfg.invert        = true;   // vendor list ends with INVON
      cfg.rgb_order     = false;  // BGR (vendor MADCTL 0x48)
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
static LGFX_VIEWE350 _tft_instance;

#elif HAS_UI_LVGL
// No panel behind this one: the classic screens draw into a PSRAM canvas that
// the LVGL frontend shows (src/ui_lvgl/). Native RGB565, as LVGL reads it.
#include <lgfx/v1/panel/Panel_FrameBufferBase.hpp>
class Panel_Canvas : public lgfx::Panel_FrameBufferBase {
public:
  lgfx::color_depth_t setColorDepth(lgfx::color_depth_t) override {
    _write_depth = _read_depth = lgfx::rgb565_nonswapped;
    return _write_depth;
  }

  bool init(bool) override {
    if (!_fb) _fb = (uint16_t*)heap_caps_aligned_calloc(64, 1, LY_W * LY_H * 2, MALLOC_CAP_SPIRAM);
    if (!_lines_buffer) _lines_buffer = (uint8_t**)heap_caps_malloc(LY_H * sizeof(uint8_t*), MALLOC_CAP_INTERNAL);
    if (!_fb || !_lines_buffer) return false;
    for (int y = 0; y < LY_H; y++) _lines_buffer[y] = (uint8_t*)(_fb + y * LY_W);
    setColorDepth(lgfx::rgb565_nonswapped);
    clearDirty();
    return Panel_FrameBufferBase::init(false);
  }

  // Nothing to push. Keeps the written range for dirtyRows().
  void display(uint_fast16_t, uint_fast16_t, uint_fast16_t, uint_fast16_t) override {}

  const uint16_t* pixels() const { return _fb; }
  // Rows written since clearDirty(); false = none.
  bool dirtyRows(int16_t* y0, int16_t* y1) const {
    if (_range_mod.empty()) return false;
    *y0 = _range_mod.top < 0 ? 0 : _range_mod.top;
    *y1 = _range_mod.bottom >= LY_H ? LY_H - 1 : _range_mod.bottom;
    return *y0 <= *y1;
  }
  void clearDirty() {
    _range_mod.left = _range_mod.top = INT16_MAX;
    _range_mod.right = _range_mod.bottom = -1;
  }

private:
  uint16_t* _fb = nullptr;
};

class LGFX_Canvas : public lgfx::LGFX_Device {
  Panel_Canvas _panel;
public:
  LGFX_Canvas() {
    auto cfg = _panel.config();
    cfg.memory_width = cfg.panel_width = LY_W;
    cfg.memory_height = cfg.panel_height = LY_H;
    _panel.config(cfg);
    setPanel(&_panel);
  }
  Panel_Canvas& canvas() { return _panel; }
};
static LGFX_Canvas _tft_instance;

#else
  #error "No board variant defined. Set BOARD_IS_<NAME> in your env's build_flags - see platformio.ini / boards/*.ini for the list of supported boards."
#endif

#endif // LGFX_BOARDS_H
