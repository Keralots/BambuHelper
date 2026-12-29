// Before the guard: LVGL's own headers decide whether this file has a body.
#include "config.h"
#if HAS_UI_LVGL

#include "screen_gauges.h"
#include "screen_drying.h"
#include "clock_face.h"
#include <initializer_list>
#include <math.h>
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(ui_font_16)
LV_FONT_DECLARE(ui_font_16b)
LV_FONT_DECLARE(ui_font_20)
LV_FONT_DECLARE(ui_font_22)
LV_FONT_DECLARE(ui_font_22b)
LV_FONT_DECLARE(ui_font_32)
LV_FONT_DECLARE(ui_font_44)
LV_FONT_DECLARE(ui_font_54)
LV_FONT_DECLARE(ui_font_clock)
LV_FONT_DECLARE(ui_font_icons)

#define ICON_HEAT "\xF3\xB1\xA9\x85"      // mdi heat-wave
static const uint32_t HEAT = 0xFFB020;

// --- Geometry ---------------------------------------------------------------
static const int W = 1024, H = 600;
static const int BAR_H = 10;
static const int GAUGE_R = 86, GAUGE_T = 14;
static const int GAUGE_X[3] = {116, 318, 520};
static const int GAUGE_Y[2] = {164, 366};
static const int INFO_Y = 480, INFO_H = 60, INFO_W = 636;
static const int TILE = 160, TILE_PAD = 6;      // plate preview in a gauge's place
static const int COL_X = 640, COL_W = 368, COL_Y = 74, COL_H = 462, GAP = 8;
static const int FOOT_Y = 548;

// --- Small helpers ----------------------------------------------------------
static lv_color_t rgb(uint32_t c) { return lv_color_hex(c); }

static int luma(uint32_t c) {
  return (int)(((c >> 16 & 0xFF) * 299 + (c >> 8 & 0xFF) * 587 + (c & 0xFF) * 114) / 1000);
}
static uint32_t inkOn(uint32_t c) { return luma(c) > 140 ? 0x141414 : 0xFFFFFF; }

// `pct` percent of a over b.
static uint32_t mix(uint32_t a, uint32_t b, int pct) {
  uint32_t out = 0;
  for (int s = 0; s <= 16; s += 8)
    out |= (((a >> s & 0xFF) * pct + (b >> s & 0xFF) * (100 - pct)) / 100) << s;
  return out;
}

static lv_obj_t* box(lv_obj_t* parent, int x, int y, int w, int h) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  return o;
}

// LVGL redraws an object on every style set, changed or not: compare first.
static void fill(lv_obj_t* o, uint32_t c) {
  if (lv_obj_get_style_bg_opa(o, LV_PART_MAIN) != LV_OPA_COVER) lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  if (!lv_color_eq(lv_obj_get_style_bg_color(o, LV_PART_MAIN), rgb(c))) lv_obj_set_style_bg_color(o, rgb(c), 0);
}

static void border(lv_obj_t* o, int w, uint32_t c) {
  if (lv_obj_get_style_border_width(o, LV_PART_MAIN) != w) lv_obj_set_style_border_width(o, w, 0);
  if (!lv_color_eq(lv_obj_get_style_border_color(o, LV_PART_MAIN), rgb(c))) lv_obj_set_style_border_color(o, rgb(c), 0);
}

static void place(lv_obj_t* o, lv_align_t align, int x, int y) {
  if (lv_obj_get_style_align(o, LV_PART_MAIN) != align || lv_obj_get_style_x(o, LV_PART_MAIN) != x ||
      lv_obj_get_style_y(o, LV_PART_MAIN) != y) lv_obj_align(o, align, x, y);
}

static lv_obj_t* text(lv_obj_t* parent, const lv_font_t* font) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_label_set_text(l, "");
  return l;
}

// LVGL redraws a label on every set, changed or not.
static void setText(lv_obj_t* l, const char* t, uint32_t color) {
  if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
  const lv_color_t c = rgb(color);
  if (!lv_color_eq(lv_obj_get_style_text_color(l, LV_PART_MAIN), c)) lv_obj_set_style_text_color(l, c, 0);
}

static void show(lv_obj_t* o, bool on) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) == on) {
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
}

static int textW(const char* t, const lv_font_t* f) {
  lv_point_t p;
  lv_text_get_size(&p, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  return p.x;
}

// --- Objects ----------------------------------------------------------------
struct GaugeUi {
  lv_obj_t *arc, *value, *sub, *label;
  lv_draw_buf_t* buf;               // the ring, drawn by paintRing()
  uint32_t bg, track, color;
  float cur, target;
  int   deg;                        // filled part, 0..240
  int   lightAt, light;             // 1/64 degree from the start; strength 0..255
};
struct AmsUi { lv_obj_t* panel; lv_obj_t *heat, *title, *humidity, *temp; lv_obj_t* card[UI_TRAYS]; };

// The picture twice, each in a box that clips it: solid below the progress
// line, faint above it.
struct PlateUi { lv_obj_t *left, *done, *imgLeft, *imgDone; int x, y, side; uint32_t gen; };

enum TopView : uint8_t { TOP_PLATE, TOP_CHART, TOP_VIEWS };

static struct {
  GaugesTapCb onName;
  lv_obj_t *screen, *bar, *barFill, *shineClip, *shine, *name, *job, *state, *dot, *pages;
  GaugeUi gauge[UI_GAUGES];
  lv_obj_t* info;
  ClockFace face;                    // ready
  lv_obj_t *ampm, *date;
  lv_obj_t *headline, *details;      // done
  lv_obj_t* column;                 // rebuilt when the AMS set changes
  AmsUi ams[UI_AMS_UNITS];
  lv_obj_t *top, *plateBox, *layerNow, *layerOf, *plateFil;
  PlateUi  plateTop, plateTile;
  lv_obj_t* tile;                   // instead of a gauge when the column has no top panel
  lv_obj_t *chartBox, *chart, *chartMax, *chartMid;
  lv_chart_series_t* series[3];
  lv_obj_t *foot, *filDot, *filament, *layer, *powerIcon, *power, *door, *speed, *rssiIcon, *rssi;
  lv_obj_t *alert, *alertText, *alertCode;   // over the foot while an error is active
  lv_image_dsc_t plate;
  uint32_t signature, historyGen;
  bool     built, viewPicked, chartFirst;
  char     jobSeen[128];            // a tap on the panel lasts for one job
  TopView  view;
  int16_t  topH;
  uint8_t  easing;
  float    barCur, barTarget;
  bool     shimmer, gaugeShine;
  lv_draw_buf_t* shineBuf;
  uint32_t sweepAt;                 // start of the current sweep
  uint32_t sweepRest;               // pause after it
  uint32_t lightAt[UI_GAUGES];      // when each gauge gets its light in this sweep
} ui;

// --- Right column layout ----------------------------------------------------
struct Column { int rows, rowH, topH; };

static Column columnFor(const UiModel& m) {
  int full = 0, single = 0;
  for (int i = 0; i < m.amsCount && i < UI_AMS_UNITS; i++) {
    if (m.ams[i].trays > 4) full += 2;       // two staggered rows of cards
    else if (m.ams[i].trays > 1) full++;
    else single++;
  }
  Column c = {full + (single + 1) / 2, 0, 0};
  if (c.rows == 0) c.topH = COL_H;
  else if (c.rows == 1) c.rowH = full ? 240 : 130;
  else if (c.rows == 2) c.rowH = 152;
  else c.rowH = (COL_H - GAP * (c.rows - 1)) / c.rows;
  if (c.rows == 1 || c.rows == 2) c.topH = COL_H - c.rows * (c.rowH + GAP);
  return c;
}

// The gauge that shows the picture, -1 = none: only without the top panel.
static int plateGauge(const UiModel& m) {
  if (columnFor(m).topH > 0) return -1;
  for (int i = 0; i < UI_GAUGES; i++) if (m.gauge[i].used && m.gauge[i].plate) return i;
  return -1;
}

int16_t gaugesPlateSize(const UiModel& m) {
  const int h = columnFor(m).topH;
  if (h <= 0) return plateGauge(m) >= 0 ? TILE : 0;
  return (int16_t)(h - 20 > 300 ? 300 : h - 20);
}

static uint32_t signatureOf(const UiModel& m) {
  uint32_t s = (m.amsCount + 1) * 2 + m.chamber;
  for (int i = 0; i < m.amsCount && i < UI_AMS_UNITS; i++) s = s * 7 + m.ams[i].trays;
  s = s * 31 + m.bg + 3 * m.panel + 5 * m.track + (uint32_t)m.tempMax;   // colours and scale are set once per build
  return s;
}

// --- AMS --------------------------------------------------------------------
// Card children: level, number, type, amount left, drying mark.
static lv_obj_t* makeCard(lv_obj_t* parent, int x, int y, int w, int h) {
  lv_obj_t* card = box(parent, x, y, w, h);
  lv_obj_set_style_radius(card, 8, 0);
  lv_obj_set_style_clip_corner(card, true, 0);
  lv_obj_set_style_border_post(card, true, 0);     // the level must not cover the border
  lv_obj_set_style_outline_color(card, rgb(0xFFFFFF), 0);
  lv_obj_set_style_outline_pad(card, 3, 0);
  box(card, 0, 0, w, h);
  lv_obj_set_pos(text(card, &ui_font_16b), 8, 4);
  text(card, &ui_font_16b);
  text(card, &ui_font_16);
  lv_obj_align(text(card, &ui_font_icons), LV_ALIGN_TOP_RIGHT, -5, 5);
  return card;
}

// "PLA Basic" -> "PLA B" -> "PLA", whichever fits.
static void fitType(const char* type, int room, char* out, size_t n) {
  snprintf(out, n, "%s", type);
  if (textW(out, &ui_font_16b) <= room) return;
  char* sp = strchr(out, ' ');
  if (!sp) return;
  if (sp[1]) sp[2] = 0;
  if ((unsigned char)sp[1] < 0x80 && textW(out, &ui_font_16b) <= room) return;
  *sp = 0;
}

static void updateCard(lv_obj_t* card, const UiTray& t, int number, bool active, const UiModel& m) {
  const int w = lv_obj_get_style_width(card, LV_PART_MAIN), h = lv_obj_get_style_height(card, LV_PART_MAIN);
  lv_obj_t* level = lv_obj_get_child(card, 0);
  lv_obj_t* num = lv_obj_get_child(card, 1);
  lv_obj_t* type = lv_obj_get_child(card, 2);
  lv_obj_t* left = lv_obj_get_child(card, 3);
  lv_obj_t* heat = lv_obj_get_child(card, 4);
  const int lineH = 19, textH = 2 * lineH + 6;
  show(heat, t.present && t.drying);
  const bool twoLines = h >= textH;

  const int outline = active ? 3 : 0;
  if (lv_obj_get_style_outline_width(card, LV_PART_MAIN) != outline) lv_obj_set_style_outline_width(card, outline, 0);
  show(num, number > 0 && h >= textH + 18);
  char b[20];
  snprintf(b, sizeof(b), "%d", number);

  if (!t.present) {
    fill(card, mix(m.track, m.panel, 40));
    border(card, 1, mix(m.dim, m.panel, 35));
    show(level, false);
    show(left, false);
    setText(num, b, mix(m.dim, m.panel, 75));
    setText(type, "Empty", mix(m.dim, m.panel, 75));
    place(type, LV_ALIGN_BOTTOM_MID, 0, -6);
    return;
  }

  // An unknown level fills the whole card, in a weaker colour.
  const int pct = t.remain < 0 ? 100 : t.remain > 100 ? 100 : t.remain;
  const uint32_t levelColor = t.remain < 0 ? mix(t.color, m.panel, 60) : t.color;
  const uint32_t body = mix(t.color, m.panel, 30);
  const int lh = h * pct / 100;
  fill(card, body);
  border(card, luma(t.color) < 45 ? 1 : 0, 0x4A5359);
  show(level, lh > 0);
  lv_obj_set_pos(level, 0, h - lh);
  lv_obj_set_size(level, w, lh);
  fill(level, levelColor);

  // Each line takes the ink of whatever is behind its middle.
  auto inkAt = [&](int fromBottom) { return inkOn(lh >= fromBottom ? levelColor : body); };
  setText(num, b, inkAt(h - 14));
  setText(heat, ICON_HEAT, inkAt(h - 14) == 0xFFFFFF ? HEAT : 0x8A3C00);
  char name[20];
  fitType(t.type, w - 14, name, sizeof(name));
  show(type, twoLines || !t.left[0]);
  setText(type, name, inkAt(twoLines ? 5 + lineH + lineH / 2 : 4 + lineH / 2));
  place(type, LV_ALIGN_BOTTOM_LEFT, 8, twoLines ? -5 - lineH : -4);
  show(left, true);
  snprintf(b, sizeof(b), t.remain >= 0 && t.remain <= 10 && w >= 74 ? "%s low" : "%s", t.left);
  setText(left, b, inkAt(5 + lineH / 2));
  place(left, LV_ALIGN_BOTTOM_LEFT, 8, -5);
}

static void updateAms(AmsUi& a, const UiAms& u, const UiModel& m) {
  const int frame = m.mode == UI_DRY && u.drying ? 2 : 0;
  if (lv_obj_get_style_outline_width(a.panel, LV_PART_MAIN) != frame) lv_obj_set_style_outline_width(a.panel, frame, 0);
  const char* title = u.title;
  char dry[56];
  if (u.drying) {
    snprintf(dry, sizeof(dry), "%s  %s", u.title, u.dryLeft);
    title = dry;
  }
  // Half-width panels have no room for the "AMS" in front of "HT 2".
  const bool half = lv_obj_get_style_width(a.panel, LV_PART_MAIN) < COL_W;
  if (half)
    if (const char* sp = strchr(title, ' ')) title = sp + 1;
  show(a.humidity, !(half && u.drying));           // the time left needs their place
  show(a.temp, !(half && u.drying));
  show(a.heat, u.drying);
  setText(a.heat, ICON_HEAT, HEAT);
  setText(a.title, title, u.drying ? HEAT : m.text);
  setText(a.humidity, u.humidity, u.humidityColor);
  setText(a.temp, u.temp, m.dim);
  for (int i = 0; i < u.trays && i < UI_TRAYS; i++)
    if (a.card[i]) updateCard(a.card[i], u.tray[i], u.trays > 1 ? i + 1 : 0, u.active == i, m);
}

static void makeAms(AmsUi& a, const UiAms& u, int x, int y, int w, int h, const UiModel& m) {
  a = {};
  a.panel = box(ui.column, x, y, w, h);
  lv_obj_set_style_radius(a.panel, 14, 0);
  fill(a.panel, m.panel);
  lv_obj_set_style_outline_color(a.panel, rgb(HEAT), 0);
  lv_obj_set_style_outline_pad(a.panel, -2, 0);    // inside: the column would clip it
  const int head = h >= 200 ? 38 : h >= 90 ? 30 : 25;
  lv_obj_t* row = box(a.panel, 12, head - 26, w - 24, 22);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  a.heat = text(row, &ui_font_icons);
  lv_obj_set_style_margin_right(a.heat, 8, 0);     // margins: a flex gap also counts hidden items
  a.title = text(row, &ui_font_16b);
  lv_obj_set_flex_grow(a.title, 1);
  lv_label_set_long_mode(a.title, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_height(a.title, 20);
  a.humidity = text(row, &ui_font_16);
  a.temp = text(row, &ui_font_16);
  lv_obj_set_style_margin_left(a.humidity, 8, 0);
  lv_obj_set_style_margin_left(a.temp, 10, 0);
  const int n = u.trays > UI_TRAYS ? UI_TRAYS : u.trays > 1 ? u.trays : 1;
  if (n > 4) {
    // As on the printer's own screen: 2 4 6 8 over 1 3 5 7 9, half a step apart.
    const int step = 2 * (w - 24 + GAP) / (n + 1), cw = step - GAP;
    const int ch = (h - head - 10 - GAP) / 2;
    for (int i = 0; i < n; i++)
      a.card[i] = makeCard(a.panel, 12 + i / 2 * step + (i % 2 ? step / 2 : 0), head + (i % 2 ? 0 : ch + GAP), cw, ch);
    return;
  }
  const int cardW = (w - 24 - GAP * (n - 1)) / n;
  for (int i = 0; i < n; i++) a.card[i] = makeCard(a.panel, 12 + i * (cardW + GAP), head, cardW, h - head - 10);
}

// --- Plate preview ----------------------------------------------------------
static void makePlate(PlateUi& p, lv_obj_t* parent, int x, int y, int side) {
  p = {};
  p.x = x; p.y = y; p.side = side;
  p.left = box(parent, x, y, side, side);
  p.imgLeft = lv_image_create(p.left);
  lv_obj_set_style_image_opa(p.imgLeft, LV_OPA_20, 0);
  p.done = box(parent, x, y, side, side);
  p.imgDone = lv_image_create(p.done);
}

// False = no picture of this size in the model.
static bool updatePlate(PlateUi& p, const UiModel& m, const uint16_t* plate, float progress) {
  const bool have = plate && m.plateGen && m.plateSize == p.side;
  if (have && m.plateGen != p.gen) {
    ui.plate = {};
    ui.plate.header.magic = LV_IMAGE_HEADER_MAGIC;
    ui.plate.header.cf = LV_COLOR_FORMAT_RGB565;
    ui.plate.header.w = ui.plate.header.h = (uint32_t)p.side;
    ui.plate.header.stride = (uint32_t)p.side * 2;
    ui.plate.data_size = (uint32_t)p.side * p.side * 2;
    ui.plate.data = (const uint8_t*)plate;
    lv_image_set_src(p.imgDone, &ui.plate);
    lv_image_set_src(p.imgLeft, &ui.plate);
    lv_obj_invalidate(p.done);
    lv_obj_invalidate(p.left);
  }
  p.gen = have ? m.plateGen : 0;
  const int cut = p.side - (int)(p.side * progress + 0.5f);
  lv_obj_set_size(p.left, p.side, cut);
  lv_obj_set_pos(p.done, p.x, p.y + cut);
  lv_obj_set_size(p.done, p.side, p.side - cut);
  lv_obj_set_pos(p.imgDone, 0, -cut);
  return have;
}

// --- Top panel: plate preview / temperature chart ---------------------------
static void showTopView() {
  if (!ui.top) return;
  show(ui.plateBox, ui.view == TOP_PLATE);
  show(ui.chartBox, ui.view == TOP_CHART);
}

static void topTapped(lv_event_t*) {
  ui.view = (TopView)((ui.view + 1) % TOP_VIEWS);
  if (ui.view == TOP_PLATE && !ui.plateTop.gen) ui.view = TOP_CHART;   // nothing to preview
  ui.viewPicked = true;
  showTopView();
}

static lv_obj_t* legend(lv_obj_t* parent, const char* name) {
  lv_obj_t* row = box(parent, 0, 0, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 6, 0);
  lv_obj_t* mark = box(row, 0, 0, 14, 4);
  lv_obj_set_style_radius(mark, 2, 0);
  setText(text(row, &ui_font_16), name, 0xDDE3E7);
  return mark;
}

static void makeTop(int h, const UiModel& m) {
  ui.top = box(ui.column, 0, 0, COL_W, h);
  lv_obj_set_style_radius(ui.top, 14, 0);
  fill(ui.top, m.panel);
  lv_obj_add_flag(ui.top, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(ui.top, topTapped, LV_EVENT_CLICKED, nullptr);

  const int side = gaugesPlateSize(m);
  const bool stacked = h > 330;       // room for the numbers under the picture
  const int px = stacked ? (COL_W - side) / 2 : 12, py = 10;
  ui.plateBox = box(ui.top, 0, 0, COL_W, h);
  makePlate(ui.plateTop, ui.plateBox, px, py, side);

  lv_obj_t* nums = box(ui.plateBox, stacked ? 24 : px + side + 14, stacked ? py + side + 14 : 0,
                       stacked ? COL_W - 48 : COL_W - px - side - 26, stacked ? h - side - 30 : h);
  lv_obj_set_flex_flow(nums, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(nums, LV_FLEX_ALIGN_CENTER, stacked ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  setText(text(nums, &ui_font_16), "Layer", m.dim);
  ui.layerNow = text(nums, &ui_font_44);
  lv_obj_set_style_margin_top(ui.layerNow, -6, 0);
  ui.layerOf = text(nums, &ui_font_16);
  lv_obj_set_style_margin_top(ui.layerOf, -6, 0);
  ui.plateFil = text(nums, &ui_font_16b);
  lv_obj_set_style_margin_top(ui.plateFil, 8, 0);
  show(ui.plateFil, h >= 180);

  ui.chartBox = box(ui.top, 0, 0, COL_W, h);
  lv_obj_t* leg = box(ui.chartBox, 14, 10, COL_W - 28, 22);
  lv_obj_set_flex_flow(leg, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(leg, 18, 0);
  static const char* const NAMES[3] = {"Nozzle", "Bed", "Chamber"};
  for (int i = 0; i < (m.chamber ? 3 : 2); i++) fill(legend(leg, NAMES[i]), m.historyColor[i]);
  const int cy = 42, ch = h - 76;
  ui.chart = lv_chart_create(ui.chartBox);
  lv_obj_remove_style_all(ui.chart);
  lv_obj_remove_flag(ui.chart, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(ui.chart, 48, cy);
  lv_obj_set_size(ui.chart, COL_W - 64, ch);
  lv_obj_set_style_line_color(ui.chart, rgb(mix(m.track, 0xFFFFFF, 90)), LV_PART_MAIN);
  lv_obj_set_style_line_width(ui.chart, 1, LV_PART_MAIN);
  lv_obj_set_style_line_width(ui.chart, 3, LV_PART_ITEMS);
  lv_obj_set_style_size(ui.chart, 0, 0, LV_PART_INDICATOR);
  lv_chart_set_type(ui.chart, LV_CHART_TYPE_LINE);
  lv_chart_set_div_line_count(ui.chart, 3, 0);
  lv_chart_set_point_count(ui.chart, UI_HISTORY);
  lv_chart_set_axis_range(ui.chart, LV_CHART_AXIS_PRIMARY_Y, 0, m.tempMax);
  for (int i = 0; i < 3; i++)
    ui.series[i] = lv_chart_add_series(ui.chart, rgb(m.historyColor[i]), LV_CHART_AXIS_PRIMARY_Y);
  char b[8];
  for (int i = 0; i < 3; i++) {
    lv_obj_t* l = text(ui.chartBox, &ui_font_16);
    snprintf(b, sizeof(b), "%d", m.tempMax * (2 - i) / 2);
    setText(l, b, m.dim);
    lv_obj_set_width(l, 34);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(l, 8, cy + ch * i / 2 - 10);
  }
  lv_obj_t* from = text(ui.chartBox, &ui_font_16);
  setText(from, "-30 min", m.dim);
  lv_obj_align(from, LV_ALIGN_BOTTOM_LEFT, 48, -5);
  lv_obj_t* now = text(ui.chartBox, &ui_font_16);
  setText(now, "now", m.dim);
  lv_obj_align(now, LV_ALIGN_BOTTOM_RIGHT, -16, -5);
}

static void updateTop(const UiModel& m, const uint16_t* plate) {
  if (!ui.top) return;
  const bool have = updatePlate(ui.plateTop, m, plate, m.progress);
  // Preview while there is a picture, chart otherwise, until someone taps.
  if (m.chartFirst != ui.chartFirst || strcmp(m.job, ui.jobSeen)) {
    ui.chartFirst = m.chartFirst;
    snprintf(ui.jobSeen, sizeof(ui.jobSeen), "%s", m.job);
    ui.viewPicked = false;
  }
  if (!ui.viewPicked || (ui.view == TOP_PLATE && !have)) {
    ui.view = have && !m.chartFirst ? TOP_PLATE : TOP_CHART;
  }
  showTopView();       // also after a rebuild, which leaves both views visible
  char b[24];
  snprintf(b, sizeof(b), "%u", m.layer);
  setText(ui.layerNow, b, m.text);
  snprintf(b, sizeof(b), "of %u", m.layers);
  setText(ui.layerOf, b, m.dim);
  setText(ui.plateFil, m.filament, m.text);

  if (m.historyGen != ui.historyGen) {
    ui.historyGen = m.historyGen;
    for (int i = 0; i < 3; i++) {
      int32_t* y = lv_chart_get_series_y_array(ui.chart, ui.series[i]);
      for (int k = 0; k < UI_HISTORY; k++)
        y[k] = m.history[i][k] == UI_NO_SAMPLE ? LV_CHART_POINT_NONE : m.history[i][k];
    }
    lv_chart_refresh(ui.chart);
  }
}

static void buildColumn(const UiModel& m) {
  lv_obj_clean(ui.column);
  ui.top = nullptr;
  ui.historyGen = 0;
  ui.plateTop = {};
  memset(ui.ams, 0, sizeof(ui.ams));
  const Column c = columnFor(m);
  ui.topH = (int16_t)c.topH;
  if (c.topH) makeTop(c.topH, m);
  int y = c.topH ? c.topH + GAP : 0;
  int singles = 0, half = 0;
  for (int i = 0; i < m.amsCount && i < UI_AMS_UNITS; i++) {
    if (m.ams[i].trays <= 1) { singles++; continue; }
    const int h = m.ams[i].trays > 4 ? 2 * c.rowH + GAP : c.rowH;
    makeAms(ui.ams[i], m.ams[i], 0, y, COL_W, h, m);
    y += h + GAP;
  }
  // One-slot units share a row in pairs.
  for (int i = 0; i < m.amsCount && i < UI_AMS_UNITS; i++) {
    if (m.ams[i].trays > 1) continue;
    const bool alone = half % 2 == 0 && half == singles - 1;
    const int w = alone ? COL_W : (COL_W - GAP) / 2;
    makeAms(ui.ams[i], m.ams[i], half % 2 ? w + GAP : 0, y, w, c.rowH, m);
    if (half % 2) y += c.rowH + GAP;
    half++;
  }
}

// --- Gauges -----------------------------------------------------------------
// The ring is a picture of our own: a table lists its pixels by angle, so a step
// of the fill or of the light repaints a few degrees instead of whole arcs.
static const int RING_SPILL = 11, RING_CX = GAUGE_R + RING_SPILL + 1;
static const int RING_W = 2 * RING_CX, RING_H = RING_CX + 60;
static const int RING_A0 = -20, RING_A1 = 260, LIGHT_HALF = 30;   // degrees from the start of the scale
struct RingPx { uint16_t x, y; int16_t angle; uint8_t cover, spill; };   // angle in 1/64 degree
static RingPx*  s_ring;
static uint16_t s_ringAt[RING_A1 - RING_A0 + 1];
static uint8_t  s_bell[LIGHT_HALF * 4 + 1];

static bool ringBuild() {
  if (s_ring) return true;
  for (int i = 0; i <= LIGHT_HALF * 4; i++) {
    const float c = cosf(i * (float)M_PI / (LIGHT_HALF * 8));
    s_bell[i] = (uint8_t)(255 * c * c * c + 0.5f);
  }
  for (int pass = 0; pass < 2; pass++) {
    static uint16_t fillAt[RING_A1 - RING_A0];
    for (int y = 0; y < RING_H; y++) for (int x = 0; x < RING_W; x++) {
      const float dx = x + 0.5f - RING_CX, dy = y + 0.5f - RING_CX, r = sqrtf(dx * dx + dy * dy);
      const float out = r > GAUGE_R ? r - GAUGE_R : GAUGE_R - GAUGE_T - r;      // > 0 outside of the ring
      if (out >= RING_SPILL) continue;
      float a = atan2f(dy, dx) * 180 / (float)M_PI - 150;
      if (a < -60) a += 360;
      if (a < RING_A0 || a >= RING_A1) continue;
      const int d = (int)floorf(a) - RING_A0;
      if (!pass) { s_ringAt[d + 1]++; continue; }
      const float cover = 0.5f - out, v = out > 0 ? 1 - out / RING_SPILL : 1;
      s_ring[fillAt[d]++] = {(uint16_t)x, (uint16_t)y, (int16_t)(a * 64),
                             (uint8_t)(255 * (cover < 0 ? 0 : cover > 1 ? 1 : cover)), (uint8_t)(255 * v * v)};
    }
    if (pass) break;
    for (int d = 0; d < RING_A1 - RING_A0; d++) { s_ringAt[d + 1] += s_ringAt[d]; fillAt[d] = s_ringAt[d]; }
    s_ring = (RingPx*)lv_malloc(s_ringAt[RING_A1 - RING_A0] * sizeof(RingPx));
    if (!s_ring) { memset(s_ringAt, 0, sizeof(s_ringAt)); return false; }
  }
  return true;
}

static inline uint32_t blendRgb(uint32_t a, uint32_t b, uint32_t t) {   // t = 0..255
  t += t >> 7;
  const uint32_t rb = ((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF;
  return rb | (((a & 0x00FF00) * (256 - t) + (b & 0x00FF00) * t) >> 8 & 0x00FF00);
}
// How far 1/64 degrees reach over a pixel's edge, 0..255 (1.4 px per degree).
static inline uint32_t over(int d) { const int v = 128 + d * 11 / 2; return v < 0 ? 0 : v > 255 ? 255 : v; }

// Repaints the ring from degree `from` to `to`.
static void paintRing(GaugeUi& g, int from, int to) {
  if (!g.buf) return;
  if (from < RING_A0) from = RING_A0;
  if (to > RING_A1) to = RING_A1;
  if (from >= to) return;
  int x0 = RING_W, y0 = RING_H, x1 = -1, y1 = -1;
  const int end = g.deg * 64;
  uint8_t* const base = g.buf->data;
  const uint32_t stride = g.buf->header.stride;
  for (const RingPx *p = s_ring + s_ringAt[from - RING_A0], *e = s_ring + s_ringAt[to - RING_A0]; p < e; p++) {
    // Only pixels next to an end of the scale or of the fill need the soft edge.
    const int a = p->angle;
    const uint32_t inScale = a > 64 && a < 240 * 64 - 64 ? 255 : (over(a) * over(240 * 64 - a)) >> 8;
    const uint32_t filled = a > 64 && a < end - 64 ? 255 : g.deg > 0 ? (over(end - a) * over(a)) >> 8 : 0;
    uint32_t light = 0;
    if (g.light && filled) {
      const int d = abs(a - g.lightAt) >> 4;
      if (d <= LIGHT_HALF * 4) light = (s_bell[d] * g.light * filled) >> 16;
    }
    uint32_t c = g.bg;
    if (light && p->cover < 255) c = blendRgb(c, g.color, light * p->spill * 110 >> 16);
    if (p->cover) {
      uint32_t ring = filled == 255 ? g.color : filled ? blendRgb(g.track, g.color, filled) : g.track;
      if (light) ring = blendRgb(ring, 0xFFFFFF, light * 190 >> 8);
      const uint32_t cover = p->cover * inScale / 255;
      c = cover == 255 ? ring : blendRgb(c, ring, cover);
    }
    ((uint16_t*)(base + p->y * stride))[p->x] = (c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x1F);
    if (p->x < x0) x0 = p->x;
    if (p->x > x1) x1 = p->x;
    if (p->y < y0) y0 = p->y;
    if (p->y > y1) y1 = p->y;
  }
  lv_area_t at;
  lv_obj_get_coords(g.arc, &at);
  const lv_area_t dirty = {at.x1 + x0, at.y1 + y0, at.x1 + x1, at.y1 + y1};
  if (x1 >= 0) lv_obj_invalidate_area(g.arc, &dirty);
}

static void setRingColors(GaugeUi& g, uint32_t bg, uint32_t track, uint32_t color) {
  if (!g.buf || (g.bg == bg && g.track == track && g.color == color)) return;
  if (g.bg != bg || lv_image_get_src(g.arc) == nullptr) {
    const uint16_t c = (bg >> 8 & 0xF800) | (bg >> 5 & 0x07E0) | (bg >> 3 & 0x1F);
    for (int y = 0; y < RING_H; y++) {
      uint16_t* row = (uint16_t*)(g.buf->data + y * g.buf->header.stride);
      for (int x = 0; x < RING_W; x++) row[x] = c;
    }
  }
  g.bg = bg; g.track = track; g.color = color;
  if (!lv_image_get_src(g.arc)) lv_image_set_src(g.arc, g.buf);
  paintRing(g, RING_A0, RING_A1);
}

// Moves the light; strength 0 takes it away.
static void setLight(GaugeUi& g, int at, int strength) {
  if (!g.light && !strength) return;
  int from = 999, to = -999;
  auto add = [&](int a) { from = LV_MIN(from, a / 64 - LIGHT_HALF - 1); to = LV_MAX(to, a / 64 + LIGHT_HALF + 2); };
  if (g.light) add(g.lightAt);
  if (strength) add(at);
  g.lightAt = at; g.light = strength;
  paintRing(g, from, LV_MIN(to, g.deg + 2));
}

static void makeGauge(GaugeUi& g, int cx, int cy) {
  g.arc = lv_image_create(ui.screen);
  lv_obj_set_pos(g.arc, cx - RING_CX, cy - RING_CX);
  if (ringBuild()) g.buf = lv_draw_buf_create(RING_W, RING_H, LV_COLOR_FORMAT_RGB565, 0);
  g.bg = g.track = g.color = 0xFF000000;         // no colours yet
  const struct { lv_obj_t** l; const lv_font_t* f; int w; } LABELS[] = {
    {&g.value, &ui_font_54, 2 * (GAUGE_R - GAUGE_T) + 4}, {&g.sub, &ui_font_22, 120}, {&g.label, &ui_font_22, 2 * GAUGE_R + 20}};
  for (const auto& d : LABELS) {
    *d.l = text(ui.screen, d.f);
    lv_obj_set_width(*d.l, d.w);
    lv_obj_set_style_text_align(*d.l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(*d.l, LV_LABEL_LONG_MODE_CLIP);
  }
  lv_obj_set_pos(g.label, cx - GAUGE_R - 10, cy + GAUGE_R - 27);
  lv_obj_set_pos(g.sub, cx - 60, cy + 21);
  g.deg = -1;
}

static void setArc(GaugeUi& g) {
  const int deg = (int)(g.cur * 240 + 0.5f);
  if (deg == g.deg) return;
  const int was = g.deg < 0 ? 0 : g.deg;
  g.deg = deg;
  paintRing(g, LV_MIN(was, deg) - 2, LV_MAX(was, deg) + 2);
}

static void updateGauge(GaugeUi& g, const UiGauge& d, int i, const UiModel& m, bool covered) {
  const bool on = d.used && !covered;
  show(g.arc, on);
  show(g.value, on);
  show(g.sub, on && d.sub[0]);
  show(g.label, on);
  if (!d.used) return;
  setRingColors(g, m.bg, m.track, d.arc);
  const lv_font_t* f = &ui_font_54;
  if (textW(d.value, f) > 2 * (GAUGE_R - GAUGE_T) - 2) f = &ui_font_44;
  if (textW(d.value, f) > 2 * (GAUGE_R - GAUGE_T) - 2) f = &ui_font_32;
  if (lv_obj_get_style_text_font(g.value, LV_PART_MAIN) != f) lv_obj_set_style_text_font(g.value, f, 0);
  setText(g.value, d.value, d.valueColor);
  // Digits sit a little above the centre when a second line follows.
  lv_obj_set_pos(g.value, GAUGE_X[i % 3] - (GAUGE_R - GAUGE_T) - 2,
                 GAUGE_Y[i / 3] - lv_font_get_line_height(f) / 2 - (d.sub[0] ? 7 : 0));
  setText(g.sub, d.sub, m.dim);
  setText(g.label, d.label, d.labelColor);
  g.target = d.frac < 0 ? 0 : d.frac > 1 ? 1 : d.frac;
}

// Moves arcs and the bar towards their values; costs nothing once they arrive.
static void easeTimer(lv_timer_t*) {
  static const float K[4] = {1.0f, 0.06f, 0.14f, 0.30f};
  const float k = K[ui.easing & 3];
  auto step = [k](float& cur, float target) {
    const float d = target - cur;
    if (d > -0.003f && d < 0.003f) cur = target;
    else cur += d * k;
  };
  for (GaugeUi& g : ui.gauge) {
    if (!g.arc || g.cur == g.target) continue;
    step(g.cur, g.target);
    setArc(g);
  }
  if (ui.barCur != ui.barTarget) {
    step(ui.barCur, ui.barTarget);
    lv_obj_set_width(ui.barFill, (int)(W * ui.barCur + 0.5f));
  }
}

// A soft light runs along the filled part of the bar and spills a little below
// it, slows down and fades at the tip, rests, and starts again.
static const int SHINE_W = 260, SHINE_H = 30;

static void paintShine(uint32_t color) {
  if (!ui.shineBuf) ui.shineBuf = lv_draw_buf_create(SHINE_W, SHINE_H, LV_COLOR_FORMAT_ARGB8888, 0);
  if (!ui.shineBuf) return;
  const lv_color_t spill = rgb(color);
  for (int y = 0; y < SHINE_H; y++) {
    lv_color32_t* px = (lv_color32_t*)lv_draw_buf_goto_xy(ui.shineBuf, 0, y);
    const float v = 1.0f - (float)(y - BAR_H + 1) / (SHINE_H - BAR_H + 1);
    for (int x = 0; x < SHINE_W; x++) {
      const float s = sinf((float)M_PI * (x + 0.5f) / SHINE_W);
      const float bell = s * s * s * s;
      if (y < BAR_H) px[x] = {255, 255, 255, (uint8_t)(205 * bell)};
      else px[x] = {spill.blue, spill.green, spill.red, (uint8_t)(120 * bell * v * v)};
    }
  }
  lv_image_set_src(ui.shine, ui.shineBuf);
  lv_obj_invalidate(ui.shine);
}

// Fades in after the start and out towards the end; p = 0..1 along the way.
static lv_opa_t shineOpa(float p) {
  return (lv_opa_t)(255 * (p < 0.15f ? p / 0.15f : p > 0.75f ? (1.0f - p) / 0.25f : 1.0f));
}

static bool gaugeLit(const GaugeUi& g) {
  return ui.gaugeShine && g.buf && g.deg >= 25 && !lv_obj_has_flag(g.arc, LV_OBJ_FLAG_HIDDEN);
}

// Every sweep gets a new gauge order, uneven gaps and its own pause.
static void planSweep() {
  int order[UI_GAUGES];
  for (int i = 0; i < UI_GAUGES; i++) order[i] = i;
  for (int i = UI_GAUGES - 1; i > 0; i--) {
    const int j = (int)lv_rand(0, i), o = order[i];
    order[i] = order[j]; order[j] = o;
  }
  uint32_t at = lv_rand(100, 700);
  for (int i : order) {
    ui.lightAt[i] = at;
    at += gaugeLit(ui.gauge[i]) ? lv_rand(80, 520) : 60;   // it may light up during the sweep
  }
  ui.sweepRest = lv_rand(900, 2200);
  ui.sweepAt = lv_tick_get();
}

// The light on the bar, and one on each gauge at its planned time.
static void shimmerTimer(lv_timer_t*) {
  if (!ui.shineBuf || lv_obj_get_screen(ui.bar) != lv_screen_active()) return;
  const uint32_t t = lv_tick_elaps(ui.sweepAt);
  // Position 0..1 with a soft start and stop, -1 outside of the run.
  auto at = [t](uint32_t start, uint32_t len) {
    return t < start || t >= start + len ? -1.0f : 0.5f - 0.5f * cosf((float)M_PI * (t - start) / len);
  };
  const int filled = (int)(W * ui.barCur + 0.5f);
  uint32_t end = 700 + filled * 3 / 2;
  const float p = ui.shimmer && filled >= 40 ? at(0, end) : -1;
  show(ui.shineClip, p >= 0);
  if (p >= 0) {
    lv_obj_set_width(ui.shineClip, filled);
    lv_obj_set_x(ui.shine, (int)(p * filled) - SHINE_W / 2);
    lv_obj_set_style_image_opa(ui.shine, shineOpa(p), 0);
  }
  for (int i = 0; i < UI_GAUGES; i++) {
    GaugeUi& g = ui.gauge[i];
    const uint32_t start = ui.lightAt[i], len = 500 + g.deg * 4;
    const bool lit = gaugeLit(g);
    const float q = lit ? at(start, len) : -1;
    if (lit && start + len > end) end = start + len;
    setLight(g, q < 0 ? 0 : (int)(q * g.deg * 64), q < 0 ? 0 : shineOpa(q));
  }
  if (t >= end + ui.sweepRest) planSweep();
}

// --- Screen -----------------------------------------------------------------
static lv_obj_t* footItem() {
  lv_obj_t* o = box(ui.foot, 0, 0, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(o, 8, 0);
  return o;
}

static void nameTapped(lv_event_t*) { if (ui.onName) ui.onName(); }

lv_obj_t* gaugesCreate(GaugesTapCb onName) {
  memset(&ui, 0, sizeof(ui));
  ui.onName = onName;
  ui.screen = lv_obj_create(nullptr);
  lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);
  ui.bar = box(ui.screen, 0, 0, W, BAR_H);
  ui.barFill = box(ui.bar, 0, 0, 0, BAR_H);
  ui.shineClip = box(ui.screen, 0, 0, 0, SHINE_H);   // as wide as the filled part
  ui.shine = lv_image_create(ui.shineClip);
  show(ui.shineClip, false);

  lv_obj_t* head = box(ui.screen, 24, 18, W - 48, 48);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(head, 20, 0);
  ui.name = text(head, &ui_font_32);
  lv_obj_add_flag(ui.name, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(ui.name, nameTapped, LV_EVENT_CLICKED, nullptr);
  ui.job = text(head, &ui_font_22);
  lv_obj_set_flex_grow(ui.job, 1);
  lv_obj_set_height(ui.job, lv_font_get_line_height(&ui_font_22));
  lv_label_set_long_mode(ui.job, LV_LABEL_LONG_MODE_DOTS);
  ui.pages = box(head, 0, 0, LV_SIZE_CONTENT, 12);
  lv_obj_set_flex_flow(ui.pages, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(ui.pages, 8, 0);
  for (int i = 0; i < 4; i++) lv_obj_set_style_radius(box(ui.pages, 0, 0, 12, 12), 6, 0);
  lv_obj_t* st = box(head, 0, 0, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(st, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(st, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(st, 12, 0);
  ui.dot = box(st, 0, 0, 13, 13);
  lv_obj_set_style_radius(ui.dot, 7, 0);
  ui.state = text(st, &ui_font_22b);

  for (int i = 0; i < UI_GAUGES; i++) makeGauge(ui.gauge[i], GAUGE_X[i % 3], GAUGE_Y[i / 3]);
  ui.tile = box(ui.screen, 0, 0, TILE + 2 * TILE_PAD, TILE + 2 * TILE_PAD);
  lv_obj_set_style_radius(ui.tile, 14, 0);
  makePlate(ui.plateTile, ui.tile, TILE_PAD, TILE_PAD, TILE);
  show(ui.tile, false);
  ui.info = text(ui.screen, &ui_font_44);
  lv_obj_set_pos(ui.info, 0, INFO_Y);
  lv_obj_set_size(ui.info, INFO_W, INFO_H);
  lv_obj_set_style_text_align(ui.info, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(ui.info, LV_LABEL_LONG_MODE_DOTS);

  // Upper half of the ready / done screens, in place of the first gauge row.
  lv_obj_t* row = box(ui.screen, 0, 74, INFO_W, 140);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_column(row, 12, 0);
  clockFaceCreate(ui.face, row, &ui_font_clock);
  ui.ampm = text(row, &ui_font_32);
  lv_obj_set_style_pad_bottom(ui.ampm, 24, 0);
  const struct { lv_obj_t** l; const lv_font_t* f; int y; } LINES[] = {
    {&ui.date, &ui_font_22, 222}, {&ui.headline, &ui_font_44, 118}, {&ui.details, &ui_font_22, 182}};
  for (const auto& d : LINES) {
    *d.l = text(ui.screen, d.f);
    lv_obj_set_pos(*d.l, 0, d.y);
    lv_obj_set_width(*d.l, INFO_W);
    lv_obj_set_style_text_align(*d.l, LV_TEXT_ALIGN_CENTER, 0);
  }

  dryingCreate(ui.screen, 24, COL_Y, 592, COL_H);
  ui.column = box(ui.screen, COL_X, COL_Y, COL_W, COL_H);

  ui.foot = box(ui.screen, 0, FOOT_Y, W, H - FOOT_Y);
  lv_obj_set_flex_flow(ui.foot, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(ui.foot, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(ui.foot, 24, 0);
  lv_obj_t* it = footItem();
  ui.filDot = box(it, 0, 0, 20, 20);
  lv_obj_set_style_radius(ui.filDot, 10, 0);
  lv_obj_set_style_border_width(ui.filDot, 2, 0);
  lv_obj_set_style_border_color(ui.filDot, rgb(0xC4CCD2), 0);
  ui.filament = text(it, &ui_font_20);
  ui.layer = text(footItem(), &ui_font_20);
  it = footItem();
  ui.powerIcon = text(it, &lv_font_montserrat_20);
  ui.power = text(it, &ui_font_20);
  ui.door = text(footItem(), &ui_font_20);
  ui.speed = text(footItem(), &ui_font_20);
  it = footItem();
  ui.rssiIcon = text(it, &lv_font_montserrat_20);
  ui.rssi = text(it, &ui_font_20);

  ui.alert = box(ui.screen, 0, FOOT_Y, W, H - FOOT_Y);
  lv_obj_set_flex_flow(ui.alert, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(ui.alert, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(ui.alert, 24, 0);
  lv_obj_set_style_pad_column(ui.alert, 24, 0);
  ui.alertText = text(ui.alert, &ui_font_22b);
  lv_obj_set_flex_grow(ui.alertText, 1);
  lv_obj_set_height(ui.alertText, lv_font_get_line_height(&ui_font_22b));
  lv_label_set_long_mode(ui.alertText, LV_LABEL_LONG_MODE_DOTS);
  ui.alertCode = text(ui.alert, &ui_font_16b);
  show(ui.alert, false);

  lv_timer_create(easeTimer, 33, nullptr);
  lv_timer_create(shimmerTimer, 16, nullptr);
  return ui.screen;
}

void gaugesUpdate(const UiModel& m, const uint16_t* plate) {
  const bool first = !ui.built;
  const uint32_t sig = signatureOf(m);
  if (first || sig != ui.signature) {
    ui.signature = sig;
    ui.built = true;
    fill(ui.screen, m.bg);
    fill(ui.bar, m.track);
    fill(ui.foot, mix(m.panel, m.bg, 75));
    buildColumn(m);
  }
  ui.easing = m.easing;
  ui.shimmer = m.shimmer;
  ui.gaugeShine = m.gaugeShine;

  if (!lv_color_eq(lv_obj_get_style_bg_color(ui.barFill, LV_PART_MAIN), rgb(m.progressColor)) || first)
    { fill(ui.barFill, m.progressColor); paintShine(m.progressColor); }
  const bool dry = m.mode == UI_DRY;
  ui.barTarget = dry ? m.dryProgress : m.progress;
  setText(ui.name, m.printer, m.printerColor);
  char head[16];
  snprintf(head, sizeof(head), m.ampm[0] ? "%s %s" : "%s", m.clock, m.ampm);
  setText(ui.job, dry ? head : m.job, mix(m.text, m.bg, 87));
  setText(ui.state, m.state, m.stateColor);
  fill(ui.dot, m.stateColor);
  for (int i = 0; i < 4; i++) {
    lv_obj_t* p = lv_obj_get_child(ui.pages, i);
    show(p, m.printerCount > 1 && i < m.printerCount);
    fill(p, i == m.printerIndex ? m.accent : 0x59636B);
  }
  show(ui.pages, m.printerCount > 1);

  // Panel and tile never show together, so one picture buffer is enough.
  const int at = plateGauge(m);
  const bool tile = at >= 0 && updatePlate(ui.plateTile, m, plate, 1);   // always the whole picture
  if (at < 0) ui.plateTile.gen = 0;
  show(ui.tile, tile);
  for (int i = 0; i < UI_GAUGES; i++) updateGauge(ui.gauge[i], m.gauge[i], i, m, tile && i == at);
  // Two gauges below the clock (no chamber sensor) sit centred under it.
  const bool two = m.mode != UI_PRINT && m.gauge[3].used && m.gauge[4].used && !m.gauge[5].used;
  const int shift = two ? (GAUGE_X[1] - GAUGE_X[0]) / 2 : 0;
  for (int i = 3; i < 5; i++)
    for (lv_obj_t* o : {ui.gauge[i].arc, ui.gauge[i].value, ui.gauge[i].sub, ui.gauge[i].label})
      if (lv_obj_get_style_translate_x(o, LV_PART_MAIN) != shift) lv_obj_set_style_translate_x(o, shift, 0);
  if (tile) {
    fill(ui.tile, m.panel);
    place(ui.tile, LV_ALIGN_DEFAULT, GAUGE_X[at % 3] - TILE / 2 - TILE_PAD + (at == 3 || at == 4 ? shift : 0),
          GAUGE_Y[at / 3] - TILE / 2 - TILE_PAD);
  }
  if (first) {   // no sweep from zero on the first frame
    for (GaugeUi& g : ui.gauge) { g.cur = g.target; setArc(g); }
    ui.barCur = ui.barTarget;
    lv_obj_set_width(ui.barFill, (int)(W * ui.barCur + 0.5f));
  }
  setText(ui.info, m.info, m.infoColor);
  clockFaceSet(ui.face, dry ? "" : m.clock, m.text);
  setText(ui.ampm, m.ampm, m.dim);
  show(ui.ampm, m.ampm[0] && !dry);
  dryingUpdate(m);
  setText(ui.date, m.date, m.dim);
  setText(ui.headline, m.headline, m.headlineColor);
  setText(ui.details, m.details, m.dim);

  for (int i = 0; i < m.amsCount && i < UI_AMS_UNITS; i++) if (ui.ams[i].panel) updateAms(ui.ams[i], m.ams[i], m);
  updateTop(m, plate);

  show(ui.alert, m.alert[0]);
  if (m.alert[0]) {
    fill(ui.alert, m.alertColor);
    setText(ui.alertText, m.alert, inkOn(m.alertColor));
    setText(ui.alertCode, m.alertCode, inkOn(m.alertColor));
  }

  char b[24];
  show(lv_obj_get_parent(ui.filament), m.filament[0]);
  fill(ui.filDot, m.filamentColor);
  setText(ui.filament, m.filament, m.text);
  snprintf(b, sizeof(b), "L%u/%u", m.layer, m.layers);
  setText(ui.layer, dry ? m.resting : b, m.text);
  show(lv_obj_get_parent(ui.layer), m.mode == UI_PRINT || dry);
  show(lv_obj_get_parent(ui.power), m.power[0]);
  setText(ui.powerIcon, LV_SYMBOL_CHARGE, 0xFFD400);
  setText(ui.power, m.power, m.text);
  show(lv_obj_get_parent(ui.door), m.door[0]);
  setText(ui.door, m.door, m.doorColor);
  show(lv_obj_get_parent(ui.speed), m.speed[0]);
  setText(ui.speed, m.speed, m.speedColor);
  show(lv_obj_get_parent(ui.rssi), m.rssi != 0);
  setText(ui.rssiIcon, LV_SYMBOL_WIFI, m.dim);
  snprintf(b, sizeof(b), "%d dBm", m.rssi);
  setText(ui.rssi, b, m.dim);
}

bool gaugesOwnsTouch(int16_t x, int16_t y) {
  if (ui.topH && x >= COL_X && x < COL_X + COL_W && y >= COL_Y && y < COL_Y + ui.topH) return true;
  if (!ui.name) return false;
  lv_area_t a;
  lv_obj_get_coords(ui.name, &a);
  return x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2;
}

#endif  // HAS_UI_LVGL
