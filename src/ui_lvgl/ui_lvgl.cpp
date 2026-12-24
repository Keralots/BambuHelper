#include "ui_lvgl.h"

#if HAS_UI_LVGL

#include <Arduino.h>
#include <atomic>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <lvgl.h>
#include "button_touch_backend.h"
#include "bambu_mqtt.h"
#include "bambu_state.h"
#include "panel_dsi.h"
#include "panel_dsi_boards.h"
#include "display_ui.h"
#include "screen_gauges.h"
#include "thumb_fetch.h"
#include "ui_model_fill.h"
#include "web_server.h"
#include "wifi_manager.h"
#if WIFI_VIA_COPROCESSOR
#include "esp32-hal-hosted.h"
#endif

static const int16_t  CANVAS_W = LY_W, CANVAS_H = LY_H;
static const int16_t  CANVAS_X = 24, CANVAS_Y = (DSI_H - LY_H) / 2;
static const uint32_t WINDOW_MS = 10000;

// Held by the UI task while LVGL reads the canvas and the status copy, by
// loop() while it writes them.
static SemaphoreHandle_t s_lock = nullptr;
static bool s_ready = false;             // canvas, lock and task all exist
static uint16_t* s_canvas = nullptr;
static int16_t   s_dirtyY0 = INT16_MAX, s_dirtyY1 = -1;

// What the bring-up screen shows. Collected in loop(), so the UI task never
// calls into WiFi or MQTT.
struct Status {
  bool     wifi, ap;
  int      rssi;
  char     ip[16];
  char     c6[32];
  char     printer[32];
  char     state[24];
  uint32_t messages;
  bool     connected;
};
static Status s_status = {};

// Print view: the model and the plate picture, handed over under s_lock.
static const int16_t PLATE_MAX = 300;
static UiModel   s_model = {};
static uint16_t* s_plate = nullptr;
static bool      s_modelNew = false;
static bool      s_printing = false;                 // loop() shows the print screen
static std::atomic<bool> s_dark{false};              // panel off: every tap is a wake-up
static std::atomic<bool> s_classicWanted{false};     // name tapped: classic screen instead
static std::atomic<bool> s_showsPrint{false};
static std::atomic<const uint16_t*> s_front{nullptr};

static bool s_touched = false;           // UI task only, as are the coordinates
static int16_t s_touchX = 0, s_touchY = 0;
static bool s_ownTouch = false;
static std::atomic<UiTouch> s_canvasTouch{UiTouch::Unknown};
static UiHealth s_health = {};           // written by its owner task, word-sized fields
static uint32_t s_frames = 0;
static bool s_redrawAll = false;
static uint32_t s_waitUs = 0;            // refresh wait inside the current frame

static lv_obj_t* s_view = nullptr;       // the classic canvas
static lv_obj_t* s_values = nullptr;
static lv_obj_t* s_dot = nullptr;
static lv_obj_t* s_bringup = nullptr;    // classic canvas + health numbers
static lv_obj_t* s_gauges = nullptr;
static lv_obj_t* s_back = nullptr;       // to the print view, while printing

// ---------------------------------------------------------------------------
//  LVGL glue
// ---------------------------------------------------------------------------
static uint32_t tickCb() { return millis(); }

static void flushCb(lv_display_t* d, const lv_area_t*, uint8_t* px) {
  if (lv_display_flush_is_last(d)) {
    const uint32_t t0 = micros();
    s_front = (const uint16_t*)px;
    if (panelDsiPresent((const uint16_t*)px)) s_frames++;
    else {
      s_health.missedSync++;
      s_redrawAll = true;   // the two framebuffers may no longer match
    }
    s_waitUs += micros() - t0;
  }
  lv_display_flush_ready(d);
}

static void pollTouch() {
  const TouchPoll tp = touchPoll();
  static uint32_t lastGood = 0;
  if (tp.ev == TouchEvent::Unavailable) {
    // A failed read is not a release, but it must not pass for a hold either.
    s_canvasTouch = UiTouch::Unknown;
    if (millis() - lastGood > 500) s_touched = false;
    return;
  }
  lastGood = millis();
  if (tp.isDown && tp.hasXY) {
    s_touchX = DSI_TOUCH_FLIP ? DSI_W - 1 - tp.x : tp.x;
    s_touchY = DSI_TOUCH_FLIP ? DSI_H - 1 - tp.y : tp.y;
  }
  // Where a stroke starts decides who gets it: a control of the LVGL screen, or
  // the classic tap logic (next printer, error screen, wake up).
  static bool own = false;
  if (tp.isDown && !s_touched) {
    const int16_t x = s_touchX - CANVAS_X, y = s_touchY - CANVAS_Y;
    if (s_dark) own = false;
    else if (s_showsPrint) own = gaugesOwnsTouch(s_touchX, s_touchY);
    else own = x < 0 || y < 0 || x >= CANVAS_W || y >= CANVAS_H;
  }
  s_touched = tp.isDown;
  s_ownTouch = own;
  s_canvasTouch = s_touched && !own ? UiTouch::Down : UiTouch::Up;
}

static void indevCb(lv_indev_t*, lv_indev_data_t* data) {
  data->point.x = s_touchX;
  data->point.y = s_touchY;
  data->state = s_touched && s_ownTouch ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

// ---------------------------------------------------------------------------
//  Bring-up screen: the classic UI on the left, health numbers on the right
// ---------------------------------------------------------------------------
static lv_obj_t* label(lv_obj_t* parent, const lv_font_t* font, uint32_t color, int x, int y) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_pos(l, x, y);
  return l;
}

static void sweepCb(void* obj, int32_t x) { lv_obj_set_x((lv_obj_t*)obj, x); }

static void nameTapped() { s_classicWanted = true; }
static void backTapped(lv_event_t*) { s_classicWanted = false; }

static void buildScreen() {
  lv_obj_t* scr = s_bringup = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x101418), 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  s_view = lv_canvas_create(scr);
  lv_canvas_set_buffer(s_view, s_canvas, CANVAS_W, CANVAS_H, LV_COLOR_FORMAT_RGB565);
  lv_obj_set_pos(s_view, CANVAS_X, CANVAS_Y);

  const int x = CANVAS_X + CANVAS_W + 32;
  lv_label_set_text(label(scr, &lv_font_montserrat_28, 0xFFFFFF, x, CANVAS_Y), "BambuHelper " FW_VERSION);
  lv_label_set_text(label(scr, &lv_font_montserrat_20, 0x9AA5AE, x, CANVAS_Y + 38), BOARD_VARIANT " bring-up");

  lv_obj_t* names = label(scr, &lv_font_montserrat_20, 0x9AA5AE, x, CANVAS_Y + 84);
  s_values = label(scr, &lv_font_montserrat_20, 0xFFFFFF, x + 130, CANVAS_Y + 84);
  lv_obj_set_style_text_line_space(names, 6, 0);
  lv_obj_set_style_text_line_space(s_values, 6, 0);
  lv_label_set_text(names, "Screen\nLoop max\nWiFi\nAddress\nC6\nPrinter\nState\nMQTT\nRAM\nPSRAM\nUptime\nReset\nTouch");

  // Keeps moving while loop() is stuck in a network call - that is the point.
  lv_obj_t* sweep = lv_obj_create(scr);
  lv_obj_remove_style_all(sweep);
  lv_obj_set_size(sweep, 48, 6);
  lv_obj_set_style_radius(sweep, 3, 0);
  lv_obj_set_style_bg_opa(sweep, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(sweep, lv_color_hex(0x00E000), 0);
  lv_obj_set_pos(sweep, x, CANVAS_Y + CANVAS_H - 6);
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, sweep);
  lv_anim_set_exec_cb(&a, sweepCb);
  lv_anim_set_values(&a, x, DSI_W - 24 - 48);
  lv_anim_set_duration(&a, 1600);
  lv_anim_set_reverse_duration(&a, 1600);
  lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
  lv_anim_start(&a);

  s_back = lv_button_create(scr);
  lv_obj_set_pos(s_back, DSI_W - 24 - 190, CANVAS_Y);
  lv_obj_set_size(s_back, 190, 48);
  lv_obj_add_event_cb(s_back, backTapped, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* bl = label(s_back, &lv_font_montserrat_20, 0xFFFFFF, 0, 0);
  lv_label_set_text(bl, "Print view");
  lv_obj_center(bl);
  lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);

  s_dot = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_dot);
  lv_obj_set_size(s_dot, 24, 24);
  lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(s_dot, 3, 0);
  lv_obj_set_style_border_color(s_dot, lv_color_hex(0xFF9A00), 0);
  lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
}

static void refreshValues() {
  const Status& st = s_status;
  const UiHealth h = s_health;
  const uint32_t up = millis() / 1000;
  char wifi[24];
  if (st.wifi) snprintf(wifi, sizeof(wifi), "%d dBm", st.rssi);
  else strlcpy(wifi, st.ap ? "setup AP" : "not connected", sizeof(wifi));
  lv_label_set_text_fmt(s_values,
      "%u fps, %u ms max\n%lu ms (worst %lu)\n%s\n%s\n%s\n%s\n%s\n%s, %lu msgs\n"
      "%u KB, min %u, block %u\n%u KB\n%lud %02lu:%02lu:%02lu\n%s\n%d, %d",
      h.fps, h.renderMaxMs, (unsigned long)h.loopMaxMs, (unsigned long)h.loopWorstMs,
      wifi, st.ip, st.c6, st.printer, st.state,
      st.connected ? "connected" : "off", (unsigned long)st.messages,
      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
      (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
      (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
      (unsigned long)(up / 86400), (unsigned long)(up / 3600 % 24),
      (unsigned long)(up / 60 % 60), (unsigned long)(up % 60),
      resetReasonText(esp_reset_reason()), (int)s_touchX, (int)s_touchY);
}

// ---------------------------------------------------------------------------
//  Task
// ---------------------------------------------------------------------------
static void uiTask(void*) {
  touchInit();   // the UI owns the controller; button.cpp reads uiLvglCanvasTouch()

  lv_init();
  lv_tick_set_cb(tickCb);
  lv_display_t* disp = lv_display_create(DSI_W, DSI_H);
  lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
  // LVGL draws straight into the two scanned framebuffers and keeps them in
  // step itself. The scan starts on buffer 0, so buffer 1 is drawn first.
  lv_display_set_buffers(disp, panelDsiBuffer(1), panelDsiBuffer(0),
                         (uint32_t)DSI_W * DSI_H * 2, LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_set_flush_cb(disp, flushCb);
  lv_indev_t* indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, indevCb);
  buildScreen();
  s_gauges = gaugesCreate(nameTapped);

  uint32_t lastTouch = 0, lastSecond = millis(), lastWindow = millis(), renderMaxUs = 0;
  for (;;) {
    const uint32_t now = millis();
    if (now - lastTouch >= 15) {
      lastTouch = now;
      pollTouch();
      lv_obj_set_pos(s_dot, s_touchX - 12, s_touchY - 12);
      if (s_touched) lv_obj_remove_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_dirtyY0 <= s_dirtyY1) {
      lv_area_t a = {CANVAS_X, CANVAS_Y + s_dirtyY0, CANVAS_X + CANVAS_W - 1, CANVAS_Y + s_dirtyY1};
      lv_obj_invalidate_area(s_view, &a);
      s_dirtyY0 = INT16_MAX;
      s_dirtyY1 = -1;
    }
    if (s_redrawAll) {
      s_redrawAll = false;
      lv_obj_invalidate(lv_screen_active());
    }
    if (now - lastSecond >= 1000) {
      s_health.fps = (uint16_t)(s_frames * 1000 / (now - lastSecond));
      s_frames = 0;
      lastSecond = now;
      if (!s_showsPrint) refreshValues();
    }
    if (s_modelNew) {
      s_modelNew = false;
      gaugesUpdate(s_model, s_plate);
    }
    const bool wantPrint = s_printing && !s_classicWanted;
    if (wantPrint != s_showsPrint) {
      s_showsPrint = wantPrint;
      lv_screen_load(wantPrint ? s_gauges : s_bringup);
    }
    if (s_printing == lv_obj_has_flag(s_back, LV_OBJ_FLAG_HIDDEN)) {
      if (s_printing) lv_obj_remove_flag(s_back, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    }
    s_waitUs = 0;
    const uint32_t t0 = micros();
    lv_timer_handler();
    const uint32_t spent = micros() - t0 - s_waitUs;
    xSemaphoreGive(s_lock);

    if (spent > renderMaxUs) renderMaxUs = spent;
    if (now - lastWindow >= WINDOW_MS) {
      s_health.renderMaxMs = (uint16_t)(renderMaxUs / 1000);
      renderMaxUs = 0;
      lastWindow = now;
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

bool uiLvglBegin() {
  if (!panelDsiBegin()) return false;
  s_canvas = (uint16_t*)heap_caps_aligned_calloc(64, 1, (size_t)CANVAS_W * CANVAS_H * 2, MALLOC_CAP_SPIRAM);
  s_plate = (uint16_t*)heap_caps_aligned_calloc(64, 1, (size_t)PLATE_MAX * PLATE_MAX * 2, MALLOC_CAP_SPIRAM);
  s_lock = xSemaphoreCreateMutex();
  if (!s_canvas || !s_plate || !s_lock) {
    Serial.println("UI: out of memory");
    return false;
  }
  // Core 1 with loop(), one priority above it: the network tasks live on core 0,
  // and the refresh interrupt was allocated on this core.
  s_ready = xTaskCreatePinnedToCore(uiTask, "ui", 16384, nullptr, 2, nullptr, 1) == pdPASS;
  return s_ready;
}

// ---------------------------------------------------------------------------
//  loop() side
// ---------------------------------------------------------------------------
static void collectStatus(Status& st) {
  const uint8_t slot = rotState.displayIndex < MAX_PRINTERS ? rotState.displayIndex : 0;
  const BambuState& s = printers[slot].state;
  st.wifi = isWiFiConnected();
  st.ap = isAPMode();
  st.rssi = st.wifi ? WiFi.RSSI() : 0;
  strlcpy(st.ip, (st.ap ? WiFi.softAPIP() : WiFi.localIP()).toString().c_str(), sizeof(st.ip));
#if WIFI_VIA_COPROCESSOR
  if (!st.c6[0] && st.wifi) {
    uint32_t a = 0, b = 0, c = 0, x = 0, y = 0, z = 0;
    hostedGetSlaveVersion(&a, &b, &c);
    hostedGetHostVersion(&x, &y, &z);
    snprintf(st.c6, sizeof(st.c6), "%lu.%lu.%lu (host %lu.%lu.%lu)", (unsigned long)a, (unsigned long)b,
             (unsigned long)c, (unsigned long)x, (unsigned long)y, (unsigned long)z);
    Serial.printf("UI: co-processor firmware %s\n", st.c6);
  }
#endif
  strlcpy(st.printer, isPrinterConfigured(slot) ? printers[slot].config.name : "none", sizeof(st.printer));
  snprintf(st.state, sizeof(st.state), "%s %u%%", s.gcodeState[0] ? s.gcodeState : "-", s.progress);
  st.connected = s.connected;
  st.messages = getMqttDiag(slot).messagesRx;
}

// Builds the print model and hands it over. The picture is copied only when it changed.
static void pushPrintModel() {
  static UiModel next;
  static uint32_t plateSeen = 0;
  const uint8_t slot = rotState.displayIndex < MAX_PRINTERS ? rotState.displayIndex : 0;
  uiModelFill(next, slot);
  const uint16_t* px = nullptr;
  uint32_t gen = 0;
  const int16_t size = gaugesPlateSize(next);
  if (size > 0 && size <= PLATE_MAX) {
    const uint16_t bg = (uint16_t)((next.panel >> 8 & 0xF800) | (next.panel >> 5 & 0x07E0) | (next.panel >> 3 & 0x1F));
    if (thumbGet(size, bg, &px, &gen)) {
      next.plateGen = gen;
      next.plateSize = size;
    }
  }
  if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(30)) != pdTRUE) return;
  if (px && gen != plateSeen) {
    for (int32_t i = 0; i < (int32_t)size * size; i++) s_plate[i] = (uint16_t)(px[i] >> 8 | px[i] << 8);   // sprite bytes are swapped
    plateSeen = gen;
  }
  s_model = next;
  s_modelNew = true;
  s_printing = true;
  xSemaphoreGive(s_lock);
}

bool uiLvglShowsPrint() { return s_showsPrint; }

const uint16_t* uiLvglFrame(int16_t* w, int16_t* h) {
  *w = DSI_W;
  *h = DSI_H;
  return s_front;
}

bool uiLvglLoopTick(const uint16_t* canvas, int16_t y0, int16_t y1) {
  static uint32_t lastPass = 0, windowStart = 0, windowMax = 0, lastStatus = 0;
  static Status next = {};
  static bool statusPending = false;
  if (!s_ready) return true;   // the UI never started
  const uint32_t now = millis();
  if (lastPass) {
    const uint32_t pass = now - lastPass;
    if (pass > windowMax) windowMax = pass;
    if (pass > s_health.loopWorstMs) s_health.loopWorstMs = pass;
  }
  lastPass = now;
  if (now - windowStart >= WINDOW_MS) {
    s_health.loopMaxMs = windowMax;
    windowMax = 0;
    windowStart = now;
  }

  uiModelSample();
  static uint32_t lastModel = 0;
  static bool shownBefore = false;
  s_dark = getScreenState() == SCREEN_OFF || isNightBlackout();
  if (getScreenState() == SCREEN_PRINTING) {
    if (now - lastModel >= 250) {
      lastModel = now;
      pushPrintModel();
    }
  } else if (s_printing && xSemaphoreTake(s_lock, pdMS_TO_TICKS(30)) == pdTRUE) {
    s_printing = false;
    s_classicWanted = false;
    xSemaphoreGive(s_lock);
  }
  // The classic print screen slept while the print view was up: repaint it whole.
  if (shownBefore && !s_showsPrint) triggerDisplayTransition();
  shownBefore = s_showsPrint;

  const bool rows = canvas && y0 <= y1;
  const bool status = now - lastStatus >= 2000;
  if (!rows && !status && !statusPending) return true;
  if (status) {
    collectStatus(next);      // may talk to the C6: outside the lock
    lastStatus = now;
    statusPending = true;
  }
  if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(30)) != pdTRUE) return !rows;
  if (statusPending) s_status = next;
  statusPending = false;
  if (rows) {
    memcpy(s_canvas + (size_t)y0 * CANVAS_W, canvas + (size_t)y0 * CANVAS_W, (size_t)(y1 - y0 + 1) * CANVAS_W * 2);
    if (y0 < s_dirtyY0) s_dirtyY0 = y0;
    if (y1 > s_dirtyY1) s_dirtyY1 = y1;
  }
  xSemaphoreGive(s_lock);
  return true;
}

UiTouch uiLvglCanvasTouch() { return s_canvasTouch; }

UiHealth uiLvglHealth() { return s_health; }

#endif  // HAS_UI_LVGL
