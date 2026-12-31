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
#include "panel_fb.h"
#include "panel_fb_boards.h"
#include "display_ui.h"
#include "screen_breakout.h"
#include "screen_clock.h"
#include "screen_errors.h"
#include "screen_gauges.h"
#include "screen_message.h"
#include "display_edge_glow.h"
#include "glow_band.h"
#include "settings.h"
#include "thumb_fetch.h"
#include "ui_model_fill.h"
#include "web_server.h"
#include "wifi_manager.h"
#if WIFI_VIA_COPROCESSOR
#include "esp32-hal-hosted.h"
#include "coproc_update.h"
#endif

static const int16_t  CANVAS_W = LY_W, CANVAS_H = LY_H;
static const int16_t  CANVAS_Y = (PANEL_H - LY_H) / 2;
static const int16_t  CANVAS_X = UI_1024x600 ? 24 : 0;  // beside the stats
static const int16_t  CANVAS_MID = (PANEL_W - LY_W) / 2;  // on its own
static const uint32_t WINDOW_MS = 10000;
#if WIFI_VIA_COPROCESSOR
#define WIFI_CHIP_ROW "C6"
#else
#define WIFI_CHIP_ROW "Chip"
#endif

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
  char     c6[32];             // WiFi chip firmware, or the main chip where it does the WiFi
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
enum Page : uint8_t { PAGE_CLASSIC, PAGE_GAUGES, PAGE_ERRORS, PAGE_CLOCK, PAGE_MESSAGE, PAGE_BREAKOUT, PAGE_COUNT };
static Page      s_page = PAGE_CLASSIC;              // what stands in for the screen loop() is on
static UiErrors  s_errors = {};
static UiClock   s_clock = {};
static UiMessage s_message = {};
static portMUX_TYPE s_glowMux = portMUX_INITIALIZER_UNLOCKED;
static GlowLook  s_glow = {};                       // s_glowMux: must not wait for a render
static void*     s_glowBuf = nullptr;
static std::atomic<bool> s_dark{false};              // panel off: every tap is a wake-up
static std::atomic<bool> s_nerd{false};              // name tapped: classic screen + stats
static std::atomic<uint8_t> s_shown{PAGE_CLASSIC};   // what is on the glass
static std::atomic<bool> s_toClassic{false};         // waiting for loop() to repaint the canvas
static std::atomic<bool> s_classicFresh{false};      // ... which it has
static bool      s_sendingInFrame = false;           // UI task
static std::atomic<bool> s_sendingShown{false};      // "Sending..." was presented
static bool      s_tapOn = false;                    // a button of ours stands in for a classic tap
static uint32_t  s_tapAt = 0;
static std::atomic<int> s_button{-1};                // button of a message screen, for loop()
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
static lv_obj_t* s_classic = nullptr;    // classic canvas, stats for nerds beside it
static lv_obj_t* s_pages[PAGE_COUNT] = {};
static lv_obj_t* s_stats = nullptr;      // everything but the canvas on it

// ---------------------------------------------------------------------------
//  LVGL glue
// ---------------------------------------------------------------------------
static uint32_t tickCb() { return millis(); }

static void flushCb(lv_display_t* d, const lv_area_t*, uint8_t* px) {
  if (lv_display_flush_is_last(d)) {
    const uint32_t t0 = micros();
    s_front = (const uint16_t*)px;
    if (panelFbPresent((const uint16_t*)px)) {
      s_frames++;
      if (s_sendingInFrame && s_shown == PAGE_MESSAGE) s_sendingShown = true;
    }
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
    if (s_touched && millis() - lastGood > 500) {
      s_touched = false;
      lv_indev_reset(nullptr, nullptr);   // drop the press: it must not count as a tap on what is under it
    }
    return;
  }
  lastGood = millis();
  if (tp.isDown && tp.hasXY) {
    s_touchX = PANEL_TOUCH_FLIP ? PANEL_W - 1 - tp.x : tp.x;
    s_touchY = PANEL_TOUCH_FLIP ? PANEL_H - 1 - tp.y : tp.y;
  }
  // Where a stroke starts decides who gets it: a control of the LVGL screen, or
  // the classic tap logic (next printer, error screen, wake up).
  static bool own = false;
  if (tp.isDown && !s_touched) {
    const int16_t x = s_touchX - CANVAS_X, y = s_touchY - CANVAS_Y;
    if (s_dark) own = false;
    else if (s_shown == PAGE_GAUGES) own = gaugesOwnsTouch(s_touchX, s_touchY);
    else if (s_shown == PAGE_ERRORS) own = errorsOwnsTouch(s_touchX, s_touchY);
    else if (s_shown == PAGE_MESSAGE) own = messageOwnsTouch(s_touchX, s_touchY);
    else own = s_nerd && (x < 0 || y < 0 || x >= CANVAS_W || y >= CANVAS_H);
  }
  s_touched = tp.isDown;
  s_ownTouch = own;
  if (s_tapOn && millis() - s_tapAt >= 150) s_tapOn = false;
  s_canvasTouch = (s_touched && !own) || s_tapOn ? UiTouch::Down : UiTouch::Up;
}

static void indevCb(lv_indev_t*, lv_indev_data_t* data) {
  data->point.x = s_touchX;
  data->point.y = s_touchY;
  data->state = s_touched && s_ownTouch ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

// ---------------------------------------------------------------------------
//  Classic screen: the 480x480 UI, with the stats for nerds beside it on request
// ---------------------------------------------------------------------------
static lv_obj_t* label(lv_obj_t* parent, const lv_font_t* font, uint32_t color, int x, int y) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_pos(l, x, y);
  return l;
}

static void sweepCb(void* obj, int32_t x) { lv_obj_set_x((lv_obj_t*)obj, x); }

static void placeClassic() {
  const bool nerd = s_nerd;
  lv_obj_set_x(s_view, nerd ? CANVAS_X : CANVAS_MID);
  if (nerd) lv_obj_remove_flag(s_stats, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(s_stats, LV_OBJ_FLAG_HIDDEN);
  const uint16_t c = dispSettings.bgColor;
  lv_obj_set_style_bg_color(s_classic, nerd ? lv_color_hex(0x101418)
      : lv_color_make((c >> 11 & 31) * 255 / 31, (c >> 5 & 63) * 255 / 63, (c & 31) * 255 / 31), 0);
}

// loop() owns the error screen's state: close it the way a tap does.
static void errorsClosed() { s_tapAt = millis(); s_tapOn = true; }

static void nameTapped() { s_nerd = true; placeClassic(); }
static void backTapped(lv_event_t*) { s_nerd = false; placeClassic(); }

static void buildScreen() {
  lv_obj_t* scr = s_classic = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x101418), 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  s_view = lv_canvas_create(scr);
  lv_canvas_set_buffer(s_view, s_canvas, CANVAS_W, CANVAS_H, LV_COLOR_FORMAT_RGB565);
  lv_obj_set_pos(s_view, CANVAS_X, CANVAS_Y);

  s_stats = scr = lv_obj_create(scr);
  lv_obj_remove_style_all(scr);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(scr, PANEL_W, PANEL_H);

#if UI_1024x600
  const lv_font_t *big = &lv_font_montserrat_28, *small = &lv_font_montserrat_20;
  const int x = CANVAS_X + CANVAS_W + 32, y = CANVAS_Y, subY = 38, listY = 84, valueX = 130;
  const int backX = PANEL_W - 24 - 110, backY = CANVAS_Y, backW = 110;
#else
  const lv_font_t *big = &lv_font_montserrat_20, *small = &lv_font_montserrat_14;
  const int x = CANVAS_X + CANVAS_W + 16, y = CANVAS_Y + 14, subY = 28, listY = 62, valueX = 72;
  const int backX = x, backY = PANEL_H - 76, backW = PANEL_W - x - 16;
#endif
  lv_label_set_text(label(scr, big, 0xFFFFFF, x, y), "BambuHelper " FW_VERSION);
  lv_label_set_text(label(scr, small, 0x9AA5AE, x, y + subY), "Stats for nerds");

  lv_obj_t* names = label(scr, small, 0x9AA5AE, x, y + listY);
  s_values = label(scr, small, 0xFFFFFF, x + valueX, y + listY);
  lv_obj_set_style_text_line_space(names, 6, 0);
  lv_obj_set_style_text_line_space(s_values, 6, 0);
  lv_label_set_text(names, "Screen\nLoop max\nWiFi\nAddress\n" WIFI_CHIP_ROW "\nPrinter\nState\nMQTT\nRAM\nPSRAM\nUptime\nReset\nTouch");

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
  lv_anim_set_values(&a, x, PANEL_W - 24 - 48);
  lv_anim_set_duration(&a, 1600);
  lv_anim_set_reverse_duration(&a, 1600);
  lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
  lv_anim_start(&a);

  lv_obj_t* back = lv_button_create(scr);
  lv_obj_set_pos(back, backX, backY);
  lv_obj_set_size(back, backW, 48);
  lv_obj_add_event_cb(back, backTapped, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* bl = label(back, &lv_font_montserrat_20, 0xFFFFFF, 0, 0);
  lv_label_set_text(bl, "Back");
  lv_obj_center(bl);
  placeClassic();

  s_dot = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_dot);
  lv_obj_remove_flag(s_dot, LV_OBJ_FLAG_CLICKABLE);   // it sits under the finger: must not take the press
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
  lv_display_t* disp = lv_display_create(PANEL_W, PANEL_H);
  lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
  // LVGL draws straight into the two scanned framebuffers and keeps them in
  // step itself. The scan starts on buffer 0, so buffer 1 is drawn first.
  lv_display_set_buffers(disp, panelFbBuffer(1), panelFbBuffer(0),
                         (uint32_t)PANEL_W * PANEL_H * 2, LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_set_flush_cb(disp, flushCb);
  lv_indev_t* indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, indevCb);
  buildScreen();
  s_pages[PAGE_CLASSIC] = s_classic;
  s_pages[PAGE_GAUGES] = gaugesCreate(nameTapped);
  s_pages[PAGE_ERRORS] = errorsCreate(errorsClosed);
  s_pages[PAGE_CLOCK] = clockCreate();
  s_pages[PAGE_MESSAGE] = messageCreate([](int i) { s_button = i; });
  s_pages[PAGE_BREAKOUT] = breakoutCreate();
  if (s_glowBuf) glowBandCreate(PANEL_W, PANEL_H, s_glowBuf);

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
      const int32_t cx = lv_obj_get_x(s_view);
      lv_area_t a = {cx, CANVAS_Y + s_dirtyY0, cx + CANVAS_W - 1, CANVAS_Y + s_dirtyY1};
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
      if (s_nerd) refreshValues();
    }
    if (s_modelNew) {
      s_modelNew = false;
      if (s_page == PAGE_ERRORS) errorsUpdate(s_errors);
      else if (s_page == PAGE_CLOCK) clockUpdate(s_clock);
      else if (s_page == PAGE_MESSAGE) messageUpdate(s_message);
      else if (s_page == PAGE_BREAKOUT) breakoutUpdate(s_clock);
      else gaugesUpdate(s_model, s_plate);
      s_sendingInFrame = s_page == PAGE_MESSAGE && s_message.sending;
    }
    const Page want = s_nerd ? PAGE_CLASSIC : s_page;
    // The canvas is stale while a page of ours is up: have it repainted first.
    static uint32_t askedAt = 0;
    bool ready = true;
    if (want == PAGE_CLASSIC && s_shown != PAGE_CLASSIC) {
      if (!s_toClassic) {
        s_classicFresh = false;
        s_toClassic = true;
        askedAt = now;
      }
      ready = s_classicFresh || now - askedAt > 800;     // loop() may be stuck in a network call
    } else {
      s_toClassic = false;
    }
    if (want != s_shown && ready) {
      s_shown = want;
      s_toClassic = false;
      if (want == PAGE_CLASSIC) placeClassic();      // the background colour may have changed
      lv_screen_load(s_pages[want]);
    }
    if (s_glowBuf) {
      portENTER_CRITICAL(&s_glowMux);
      const GlowLook look = s_glow;
      portEXIT_CRITICAL(&s_glowMux);
      glowBandSet(look);
    }
    if (s_shown == PAGE_BREAKOUT && !s_dark) breakoutTick();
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
  if (!panelFbBegin()) return false;
  s_canvas = (uint16_t*)heap_caps_aligned_calloc(64, 1, (size_t)CANVAS_W * CANVAS_H * 2, MALLOC_CAP_SPIRAM);
  s_plate = (uint16_t*)heap_caps_aligned_calloc(64, 1, (size_t)PLATE_MAX * PLATE_MAX * 2, MALLOC_CAP_SPIRAM);
  s_glowBuf = heap_caps_aligned_calloc(64, 1, glowBandBytes(PANEL_W, PANEL_H), MALLOC_CAP_SPIRAM);   // no glow without it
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
#else
  if (!st.c6[0]) snprintf(st.c6, sizeof(st.c6), "%s rev %u.%u", ESP.getChipModel(), ESP.getChipRevision() / 100, ESP.getChipRevision() % 100);
#endif
  strlcpy(st.printer, isPrinterConfigured(slot) ? printers[slot].config.name : "none", sizeof(st.printer));
  snprintf(st.state, sizeof(st.state), "%s %u%%", s.gcodeState[0] ? s.gcodeState : "-", s.progress);
  st.connected = s.connected;
  st.messages = getMqttDiag(slot).messagesRx;
}

// Builds the model and hands it over. The picture is copied only when it changed.
static bool pushModel(UiMode mode) {
  static UiModel next;
  static uint32_t plateSeen = 0;
  const uint8_t slot = rotState.displayIndex < MAX_PRINTERS ? rotState.displayIndex : 0;
  uiModelFill(next, slot, mode);
  const uint16_t* px = nullptr;
  uint32_t gen = 0;
  const int16_t size = gaugesPlateSize(next);
  const bool job = mode != UI_READY && (mode != UI_DRY || printers[slot].state.printing);
  if (job && size > 0 && size <= PLATE_MAX) {
    const uint16_t bg = (uint16_t)((next.panel >> 8 & 0xF800) | (next.panel >> 5 & 0x07E0) | (next.panel >> 3 & 0x1F));
    if (thumbGet(size, bg, &px, &gen)) {
      gen = gen * MAX_PRINTERS + slot + 1;   // the counter is shared, the picture is not
      next.plateGen = gen;
      next.plateSize = size;
    }
  }
  if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(30)) != pdTRUE) return false;
  if (px && gen != plateSeen) {
    for (int32_t i = 0; i < (int32_t)size * size; i++) s_plate[i] = (uint16_t)(px[i] >> 8 | px[i] << 8);   // sprite bytes are swapped
    plateSeen = gen;
  }
  s_model = next;
  s_modelNew = true;
  s_page = PAGE_GAUGES;
  xSemaphoreGive(s_lock);
  return true;
}

static bool pushClock(Page page) {
  static UiClock next;
  uiClockFill(next);
  if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(30)) != pdTRUE) return false;
  s_clock = next;
  s_modelNew = true;
  s_page = page;
  xSemaphoreGive(s_lock);
  return true;
}

// The plug confirm fires its blocking command only once "Sending..." is up.
static bool pushMessage() {
  static UiMessage next;
  if (!uiMessageFill(next)) return true;
  if (!next.sending) s_sendingShown = false;
  else if (s_sendingShown) powerConfirmMarkSendingDrawn();
  if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(30)) != pdTRUE) return false;
  s_message = next;
  s_modelNew = true;
  s_page = PAGE_MESSAGE;
  xSemaphoreGive(s_lock);
  return true;
}

void uiLvglShowUpload() {
  if (s_ready) pushMessage();
}

static bool pushErrors() {
  static UiErrors next;
  uiErrorsFill(next, rotState.displayIndex < MAX_PRINTERS ? rotState.displayIndex : 0);
  if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(30)) != pdTRUE) return false;
  s_errors = next;
  s_modelNew = true;
  s_page = PAGE_ERRORS;
  xSemaphoreGive(s_lock);
  return true;
}

// Which of our screens stands in for the classic one loop() is on.
static Page pageFor(UiMode* mode) {
  if (uiIsMessage()) return PAGE_MESSAGE;
  if (getScreenState() == SCREEN_HMS) return PAGE_ERRORS;
  if (getScreenState() == SCREEN_CLOCK) return dispSettings.pongClock ? PAGE_BREAKOUT : PAGE_CLOCK;
  switch (getScreenState()) {
    case SCREEN_PRINTING: *mode = UI_PRINT; return PAGE_GAUGES;
    case SCREEN_FINISHED: *mode = UI_DONE;  return PAGE_GAUGES;
    case SCREEN_DRY_PEEK: *mode = UI_DRY;   return PAGE_GAUGES;
    case SCREEN_IDLE: {   // as on the classic screens: an offline printer's drying is old news
      const BambuState& s = printers[rotState.displayIndex < MAX_PRINTERS ? rotState.displayIndex : 0].state;
      *mode = s.connected && s.ams.anyDrying ? UI_DRY : UI_READY;
      return PAGE_GAUGES;
    }
    default:              return PAGE_CLASSIC;
  }
}

bool uiLvglOwnsScreen() { return s_shown != PAGE_CLASSIC && !s_toClassic; }

const uint16_t* uiLvglFrame(int16_t* w, int16_t* h) {
  *w = PANEL_W;
  *h = PANEL_H;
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

  const int button = s_button.exchange(-1);
#if WIFI_VIA_COPROCESSOR
  // The only message with buttons so far: the outdated WiFi chip.
  if (button >= 0 && coprocOfferPending()) {
    if (button == 0) startWifiChipUpdate();
    else coprocOfferDismiss();
  }
#endif
  (void)button;

  uiModelSample();
  s_dark = getScreenState() == SCREEN_OFF || isNightBlackout();
  {
    GlowLook g = {};
    uint16_t c = 0;
    g.active = !s_dark && glowState(&g.style, &g.rainbow, &c, &g.fade);
    g.color = (uint32_t)((c >> 11 & 31) * 255 / 31) << 16 | (uint32_t)((c >> 5 & 63) * 255 / 63) << 8 | (c & 31) * 255 / 31;
    portENTER_CRITICAL(&s_glowMux);
    s_glow = g;
    portEXIT_CRITICAL(&s_glowMux);
  }
  static uint32_t lastModel = 0;
  static ScreenState lastScreen = SCREEN_SPLASH;
  static uint8_t lastSlot = 0;
  UiMode mode = UI_PRINT;
  const Page page = pageFor(&mode);
  if (page != PAGE_CLASSIC) {
    // The hold ring of the plug confirm wants a smoother pace than the rest.
    const uint32_t every = getScreenState() == SCREEN_POWER_CONFIRM ? 40 : 250;
    if (now - lastModel >= every || page != s_page || getScreenState() != lastScreen || rotState.displayIndex != lastSlot) {
      const bool done = page == PAGE_ERRORS ? pushErrors() : page == PAGE_CLOCK || page == PAGE_BREAKOUT ? pushClock(page)
                      : page == PAGE_MESSAGE ? pushMessage() : pushModel(mode);
      if (done) {
        lastModel = now;
        lastScreen = getScreenState();
        lastSlot = rotState.displayIndex;
      }
    }
  } else if (s_page != PAGE_CLASSIC && xSemaphoreTake(s_lock, pdMS_TO_TICKS(30)) == pdTRUE) {
    s_page = PAGE_CLASSIC;
    xSemaphoreGive(s_lock);
  }
  // The classic screen slept while ours was up: repaint it whole, and let the UI
  // switch to it once a frame drawn after the request has been handed over.
  static bool asked = false;
  static uint32_t askedMs = 0;
  const bool toClassic = s_toClassic;
  if (toClassic && !asked) {
    triggerDisplayTransition();
    askedMs = now;
  }
  asked = toClassic;
  // Long enough for a throttled display pass; nothing left to hand over = done.
  const bool repainted = toClassic && now - askedMs > DISPLAY_UPDATE_MS + 50;

  const bool rows = canvas && y0 <= y1;
  const bool status = now - lastStatus >= 2000;
  if (repainted && !rows) s_classicFresh = true;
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
    if (repainted) s_classicFresh = true;
  }
  xSemaphoreGive(s_lock);
  return true;
}

UiTouch uiLvglCanvasTouch() { return s_canvasTouch; }

UiHealth uiLvglHealth() { return s_health; }

#endif  // HAS_UI_LVGL
