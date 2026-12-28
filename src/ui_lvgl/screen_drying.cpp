#include "config.h"
#if HAS_UI_LVGL

#include "screen_drying.h"
#include <string.h>

LV_FONT_DECLARE(ui_font_20)
LV_FONT_DECLARE(ui_font_22)
LV_FONT_DECLARE(ui_font_22b)
LV_FONT_DECLARE(ui_font_32)
LV_FONT_DECLARE(ui_font_54)
LV_FONT_DECLARE(ui_font_icons)

static const int W = 1024, H = 600, PAD = 24, GAP = 16, TOP = 84, IN = 24, CHIP = 26;
static const uint32_t HEAT = 0xFFB020;

struct Card {
  lv_obj_t *box, *heat, *title, *left, *at, *bar, *fill, *temp, *humidity;
  lv_obj_t *chip[UI_TRAYS];
};
static struct {
  lv_obj_t *screen, *printer, *badge;
  Card card[UI_AMS_UNITS];
  int  count;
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

lv_obj_t* dryingCreate() {
  memset(&ui, 0, sizeof(ui));
  ui.screen = lv_obj_create(nullptr);
  lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);
  ui.printer = text(ui.screen, &ui_font_32);
  lv_obj_set_pos(ui.printer, PAD, 24);
  ui.badge = text(ui.screen, &ui_font_22);
  lv_obj_align(ui.badge, LV_ALIGN_TOP_RIGHT, -PAD, 30);

  for (Card& c : ui.card) {
    c.box = box(ui.screen, 100, 100);
    lv_obj_set_style_radius(c.box, 14, 0);
    c.heat = text(c.box, &ui_font_icons);
    lv_obj_set_pos(c.heat, IN, 27);
    c.title = text(c.box, &ui_font_22b);
    lv_obj_set_pos(c.title, IN + 28, 20);
    c.left = text(c.box, &ui_font_54);
    c.at = text(c.box, &ui_font_22);
    c.bar = box(c.box, 10, 10);
    lv_obj_set_style_radius(c.bar, 5, 0);
    c.fill = box(c.bar, 0, 10);
    lv_obj_set_style_radius(c.fill, 5, 0);
    c.temp = text(c.box, &ui_font_20);
    lv_obj_align(c.temp, LV_ALIGN_BOTTOM_LEFT, IN, -18);
    c.humidity = text(c.box, &ui_font_20);
    lv_obj_align(c.humidity, LV_ALIGN_BOTTOM_RIGHT, -IN, -18);
    for (lv_obj_t*& chip : c.chip) {
      chip = box(c.box, CHIP, CHIP);
      lv_obj_set_style_radius(chip, 6, 0);
      lv_obj_set_style_border_color(chip, lv_color_hex(0x4A5359), 0);
      lv_obj_set_style_border_width(chip, 1, 0);
    }
  }
  ui.count = -1;
  return ui.screen;
}

// One card stays compact in the middle, more share the page.
static void place(int n) {
  const int cols = n > 4 ? 3 : n > 1 ? 2 : 1, rows = n > 2 ? 2 : 1;
  const int w = n == 1 ? 600 : (W - 2 * PAD - GAP * (cols - 1)) / cols;
  const int h = rows == 1 ? 320 : (H - TOP - PAD - GAP) / 2;
  const int y0 = rows == 1 ? TOP + (H - TOP - PAD - h) / 2 : TOP;
  const int x0 = n == 1 ? (W - w) / 2 : PAD;
  for (int i = 0; i < UI_AMS_UNITS; i++) {
    Card& c = ui.card[i];
    show(c.box, i < n);
    if (i >= n) continue;
    lv_obj_set_pos(c.box, x0 + i % cols * (w + GAP), y0 + i / cols * (h + GAP));
    lv_obj_set_size(c.box, w, h);
    const int top = rows == 1 ? 86 : 54;
    lv_obj_set_pos(c.left, IN, top);
    lv_obj_set_pos(c.at, IN, top + 66);
    lv_obj_set_pos(c.bar, IN, h - (rows == 1 ? 82 : 66));
    lv_obj_set_width(c.bar, w - 2 * IN);
  }
}

void dryingUpdate(const UiDrying& m) {
  setFill(ui.screen, m.bg);
  setText(ui.printer, m.printer, m.printerColor);
  setText(ui.badge, "Drying", HEAT);
  const int n = m.count > UI_AMS_UNITS ? UI_AMS_UNITS : m.count;
  if (n != ui.count) {
    ui.count = n;
    place(n);
  }
  for (int i = 0; i < n; i++) {
    const UiDryUnit& u = m.unit[i];
    Card& c = ui.card[i];
    setFill(c.box, m.panel);
    setText(c.heat, "\xF3\xB1\xA9\x85", HEAT);
    setText(c.title, u.title, m.text);
    setText(c.left, u.left, HEAT);
    setText(c.at, u.at, m.dim);
    setText(c.temp, u.temp, m.text);
    setText(c.humidity, u.humidity, u.humidityColor);
    show(c.bar, u.progress >= 0);
    setFill(c.bar, m.track);
    setFill(c.fill, HEAT);
    const int full = lv_obj_get_style_width(c.box, LV_PART_MAIN) - 2 * IN;
    const int fw = u.progress <= 0 ? 0 : (int)(full * (u.progress > 1 ? 1 : u.progress) + 0.5f);
    if (lv_obj_get_style_width(c.fill, LV_PART_MAIN) != fw) lv_obj_set_width(c.fill, fw);
    int chips = u.spools > UI_TRAYS ? UI_TRAYS : u.spools;
    if (chips * (CHIP + 6) > full - 140) chips = 0;      // no room beside the title
    for (int k = 0; k < UI_TRAYS; k++) {
      show(c.chip[k], k < chips);
      if (k >= chips) continue;
      setFill(c.chip[k], u.spool[k]);
      lv_obj_set_pos(c.chip[k], full + IN - (chips - k) * (CHIP + 6) + 6, 20);
    }
  }
}

#endif  // HAS_UI_LVGL
