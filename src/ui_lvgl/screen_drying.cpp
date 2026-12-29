#include "config.h"
#if HAS_UI_LVGL

#include "screen_drying.h"
#include <initializer_list>
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(ui_font_20)
LV_FONT_DECLARE(ui_font_22)
LV_FONT_DECLARE(ui_font_22b)
LV_FONT_DECLARE(ui_font_32)
LV_FONT_DECLARE(ui_font_44)
LV_FONT_DECLARE(ui_font_54)
LV_FONT_DECLARE(ui_font_icons)

static const int GAP = 8;
static const uint32_t HEAT = 0xFFB020, WARM = 0xFF7D00;

struct Card {
  lv_obj_t *box, *arc, *heat, *title, *left, *total, *at, *bar, *fill, *temp, *humidity, *tempName, *humidityName;
};
static struct {
  lv_obj_t* area;
  Card card[UI_AMS_UNITS];
  int  w, h, count;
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

static void setText(lv_obj_t* l, const char* t, uint32_t color) {
  if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
  const lv_color_t c = lv_color_hex(color);
  if (!lv_color_eq(lv_obj_get_style_text_color(l, LV_PART_MAIN), c)) lv_obj_set_style_text_color(l, c, 0);
}

static void setFill(lv_obj_t* o, uint32_t color) {
  const lv_color_t c = lv_color_hex(color);
  if (lv_obj_get_style_bg_opa(o, LV_PART_MAIN) == LV_OPA_COVER && lv_color_eq(lv_obj_get_style_bg_color(o, LV_PART_MAIN), c)) return;
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, c, 0);
}

static void show(lv_obj_t* o, bool on) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != on) return;
  if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

void dryingCreate(lv_obj_t* screen, int x, int y, int w, int h) {
  memset(&ui, 0, sizeof(ui));
  ui.w = w;
  ui.h = h;
  ui.area = box(screen, w, h);
  lv_obj_set_pos(ui.area, x, y);
  for (Card& c : ui.card) {
    c.box = box(ui.area, 100, 100);
    lv_obj_set_style_radius(c.box, 14, 0);
    c.arc = lv_arc_create(c.box);
    lv_obj_remove_style_all(c.arc);
    lv_obj_remove_flag(c.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_bg_angles(c.arc, 150, 30);
    lv_arc_set_range(c.arc, 0, 1000);
    lv_obj_set_style_arc_color(c.arc, lv_color_hex(HEAT), LV_PART_INDICATOR);
    for (lv_part_t part : {LV_PART_MAIN, LV_PART_INDICATOR}) lv_obj_set_style_arc_rounded(c.arc, false, part);
    c.heat = text(c.box, &ui_font_icons);
    c.title = text(c.box, &ui_font_22b);
    c.left = text(c.box, &ui_font_54);
    c.total = text(c.box, &ui_font_22);
    c.at = text(c.box, &ui_font_22);
    c.bar = box(c.box, 10, 10);
    lv_obj_set_style_radius(c.bar, 5, 0);
    c.fill = box(c.bar, 0, 10);
    lv_obj_set_style_radius(c.fill, 5, 0);
    c.tempName = text(c.box, &ui_font_20);
    c.temp = text(c.box, &ui_font_44);
    c.humidityName = text(c.box, &ui_font_20);
    c.humidity = text(c.box, &ui_font_44);
  }
  ui.count = -1;
  show(ui.area, false);
}

// Label with its anchor: x is the left edge, the middle or the right edge.
static void put(lv_obj_t* l, const lv_font_t* f, lv_text_align_t a, int x, int y) {
  static const int LW = 320;
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_width(l, LW);
  lv_obj_set_style_text_align(l, a, 0);
  lv_obj_set_pos(l, a == LV_TEXT_ALIGN_LEFT ? x : a == LV_TEXT_ALIGN_CENTER ? x - LW / 2 : x - LW, y);
}

static void putArc(lv_obj_t* arc, int cx, int cy, int r, int width) {
  lv_obj_set_size(arc, 2 * r, 2 * r);
  lv_obj_set_pos(arc, cx - r, cy - r);
  for (lv_part_t part : {LV_PART_MAIN, LV_PART_INDICATOR}) lv_obj_set_style_arc_width(arc, width, part);
}

// One unit gets the whole area, two a card each, more a row each.
static void place(int n) {
  const lv_text_align_t L = LV_TEXT_ALIGN_LEFT, C = LV_TEXT_ALIGN_CENTER, R = LV_TEXT_ALIGN_RIGHT;
  // Alone it leaves the line below free: the screen writes the end time there.
  const int h = n <= 1 ? ui.h - 62 : (ui.h - GAP * (n - 1)) / n, w = ui.w;
  for (int i = 0; i < UI_AMS_UNITS; i++) {
    Card& c = ui.card[i];
    show(c.box, i < n);
    if (i >= n) continue;
    lv_obj_set_pos(c.box, 0, i * (h + GAP));
    lv_obj_set_size(c.box, w, h);
    for (lv_obj_t* o : {c.tempName, c.humidityName, c.arc}) show(o, n <= 2);
    show(c.bar, n > 2);
    show(c.heat, n != 2);
    show(c.at, n > 1 && n < 5);        // alone it is the large line below; no room among five
    if (n == 1) {
      putArc(c.arc, 202, 194, 162, 24);
      lv_obj_set_pos(c.heat, 193, 96);
      put(c.left, &ui_font_54, C, 202, 130);
      put(c.total, &ui_font_22, C, 202, 200);
      put(c.title, &ui_font_22b, C, 202, 282);
      put(c.tempName, &ui_font_22, L, 404, 62);
      put(c.temp, &ui_font_54, L, 404, 88);
      put(c.humidityName, &ui_font_22, L, 404, 190);
      put(c.humidity, &ui_font_54, L, 404, 216);
    } else if (n == 2) {
      putArc(c.arc, 118, 118, 94, 16);
      put(c.total, &ui_font_44, C, 118, 88);
      put(c.title, &ui_font_22b, C, 118, 176);
      put(c.left, &ui_font_54, L, 246, 14);
      put(c.at, &ui_font_22, L, 246, 84);
      put(c.tempName, &ui_font_20, L, 246, 134);
      put(c.temp, &ui_font_32, L, 246, 162);
      put(c.humidityName, &ui_font_20, L, 416, 134);
      put(c.humidity, &ui_font_32, L, 416, 162);
    } else {
      const bool tight = n > 4;        // name and time side by side
      const int top = tight ? (h - 62) / 2 : (h - 98) / 3, mid = tight ? top - 6 : top + 30;
      lv_obj_set_pos(c.heat, 20, top + 6);
      put(c.title, &ui_font_22b, L, 50, top);
      put(c.at, &ui_font_20, R, w - 20, top + 2);
      put(c.left, tight ? &ui_font_32 : h > 130 ? &ui_font_44 : &ui_font_32, L, tight ? 210 : 20, mid);
      put(c.temp, &ui_font_32, R, 470, tight ? mid : mid + (h > 130 ? 8 : 0));
      put(c.humidity, &ui_font_32, R, w - 20, tight ? mid : mid + (h > 130 ? 8 : 0));
      lv_obj_set_pos(c.bar, 20, h - (tight ? 20 : 24));
      lv_obj_set_width(c.bar, w - 40);
    }
  }
}

void dryingUpdate(const UiModel& m) {
  const bool on = m.mode == UI_DRY;
  show(ui.area, on);
  if (!on) return;
  const int n = m.dryCount > UI_AMS_UNITS ? UI_AMS_UNITS : m.dryCount;
  if (n != ui.count) {
    ui.count = n;
    place(n);
  }
  for (int i = 0; i < n; i++) {
    const UiDryUnit& u = m.dry[i];
    Card& c = ui.card[i];
    const float p = u.progress < 0 ? 0 : u.progress > 1 ? 1 : u.progress;
    setFill(c.box, n == 1 ? m.bg : m.panel);
    setText(c.heat, "\xF3\xB1\xA9\x85", HEAT);
    setText(c.title, u.title, HEAT);
    setText(c.left, u.left, m.text);
    setText(c.at, u.at, n == 2 ? HEAT : m.dim);
    char b[16];
    snprintf(b, sizeof(b), "%d%%", (int)(p * 100 + 0.5f));
    setText(c.total, n > 2 || u.progress < 0 ? "" : n == 2 ? b : u.total, n == 2 ? m.text : m.dim);
    setText(c.tempName, u.temp[0] ? "Temperature" : "", m.dim);
    setText(c.temp, u.temp, WARM);
    setText(c.humidityName, u.humidity[0] ? "Humidity" : "", m.dim);
    setText(c.humidity, u.humidity, u.humidityColor);
    if (n <= 2) {
      const lv_color_t track = lv_color_hex(m.track);
      if (!lv_color_eq(lv_obj_get_style_arc_color(c.arc, LV_PART_MAIN), track)) lv_obj_set_style_arc_color(c.arc, track, LV_PART_MAIN);
      const int v = (int)(p * 1000 + 0.5f);
      if (lv_arc_get_value(c.arc) != v) lv_arc_set_value(c.arc, v);
      continue;
    }
    show(c.bar, u.progress >= 0);
    setFill(c.bar, m.track);
    setFill(c.fill, HEAT);
    const int fw = (int)((ui.w - 40) * p + 0.5f);
    if (lv_obj_get_style_width(c.fill, LV_PART_MAIN) != fw) lv_obj_set_width(c.fill, fw);
  }
}

#endif  // HAS_UI_LVGL
