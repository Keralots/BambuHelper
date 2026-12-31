#include "panel_fb.h"

#if PANEL_IS_ESP_LCD_RGB

#include <Arduino.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <driver/gpio.h>
#include "panel_fb_boards.h"

static esp_lcd_panel_handle_t s_panel = nullptr;
static uint16_t* s_fb[2] = {nullptr, nullptr};
static SemaphoreHandle_t s_refreshed = nullptr;

static bool IRAM_ATTR onFrameDone(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t*, void*) {
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(s_refreshed, &woken);
  return woken == pdTRUE;
}

static bool fail(const char* step, esp_err_t e) {
  Serial.printf("RGB: %s failed: %s\n", step, esp_err_to_name(e));
  return false;
}

// Backlight off and held there through the reset: no white panel until the
// next boot takes the pin over.
void panelFbPrepareRestart() {
  pinMode(BACKLIGHT_PIN, OUTPUT);
  digitalWrite(BACKLIGHT_PIN, BACKLIGHT_ACTIVE_LOW ? HIGH : LOW);
  gpio_hold_en((gpio_num_t)BACKLIGHT_PIN);
}

bool panelFbBegin() {
  pinMode(BACKLIGHT_PIN, OUTPUT);           // dark until the first frame
  digitalWrite(BACKLIGHT_PIN, BACKLIGHT_ACTIVE_LOW ? HIGH : LOW);
  gpio_hold_dis((gpio_num_t)BACKLIGHT_PIN);

  esp_lcd_rgb_panel_config_t pc = {};
  pc.clk_src = LCD_CLK_SRC_DEFAULT;
  pc.data_width = 24;
  pc.in_color_format = LCD_COLOR_FMT_RGB565;
  pc.out_color_format = LCD_COLOR_FMT_RGB888;
  pc.num_fbs = 2;
  // Scanned straight from PSRAM, which has a bus of its own on this chip. Bounce
  // buffers would need an interrupt every few lines, and that one waits while
  // the flash is written.
  pc.bounce_buffer_size_px = 0;
  pc.dma_burst_size = 128;
  pc.flags.fb_in_psram = true;
  pc.pclk_gpio_num = (gpio_num_t)RGB_PIN_PCLK;
  pc.hsync_gpio_num = (gpio_num_t)RGB_PIN_HSYNC;
  pc.vsync_gpio_num = (gpio_num_t)RGB_PIN_VSYNC;
  pc.de_gpio_num = (gpio_num_t)RGB_PIN_DE;
  pc.disp_gpio_num = GPIO_NUM_NC;
  for (int i = 0; i < 24; i++) pc.data_gpio_nums[i] = (gpio_num_t)RGB_PIN_DATA[i];
  pc.timings.pclk_hz = RGB_PCLK_HZ;
  pc.timings.h_res = PANEL_W;
  pc.timings.v_res = PANEL_H;
  pc.timings.hsync_pulse_width = RGB_HSYNC;
  pc.timings.hsync_back_porch = RGB_HBP;
  pc.timings.hsync_front_porch = RGB_HFP;
  pc.timings.vsync_pulse_width = RGB_VSYNC;
  pc.timings.vsync_back_porch = RGB_VBP;
  pc.timings.vsync_front_porch = RGB_VFP;
  pc.timings.flags.pclk_active_neg = RGB_PCLK_ACTIVE_NEG;
  esp_err_t e = esp_lcd_new_rgb_panel(&pc, &s_panel);
  if (e != ESP_OK) return fail("panel", e);

  s_refreshed = xSemaphoreCreateBinary();
  if (!s_refreshed) return fail("semaphore", ESP_ERR_NO_MEM);
  esp_lcd_rgb_panel_event_callbacks_t cbs = {};
  cbs.on_frame_buf_complete = onFrameDone;
  if ((e = esp_lcd_rgb_panel_register_event_callbacks(s_panel, &cbs, nullptr)) != ESP_OK)
    return fail("callbacks", e);

  void* fb[2] = {nullptr, nullptr};
  if ((e = esp_lcd_rgb_panel_get_frame_buffer(s_panel, 2, &fb[0], &fb[1])) != ESP_OK)
    return fail("framebuffers", e);
  s_fb[0] = (uint16_t*)fb[0];
  s_fb[1] = (uint16_t*)fb[1];

  if ((e = esp_lcd_panel_reset(s_panel)) != ESP_OK) return fail("reset", e);
  if ((e = esp_lcd_panel_init(s_panel)) != ESP_OK) return fail("video start", e);
  Serial.printf("RGB: panel up, %dx%d\n", PANEL_W, PANEL_H);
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

#endif  // PANEL_IS_ESP_LCD_RGB
