#include "config.h"
#if HAS_UI_LVGL

#include "screen_drying.h"
#include "panel_fb.h"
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

// Text positions: x, y. ALONE = one unit on the whole area, PAIR = one of two cards.
struct At { int x, y; };
#if UI_1024x600
static const int GAP = 8, REST_H = 62;
static const int ALONE_X = 202, ALONE_Y = 194, ALONE_R = 162, ALONE_T = 24;
static const int PAIR_X = 118, PAIR_Y = 118, PAIR_R = 86, PAIR_T = 14;      // as large as a gauge
static const At A_HEAT = {193, 96}, A_LEFT = {202, 130}, A_TOTAL = {202, 200}, A_TITLE = {202, 282};
static const At A_TEMP_N = {404, 62}, A_TEMP = {404, 88}, A_HUM_N = {404, 190}, A_HUM = {404, 216};
static const At P_TOTAL = {118, 88}, P_TITLE = {118, 176}, P_LEFT = {246, 14}, P_AT = {246, 84};
static const At P_TEMP_N = {246, 134}, P_TEMP = {246, 162}, P_HUM_N = {416, 134}, P_HUM = {416, 162};
static const int TIGHT_FROM = 5, TIGHT_LEFT_X = 210, ROW_TEMP_X = 470, ROW_VALUE_DY = 0;
#define F_ALONE  ui_font_54
#define F_SMALL  ui_font_22
#define F_PAIR   ui_font_54
#define F_TOTAL  ui_font_44
#define F_VALUE  ui_font_32
#else
static const int GAP = 6, REST_H = 58;
static const int ALONE_X = 150, ALONE_Y = 158, ALONE_R = 132, ALONE_T = 20;
static const int PAIR_X = 88, PAIR_Y = 94, PAIR_R = 72, PAIR_T = 12;
static const At A_HEAT = {141, 74}, A_LEFT = {150, 108}, A_TOTAL = {150, 164}, A_TITLE = {150, 228};
static const At A_TEMP_N = {318, 50}, A_TEMP = {318, 74}, A_HUM_N = {318, 158}, A_HUM = {318, 182};
static const At P_TOTAL = {88, 68}, P_TITLE = {88, 142}, P_LEFT = {186, 8}, P_AT = {186, 64};
static const At P_TEMP_N = {186, 104}, P_TEMP = {186, 128}, P_HUM_N = {332, 104}, P_HUM = {332, 128};
static const int TIGHT_FROM = 4, TIGHT_LEFT_X = 172, ROW_TEMP_X = 380, ROW_VALUE_DY = 6;
#define F_ALONE  ui_font_44
#define F_SMALL  ui_font_20
#define F_PAIR   ui_font_44
#define F_TOTAL  ui_font_32
#define F_VALUE  ui_font_22b
#endif
static const uint32_t HEAT = 0xFFB020, WARM = 0xFF7D00;

struct Card {
  lv_obj_t *box, *heat, *title, *left, *total, *at, *bar, *fill, *temp, *humidity, *tempName, *humidityName;
};
static struct {
  lv_obj_t* area;
  Ring ring[DRYING_RINGS];          // the large one of a single unit, then two small ones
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
    const int i = (int)(&c - ui.card);
    if (i == 0) ringCreate(ui.ring[0], c.box, ALONE_X, ALONE_Y, ALONE_R, ALONE_T);
    if (i < 2) ringCreate(ui.ring[1 + i], c.box, PAIR_X, PAIR_Y, PAIR_R, PAIR_T);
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

static void put(lv_obj_t* l, const lv_font_t* f, lv_text_align_t a, At p) { put(l, f, a, p.x, p.y); }

// One unit gets the whole area, two a card each, more a row each.
static void place(int n) {
  const lv_text_align_t L = LV_TEXT_ALIGN_LEFT, C = LV_TEXT_ALIGN_CENTER, R = LV_TEXT_ALIGN_RIGHT;
  // Alone it leaves the line below free: the screen writes the end time there.
  const int h = n <= 1 ? ui.h - REST_H : (ui.h - GAP * (n - 1)) / n, w = ui.w;
  show(ui.ring[0].img, n == 1);
  for (int i = 1; i < DRYING_RINGS; i++) show(ui.ring[i].img, n == 2);
  for (int i = 0; i < UI_AMS_UNITS; i++) {
    Card& c = ui.card[i];
    show(c.box, i < n);
    if (i >= n) continue;
    lv_obj_set_pos(c.box, 0, i * (h + GAP));
    lv_obj_set_size(c.box, w, h);
    for (lv_obj_t* o : {c.tempName, c.humidityName}) show(o, n <= 2);
    show(c.bar, n > 2);
    show(c.heat, n != 2);
    show(c.at, n > 1 && n < TIGHT_FROM);   // alone it is the large line below; no room among many
    if (n == 1) {
      lv_obj_set_pos(c.heat, A_HEAT.x, A_HEAT.y);
      put(c.left, &F_ALONE, C, A_LEFT);
      put(c.total, &F_SMALL, C, A_TOTAL);
      put(c.title, &ui_font_22b, C, A_TITLE);
      put(c.tempName, &F_SMALL, L, A_TEMP_N);
      put(c.temp, &F_ALONE, L, A_TEMP);
      put(c.humidityName, &F_SMALL, L, A_HUM_N);
      put(c.humidity, &F_ALONE, L, A_HUM);
    } else if (n == 2) {
      put(c.total, &F_TOTAL, C, P_TOTAL);
      put(c.title, &ui_font_22b, C, P_TITLE);
      put(c.left, &F_PAIR, L, P_LEFT);
      put(c.at, &F_SMALL, L, P_AT);
      put(c.tempName, &ui_font_20, L, P_TEMP_N);
      put(c.temp, &ui_font_32, L, P_TEMP);
      put(c.humidityName, &ui_font_20, L, P_HUM_N);
      put(c.humidity, &ui_font_32, L, P_HUM);
    } else {
      const bool tight = n >= TIGHT_FROM;        // name and time side by side
      const int top = tight ? (h - 62) / 2 : (h - 98) / 3, mid = tight ? top - 6 : top + 30;
      lv_obj_set_pos(c.heat, 20, top + 6);
      put(c.title, &ui_font_22b, L, 50, top);
      put(c.at, &ui_font_20, R, w - 20, top + 2);
      put(c.left, tight ? &ui_font_32 : h > 130 ? &ui_font_44 : &ui_font_32, L, tight ? TIGHT_LEFT_X : 20, mid);
      put(c.temp, &F_VALUE, R, ROW_TEMP_X, ROW_VALUE_DY + (tight ? mid : mid + (h > 130 ? 8 : 0)));
      put(c.humidity, &F_VALUE, R, w - 20, ROW_VALUE_DY + (tight ? mid : mid + (h > 130 ? 8 : 0)));
      lv_obj_set_pos(c.bar, 20, h - (tight ? 20 : 24));
      lv_obj_set_width(c.bar, w - 40);
    }
  }
}

Ring& dryingRing(int i) { return ui.ring[i]; }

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
      Ring& r = ui.ring[n == 1 ? 0 : 1 + i];
      ringColors(r, n == 1 ? m.bg : m.panel, m.track, HEAT);
      ringSet(r, (int)(p * 240 + 0.5f));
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
