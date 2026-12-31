#include "config.h"
#if HAS_UI_LVGL

#include "screen_clock.h"
#include "clock_face.h"
#include "panel_fb.h"
#include <initializer_list>
#include <string.h>

LV_FONT_DECLARE(ui_font_16)
LV_FONT_DECLARE(ui_font_20)
LV_FONT_DECLARE(ui_font_22b)
LV_FONT_DECLARE(ui_font_32)
LV_FONT_DECLARE(ui_font_44)
LV_FONT_DECLARE(ui_font_clock_l)
LV_FONT_DECLARE(ui_font_clock_xl)

static const int W = PANEL_W, H = PANEL_H, CARD_H = 104;
#if UI_1024x600
static const int PAD = 24, GAP = 16, CARD_MAX = 480, CARD_PAD = 20;
#define F_TIME ui_font_clock_xl
#else
static const int PAD = 16, GAP = 10, CARD_MAX = 378, CARD_PAD = 14;
#define F_TIME ui_font_clock_l
#endif
static const int CARD_NARROW = 200;      // below: the time left gets a line of its own

struct Card { lv_obj_t *box, *name, *state, *left, *bar, *fill; };
static struct {
  lv_obj_t *screen, *body, *ampm, *date, *row;
  ClockFace face;
  Card card[UI_CLOCK_PRINTERS];
  int  count;
  bool narrow;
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

lv_obj_t* clockCreate() {
  memset(&ui, 0, sizeof(ui));
  ui.screen = lv_obj_create(nullptr);
  lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);

  // Time and date share what the cards leave, centred.
  ui.body = box(ui.screen, W, H);
  lv_obj_set_flex_flow(ui.body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(ui.body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(ui.body, 28, 0);
  lv_obj_t* line = box(ui.body, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(line, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  clockFaceCreate(ui.face, line, &F_TIME);
  ui.ampm = text(line, &ui_font_44);
  lv_obj_set_style_margin_left(ui.ampm, 20, 0);
  ui.date = text(ui.body, &ui_font_32);

  ui.row = box(ui.screen, W - 2 * PAD, CARD_H);
  lv_obj_set_pos(ui.row, PAD, H - CARD_H - PAD);
  lv_obj_set_flex_flow(ui.row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(ui.row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(ui.row, GAP, 0);
  for (Card& c : ui.card) {
    c.box = box(ui.row, 100, CARD_H);
    lv_obj_set_style_radius(c.box, 14, 0);
    c.name = text(c.box, &ui_font_22b);
    lv_obj_set_pos(c.name, CARD_PAD, 14);
    lv_obj_set_height(c.name, lv_font_get_line_height(&ui_font_22b));
    lv_label_set_long_mode(c.name, LV_LABEL_LONG_MODE_DOTS);
    c.state = text(c.box, &ui_font_20);
    lv_obj_set_pos(c.state, CARD_PAD, 48);
    c.left = text(c.box, &ui_font_20);
    lv_obj_align(c.left, LV_ALIGN_TOP_RIGHT, -CARD_PAD, 16);
    c.bar = box(c.box, 10, 6);
    lv_obj_set_pos(c.bar, CARD_PAD, 82);
    lv_obj_set_style_radius(c.bar, 3, 0);
    c.fill = box(c.bar, 0, 6);
    lv_obj_set_style_radius(c.fill, 3, 0);
  }
  ui.count = -1;
  return ui.screen;
}

void clockUpdate(const UiClock& m) {
  setFill(ui.screen, m.bg);
  clockFaceSet(ui.face, m.time, m.timeColor);
  setText(ui.ampm, m.ampm, m.dateColor);
  show(ui.ampm, m.ampm[0]);
  setText(ui.date, m.date, m.dateColor);
  show(ui.date, m.date[0]);

  const int n = m.count > UI_CLOCK_PRINTERS ? UI_CLOCK_PRINTERS : m.count;
  int w = n ? (W - 2 * PAD - GAP * (n - 1)) / n : 0;
  if (w > CARD_MAX) w = CARD_MAX;
  const bool narrow = n && w < CARD_NARROW;
  if (n != ui.count) {
    ui.count = n;
    lv_obj_set_height(ui.body, n ? H - CARD_H - PAD : H);
    for (int i = 0; i < UI_CLOCK_PRINTERS; i++) {
      show(ui.card[i].box, i < n);
      lv_obj_set_width(ui.card[i].box, w);
      lv_obj_set_width(ui.card[i].bar, w - 2 * CARD_PAD);
      if (narrow == ui.narrow) continue;
      const Card& c = ui.card[i];
      for (lv_obj_t* l : {c.state, c.left}) lv_obj_set_style_text_font(l, narrow ? &ui_font_16 : &ui_font_20, 0);
      lv_obj_set_y(c.name, narrow ? 8 : 14);
      lv_obj_set_y(c.state, narrow ? 40 : 48);
      if (narrow) lv_obj_align(c.left, LV_ALIGN_TOP_LEFT, CARD_PAD, 62);
      else lv_obj_align(c.left, LV_ALIGN_TOP_RIGHT, -CARD_PAD, 16);
      lv_obj_set_y(c.bar, narrow ? 88 : 82);
    }
    ui.narrow = narrow;
  }
  for (int i = 0; i < n; i++) {
    const UiClockPrinter& p = m.printer[i];
    Card& c = ui.card[i];
    setFill(c.box, m.panel);
    const int nw = w - 2 * CARD_PAD - (p.left[0] && !narrow ? 90 : 0);     // the time left shares its line
    if (lv_obj_get_style_width(c.name, LV_PART_MAIN) != nw) lv_obj_set_width(c.name, nw);
    setText(c.name, p.name, m.text);
    setText(c.state, p.state, p.stateColor);
    setText(c.left, p.left, m.dim);
    show(c.bar, p.printing);
    setFill(c.bar, m.track);
    setFill(c.fill, p.stateColor);
    const int fw = (int)((w - 2 * CARD_PAD) * p.progress + 0.5f);
    if (lv_obj_get_style_width(c.fill, LV_PART_MAIN) != fw) lv_obj_set_width(c.fill, fw);
  }
}

#endif  // HAS_UI_LVGL
