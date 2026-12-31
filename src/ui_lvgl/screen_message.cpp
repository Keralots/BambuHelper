#include "config.h"
#if HAS_UI_LVGL

#include "screen_message.h"
#include "panel_fb.h"
#include <initializer_list>
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(ui_font_16)
LV_FONT_DECLARE(ui_font_20)
LV_FONT_DECLARE(ui_font_22)
LV_FONT_DECLARE(ui_font_32)
LV_FONT_DECLARE(ui_font_44)
LV_FONT_DECLARE(ui_font_clock)

static const int W = PANEL_W, H = PANEL_H;
#if UI_1024x600
static const int QR = 280, QUIET = 24, SIDE_PAD = 72, BAR_W = 560, RING = 190;
#define F_LINE ui_font_22
#else
static const int QR = 222, QUIET = 18, SIDE_PAD = 28, BAR_W = 460, RING = 164;
#define F_LINE ui_font_20
#endif
static const int SIDE = QR + 2 * QUIET;

static struct {
  lv_obj_t *screen, *body, *title, *big, *digits, *art, *spinner, *bar, *fill, *ring, *pct;
  lv_obj_t *line[UI_MESSAGE_LINES], *side, *qr, *hint;
  lv_obj_t *buttons, *button[UI_MESSAGE_BUTTONS], *caption[UI_MESSAGE_BUTTONS];
  void    (*onButton)(int);
  char      code[160];
} ui;

static lv_obj_t* box(lv_obj_t* parent, int w, int h) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_size(o, w, h);
  return o;
}

static lv_obj_t* text(lv_obj_t* parent, const lv_font_t* font) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_label_set_text(l, "");
  return l;
}

static void show(lv_obj_t* o, bool on) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != on) return;
  if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void setText(lv_obj_t* l, const char* t, uint32_t color) {
  if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
  const lv_color_t c = lv_color_hex(color);
  if (!lv_color_eq(lv_obj_get_style_text_color(l, LV_PART_MAIN), c)) lv_obj_set_style_text_color(l, c, 0);
  show(l, t[0]);
}

static void setBg(lv_obj_t* o, uint32_t color) {
  const lv_color_t c = lv_color_hex(color);
  if (lv_obj_get_style_bg_opa(o, LV_PART_MAIN) == LV_OPA_COVER && lv_color_eq(lv_obj_get_style_bg_color(o, LV_PART_MAIN), c)) return;
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, c, 0);
}

static void setArcColor(lv_obj_t* arc, uint32_t color, lv_part_t part) {
  const lv_color_t c = lv_color_hex(color);
  if (!lv_color_eq(lv_obj_get_style_arc_color(arc, part), c)) lv_obj_set_style_arc_color(arc, c, part);
}

static void spinCb(void* arc, int32_t deg) { lv_arc_set_rotation((lv_obj_t*)arc, deg); }

static void buttonTapped(lv_event_t* e) { ui.onButton((int)(intptr_t)lv_event_get_user_data(e)); }

lv_obj_t* messageCreate(void (*onButton)(int)) {
  memset(&ui, 0, sizeof(ui));
  ui.onButton = onButton;
  ui.screen = lv_obj_create(nullptr);
  lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);

  ui.body = box(ui.screen, W, H);
  lv_obj_set_flex_flow(ui.body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(ui.body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  ui.title = text(ui.body, &ui_font_32);
  ui.big = text(ui.body, &ui_font_44);
  ui.digits = text(ui.body, &ui_font_clock);
  ui.art = box(ui.body, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  // Not lv_spinner: the start of its arc overtakes the end when the arc is short.
  ui.spinner = lv_arc_create(ui.art);
  lv_obj_remove_style_all(ui.spinner);
  lv_obj_remove_flag(ui.spinner, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(ui.spinner, 96, 96);
  lv_arc_set_bg_angles(ui.spinner, 0, 360);
  lv_arc_set_angles(ui.spinner, 0, 90);
  lv_anim_t spin;
  lv_anim_init(&spin);
  lv_anim_set_var(&spin, ui.spinner);
  lv_anim_set_exec_cb(&spin, spinCb);
  lv_anim_set_values(&spin, 0, 360);
  lv_anim_set_duration(&spin, 1200);
  lv_anim_set_repeat_count(&spin, LV_ANIM_REPEAT_INFINITE);
  lv_anim_start(&spin);
  ui.bar = box(ui.art, BAR_W, 20);
  lv_obj_set_style_radius(ui.bar, 10, 0);
  ui.fill = box(ui.bar, 0, 20);
  lv_obj_set_style_radius(ui.fill, 10, 0);
  ui.ring = lv_arc_create(ui.art);
  lv_obj_remove_style_all(ui.ring);
  lv_obj_remove_flag(ui.ring, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(ui.ring, RING, RING);
  lv_arc_set_bg_angles(ui.ring, 0, 360);
  lv_arc_set_rotation(ui.ring, 270);
  for (lv_obj_t* a : {ui.spinner, ui.ring})
    for (lv_part_t p : {(lv_part_t)LV_PART_MAIN, (lv_part_t)LV_PART_INDICATOR}) {
      lv_obj_set_style_arc_width(a, a == ui.ring ? 26 : 12, p);
      lv_obj_set_style_arc_opa(a, LV_OPA_COVER, p);
    }
  ui.pct = text(ui.body, &ui_font_44);
  for (lv_obj_t*& l : ui.line) l = text(ui.body, &F_LINE);
  for (lv_obj_t* l : {ui.big, ui.digits, ui.art, ui.pct}) lv_obj_set_style_margin_top(l, 20, 0);
  lv_obj_set_style_margin_top(ui.line[0], 26, 0);
  for (int i = 1; i < UI_MESSAGE_LINES; i++) lv_obj_set_style_margin_top(ui.line[i], 8, 0);
  ui.buttons = box(ui.body, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(ui.buttons, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(ui.buttons, 24, 0);
  lv_obj_set_style_margin_top(ui.buttons, 40, 0);
  for (int i = 0; i < UI_MESSAGE_BUTTONS; i++) {
    lv_obj_t* b = ui.button[i] = lv_button_create(ui.buttons);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 260, 76);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_opa(b, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_add_event_cb(b, buttonTapped, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    ui.caption[i] = text(b, &ui_font_22);
    lv_obj_center(ui.caption[i]);
  }

  ui.side = box(ui.screen, SIDE, LV_SIZE_CONTENT);
  lv_obj_align(ui.side, LV_ALIGN_RIGHT_MID, -SIDE_PAD, 0);
  lv_obj_set_flex_flow(ui.side, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(ui.side, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(ui.side, 16, 0);
  ui.qr = lv_qrcode_create(ui.side);
  lv_qrcode_set_size(ui.qr, QR);
  lv_qrcode_set_dark_color(ui.qr, lv_color_black());
  lv_qrcode_set_light_color(ui.qr, lv_color_white());
  lv_obj_set_style_border_color(ui.qr, lv_color_white(), 0);
  lv_obj_set_style_border_width(ui.qr, QUIET, 0);
  ui.hint = text(ui.side, &ui_font_16);
  return ui.screen;
}

void messageUpdate(const UiMessage& m) {
  setBg(ui.screen, m.bg);
  setText(ui.title, m.title, m.titleColor);
  setText(ui.big, m.digits ? "" : m.big, m.bigColor);
  setText(ui.digits, m.digits ? m.big : "", m.bigColor);
  for (int i = 0; i < UI_MESSAGE_LINES; i++) setText(ui.line[i], m.line[i], m.lineColor[i]);

  show(ui.art, m.art != UI_ART_NONE);
  show(ui.spinner, m.art == UI_ART_SPINNER);
  show(ui.bar, m.art == UI_ART_BAR);
  show(ui.ring, m.art == UI_ART_RING);
  setArcColor(ui.spinner, m.track, LV_PART_MAIN);
  setArcColor(ui.spinner, m.accent, LV_PART_INDICATOR);
  setArcColor(ui.ring, m.track, LV_PART_MAIN);
  setArcColor(ui.ring, m.accent, LV_PART_INDICATOR);
  setBg(ui.bar, m.track);
  setBg(ui.fill, m.accent);
  const float v = m.value < 0 ? 0 : m.value > 1 ? 1 : m.value;
  const int w = (int)(BAR_W * v + 0.5f), deg = (int)(360 * v + 0.5f);
  if (lv_obj_get_style_width(ui.fill, LV_PART_MAIN) != w) lv_obj_set_width(ui.fill, w);
  if (lv_arc_get_angle_end(ui.ring) != deg) lv_arc_set_angles(ui.ring, 0, deg);
  lv_obj_set_style_arc_opa(ui.ring, deg ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_INDICATOR);
  char b[8] = "";
  if (m.art == UI_ART_BAR) snprintf(b, sizeof(b), "%d%%", (int)(v * 100 + 0.5f));
  setText(ui.pct, b, m.text);

  bool any = false;
  for (int i = 0; i < UI_MESSAGE_BUTTONS; i++) {
    any = any || m.button[i][0];
    show(ui.button[i], m.button[i][0]);
    setBg(ui.button[i], i ? m.track : m.accent);
    setText(ui.caption[i], m.button[i], i ? m.text : 0xFFFFFF);
  }
  show(ui.buttons, any);

  // With a code the text moves to the left of it.
  const int bodyW = m.qr[0] ? W - SIDE - SIDE_PAD : W;
  if (lv_obj_get_style_width(ui.body, LV_PART_MAIN) != bodyW) lv_obj_set_width(ui.body, bodyW);
  show(ui.side, m.qr[0]);
  setText(ui.hint, m.qrHint, m.dim);
  if (m.qr[0] && strcmp(ui.code, m.qr)) {
    snprintf(ui.code, sizeof(ui.code), "%s", m.qr);
    lv_qrcode_update(ui.qr, m.qr, (uint32_t)strlen(m.qr));
  }
}

bool messageOwnsTouch(int16_t x, int16_t y) {
  if (lv_obj_has_flag(ui.buttons, LV_OBJ_FLAG_HIDDEN)) return false;
  for (lv_obj_t* b : ui.button) {
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    if (!lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN) && x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2) return true;
  }
  return false;
}

#endif  // HAS_UI_LVGL
