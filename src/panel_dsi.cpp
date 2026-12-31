#include "panel_fb.h"

#if PANEL_IS_MIPI_DSI

#include <Arduino.h>
#include <esp_lcd_mipi_dsi.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_ldo_regulator.h>
#include <driver/gpio.h>
#include "panel_fb_boards.h"

static esp_lcd_panel_handle_t s_panel = nullptr;
static uint16_t* s_fb[2] = {nullptr, nullptr};
static SemaphoreHandle_t s_refreshed = nullptr;

static bool IRAM_ATTR onFrameDone(esp_lcd_panel_handle_t, esp_lcd_dpi_panel_event_data_t*, void*) {
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(s_refreshed, &woken);
  return woken == pdTRUE;
}

static bool fail(const char* step, esp_err_t e) {
  Serial.printf("DSI: %s failed: %s\n", step, esp_err_to_name(e));
  return false;
}

static void powerOnRail(int8_t pin, uint32_t settleMs) {
  if (pin < 0) return;
  pinMode(pin, OUTPUT);
  digitalWrite(pin, HIGH);
  delay(settleMs);
}

static void resetPanel() {
  pinMode(DSI_PIN_RST, OUTPUT);
  digitalWrite(DSI_PIN_RST, HIGH);
  delay(5);
  digitalWrite(DSI_PIN_RST, LOW);
  delay(10);
  digitalWrite(DSI_PIN_RST, HIGH);
  delay(DSI_RST_WAIT_MS);
}

// Backlight off and held there through the reset, or the floating pin lights a
// white panel until the next boot takes it over.
void panelFbPrepareRestart() {
  pinMode(BACKLIGHT_PIN, OUTPUT);
  digitalWrite(BACKLIGHT_PIN, BACKLIGHT_ACTIVE_LOW ? HIGH : LOW);
  gpio_hold_en((gpio_num_t)BACKLIGHT_PIN);
}

bool panelFbBegin() {
  // Dark until the first frame: the pin floats after reset, and on an
  // active-low backlight that is a white flash.
  pinMode(BACKLIGHT_PIN, OUTPUT);
  digitalWrite(BACKLIGHT_PIN, BACKLIGHT_ACTIVE_LOW ? HIGH : LOW);
  gpio_hold_dis((gpio_num_t)BACKLIGHT_PIN);

  powerOnRail(DSI_PIN_EN_1V8, 30);
  powerOnRail(DSI_PIN_EN_3V3, 10);

  esp_ldo_channel_handle_t ldo = nullptr;
  esp_ldo_channel_config_t lc = {};
  lc.chan_id = 3;            // LDO_VO3 feeds the DSI PHY on both boards
  lc.voltage_mv = 2500;
  esp_err_t e = esp_ldo_acquire_channel(&lc, &ldo);
  if (e != ESP_OK) return fail("PHY power", e);

  if (!DSI_RST_AFTER_BUS) resetPanel();

  esp_lcd_dsi_bus_config_t bc = {};
  bc.bus_id = 0;
  bc.num_data_lanes = 2;
  bc.lane_bit_rate_mbps = DSI_LANE_MBPS;   // phy_clk_src 0 = default for the silicon revision
  esp_lcd_dsi_bus_handle_t bus = nullptr;
  if ((e = esp_lcd_new_dsi_bus(&bc, &bus)) != ESP_OK) return fail("bus", e);

  esp_lcd_dbi_io_config_t ioc = {};
  ioc.virtual_channel = 0;
  ioc.lcd_cmd_bits = 8;
  ioc.lcd_param_bits = 8;
  esp_lcd_panel_io_handle_t io = nullptr;
  if ((e = esp_lcd_new_panel_io_dbi(bus, &ioc, &io)) != ESP_OK) return fail("command io", e);

  if (DSI_RST_AFTER_BUS) resetPanel();

  esp_lcd_dpi_panel_config_t pc = {};
  pc.virtual_channel = 0;
  pc.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT;
  pc.dpi_clock_freq_mhz = DSI_DPI_CLK_MHZ;
  pc.in_color_format = LCD_COLOR_FMT_RGB565;
  pc.out_color_format = LCD_COLOR_FMT_RGB565;
  pc.num_fbs = 2;
  pc.video_timing.h_size = PANEL_W;
  pc.video_timing.v_size = PANEL_H;
  pc.video_timing.hsync_pulse_width = DSI_HSYNC;
  pc.video_timing.hsync_back_porch = DSI_HBP;
  pc.video_timing.hsync_front_porch = DSI_HFP;
  pc.video_timing.vsync_pulse_width = DSI_VSYNC;
  pc.video_timing.vsync_back_porch = DSI_VBP;
  pc.video_timing.vsync_front_porch = DSI_VFP;
  if ((e = esp_lcd_new_panel_dpi(bus, &pc, &s_panel)) != ESP_OK) return fail("DPI panel", e);

  // A log that ends here is a panel without power: the command queue never drains.
  Serial.println("DSI: sending panel init");
  Serial.flush();
  for (const DsiInitCmd& c : DSI_INIT) {
    if ((e = esp_lcd_panel_io_tx_param(io, c.cmd, c.len ? c.data : nullptr, c.len)) != ESP_OK)
      return fail("init command", e);
    if (c.delayMs) delay(c.delayMs);
  }

  s_refreshed = xSemaphoreCreateBinary();
  if (!s_refreshed) return fail("semaphore", ESP_ERR_NO_MEM);
  esp_lcd_dpi_panel_event_callbacks_t cbs = {};
  cbs.on_frame_buf_complete = onFrameDone;
  if ((e = esp_lcd_dpi_panel_register_event_callbacks(s_panel, &cbs, nullptr)) != ESP_OK)
    return fail("callbacks", e);

  void* fb[2] = {nullptr, nullptr};
  if ((e = esp_lcd_dpi_panel_get_frame_buffer(s_panel, 2, &fb[0], &fb[1])) != ESP_OK)
    return fail("framebuffers", e);
  s_fb[0] = (uint16_t*)fb[0];
  s_fb[1] = (uint16_t*)fb[1];

  if ((e = esp_lcd_panel_init(s_panel)) != ESP_OK) return fail("video start", e);
  Serial.printf("DSI: panel up, %dx%d\n", PANEL_W, PANEL_H);
  return true;
}

uint16_t* panelFbBuffer(uint8_t i) { return s_fb[i & 1]; }

bool panelFbPresent(const uint16_t* fb) {
  // Writes the cache back and selects fb for the next refresh. The semaphore is
  // drained after it: a refresh that ended meanwhile still belongs to the old scan.
  if (esp_lcd_panel_draw_bitmap(s_panel, 0, 0, PANEL_W, PANEL_H, fb) != ESP_OK) return false;
  xSemaphoreTake(s_refreshed, 0);
  return xSemaphoreTake(s_refreshed, pdMS_TO_TICKS(100)) == pdTRUE;
}

#endif  // PANEL_IS_MIPI_DSI
