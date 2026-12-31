#include "config.h"
#if HAS_UI_LVGL

#include "screen_errors.h"
#include "panel_fb.h"
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(ui_font_16)
LV_FONT_DECLARE(ui_font_16b)
LV_FONT_DECLARE(ui_font_20)
LV_FONT_DECLARE(ui_font_22)
LV_FONT_DECLARE(ui_font_22b)
LV_FONT_DECLARE(ui_font_32)

#if UI_1024x600
static const int LIST_X = 24, LIST_Y = 88, LIST_H = PANEL_H - LIST_Y - 20, LIST_W = 712;
static const int SIDE_X = 760, SIDE_W = 240, QR = 200, HEAD_Y = 22, CLOSE_Y = 18, CLOSE_H = 56, ALONE_PAD = 24;
#define F_TEXT ui_font_22
#else
static const int LIST_X = 16, LIST_Y = 70, LIST_H = PANEL_H - LIST_Y - 12, LIST_W = 552;
static const int SIDE_X = 590, SIDE_W = 194, QR = 154, HEAD_Y = 11, CLOSE_Y = 10, CLOSE_H = 50, ALONE_PAD = 18;
#define F_TEXT ui_font_20
#endif

static struct {
  void (*onClose)();
  lv_obj_t *screen, *title, *printer, *close, *list, *side, *qr;
  char     url[48];
  uint32_t shown;          // hash of what the list holds
} ui;

static lv_obj_t* box(lv_obj_t* parent, int w, int h) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_size(o, w, h);
  return o;
}

static lv_obj_t* text(lv_obj_t* parent, const lv_font_t* font, uint32_t color, const char* t) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_label_set_text(l, t);
  return l;
}

static uint32_t hashOf(const UiErrors& m) {
  uint32_t h = 2166136261u;
  auto add = [&h](const char* s) { for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u; h = (h ^ 0xFF) * 16777619u; };
  add(m.printer);
  for (int i = 0; i < m.count; i++) { add(m.item[i].code); add(m.item[i].text ? m.item[i].text : ""); h ^= m.item[i].color; }
  return (h ^ m.count ^ (uint32_t)m.more << 8 ^ m.bg) | 1;
}

static void addCard(const UiErrors& m, const UiError& e) {
  const bool alone = m.count == 1;
  lv_obj_t* card = box(ui.list, LIST_W, LV_SIZE_CONTENT);
  lv_obj_set_style_radius(card, 14, 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(card, lv_color_hex(m.panel), 0);
  lv_obj_set_style_pad_all(card, alone ? ALONE_PAD : ALONE_PAD * 3 / 4, 0);
  lv_obj_set_style_pad_row(card, alone ? 20 : 12, 0);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);

  lv_obj_t* head = box(card, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  const int lum = (int)(((e.color >> 16 & 0xFF) * 299 + (e.color >> 8 & 0xFF) * 587 + (e.color & 0xFF) * 114) / 1000);
  lv_obj_t* tag = text(head, &ui_font_16b, lum > 140 ? 0x141414 : 0xFFFFFF, e.label);
  lv_obj_set_style_bg_opa(tag, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(tag, lv_color_hex(e.color), 0);
  lv_obj_set_style_radius(tag, 8, 0);
  lv_obj_set_style_pad_hor(tag, 12, 0);
  lv_obj_set_style_pad_ver(tag, 5, 0);
  text(head, &F_TEXT, m.dim, e.code);

  lv_obj_t* t = text(card, alone ? &ui_font_32 : &F_TEXT, m.text, e.text ? e.text : "");
  lv_obj_set_width(t, lv_pct(100));
  lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
  if (alone) lv_obj_set_style_text_line_space(t, 4, 0);
}

static void closeTapped(lv_event_t*) { if (ui.onClose) ui.onClose(); }

lv_obj_t* errorsCreate(void (*onClose)()) {
  memset(&ui, 0, sizeof(ui));
  ui.onClose = onClose;
  ui.screen = lv_obj_create(nullptr);
  lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t* head = box(ui.screen, LIST_W, 48);
  lv_obj_set_pos(head, LIST_X, HEAD_Y);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(head, 20, 0);
  ui.title = text(head, &ui_font_32, 0xFFFFFF, "");
  ui.printer = text(head, &ui_font_22, 0xFFFFFF, "");
  lv_obj_set_flex_grow(ui.printer, 1);
  lv_obj_set_height(ui.printer, lv_font_get_line_height(&ui_font_22));
  lv_label_set_long_mode(ui.printer, LV_LABEL_LONG_MODE_DOTS);

  ui.close = lv_button_create(ui.screen);
  lv_obj_remove_style_all(ui.close);
  lv_obj_set_pos(ui.close, SIDE_X, CLOSE_Y);
  lv_obj_set_size(ui.close, SIDE_W, CLOSE_H);
  lv_obj_set_style_radius(ui.close, 14, 0);
  lv_obj_set_style_bg_opa(ui.close, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_opa(ui.close, LV_OPA_60, LV_STATE_PRESSED);
  lv_obj_add_event_cb(ui.close, closeTapped, LV_EVENT_CLICKED, nullptr);
  lv_obj_center(text(ui.close, &ui_font_22b, 0xFFFFFF, "Close"));

  ui.list = box(ui.screen, LIST_W + 14, LIST_H);     // the scrollbar runs beside the cards
  lv_obj_set_pos(ui.list, LIST_X, LIST_Y);
  lv_obj_add_flag(ui.list, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_scroll_dir(ui.list, LV_DIR_VER);
  lv_obj_set_flex_flow(ui.list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(ui.list, 12, 0);
  lv_obj_set_style_width(ui.list, 6, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(ui.list, LV_OPA_50, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(ui.list, lv_color_hex(0xFFFFFF), LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(ui.list, 3, LV_PART_SCROLLBAR);

  ui.side = box(ui.screen, SIDE_W, LV_SIZE_CONTENT);
  lv_obj_set_pos(ui.side, SIDE_X, LIST_Y);
  lv_obj_add_flag(ui.side, LV_OBJ_FLAG_HIDDEN);    // until there is an address to scan
  lv_obj_set_flex_flow(ui.side, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(ui.side, 16, 0);
  ui.qr = lv_qrcode_create(ui.side);
  lv_qrcode_set_size(ui.qr, QR);
  lv_qrcode_set_dark_color(ui.qr, lv_color_black());
  lv_qrcode_set_light_color(ui.qr, lv_color_white());
  lv_obj_set_style_border_color(ui.qr, lv_color_white(), 0);     // the quiet zone
  lv_obj_set_style_border_width(ui.qr, 20, 0);
  lv_obj_t* hint = text(ui.side, &ui_font_16, 0xFFFFFF, UI_1024x600 ? "Scan to open these errors\nin the portal." : "Scan to open these\nerrors in the portal.");
  lv_obj_set_style_text_line_space(hint, 4, 0);
  return ui.screen;
}

void errorsUpdate(const UiErrors& m) {
  const uint32_t h = hashOf(m);
  if (h != ui.shown) {
    ui.shown = h;
    lv_obj_set_style_bg_color(ui.screen, lv_color_hex(m.bg), 0);
    lv_obj_set_style_bg_color(ui.close, lv_color_hex(m.button), 0);
    lv_label_set_text(ui.title, m.count > 1 ? "Printer errors" : "Printer error");
    lv_obj_set_style_text_color(ui.title, lv_color_hex(m.count ? m.item[0].color : m.text), 0);
    lv_label_set_text(ui.printer, m.printer);
    lv_obj_set_style_text_color(ui.printer, lv_color_hex(m.dim), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(ui.side, 1), lv_color_hex(m.dim), 0);
    lv_obj_clean(ui.list);
    for (int i = 0; i < m.count; i++) addCard(m, m.item[i]);
    if (m.more) {
      char b[32];
      snprintf(b, sizeof(b), "+%u more in the portal", m.more);
      text(ui.list, &ui_font_16, m.dim, b);
    }
    lv_obj_scroll_to_y(ui.list, 0, LV_ANIM_OFF);
  }
  if (strcmp(ui.url, m.url)) {
    snprintf(ui.url, sizeof(ui.url), "%s", m.url);
    if (m.url[0]) {
      lv_qrcode_update(ui.qr, m.url, (uint32_t)strlen(m.url));
      lv_obj_remove_flag(ui.side, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(ui.side, LV_OBJ_FLAG_HIDDEN);
    }
  }
}

bool errorsOwnsTouch(int16_t x, int16_t y) {
  if (x >= SIDE_X && x < SIDE_X + SIDE_W && y < LIST_Y - 8) return true;
  const bool scrolls = lv_obj_get_scroll_bottom(ui.list) > 0 || lv_obj_get_scroll_top(ui.list) > 0;
  return scrolls && x >= LIST_X && x < LIST_X + LIST_W && y >= LIST_Y;
}

#endif  // HAS_UI_LVGL
