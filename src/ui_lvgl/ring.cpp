#include "config.h"
#if HAS_UI_LVGL

#include "ring.h"
#include <math.h>
#include <stdlib.h>

// The ring is a picture of our own: a table lists its pixels by angle, so a step
// of the fill or of the light repaints a few degrees instead of whole arcs.
static const int RING_SPILL = 11;
static const int RING_A0 = -20, RING_A1 = 260, LIGHT_HALF = 30;   // degrees from the start of the scale
struct RingPx { uint16_t x, y; int16_t angle; uint8_t cover, spill; };   // angle in 1/64 degree
// One table per size, shared by every ring of that size.
struct RingShape {
  int      radius, width, cx, w, h;
  int      soft;                    // how fast an edge fades: more pixels per degree on a large ring
  RingPx*  px;
  uint16_t at[RING_A1 - RING_A0 + 1];
};
static RingShape s_shape[2];
static uint8_t   s_bell[LIGHT_HALF * 4 + 1];

static const RingShape* shapeFor(int radius, int width) {
  RingShape* s = nullptr;
  for (RingShape& e : s_shape) {
    if (e.px && e.radius == radius && e.width == width) return &e;
    if (!e.px && !s) s = &e;
  }
  if (!s) return nullptr;
  *s = {};
  s->radius = radius;
  s->width = width;
  s->cx = radius + RING_SPILL + 1;
  s->w = 2 * s->cx;
  s->h = s->cx + radius / 2 + RING_SPILL + 6;
  s->soft = (int)((radius - width / 2) * (float)M_PI / 180 * 8 + 0.5f);
  for (int i = 0; i <= LIGHT_HALF * 4; i++) {
    const float c = cosf(i * (float)M_PI / (LIGHT_HALF * 8));
    s_bell[i] = (uint8_t)(255 * c * c * c + 0.5f);
  }
  for (int pass = 0; pass < 2; pass++) {
    static uint16_t fillAt[RING_A1 - RING_A0];
    for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) {
      const float dx = x + 0.5f - s->cx, dy = y + 0.5f - s->cx, r = sqrtf(dx * dx + dy * dy);
      const float out = fmaxf(r - radius, radius - width - r);      // to the nearer edge, > 0 outside of the ring
      if (out >= RING_SPILL) continue;
      float a = atan2f(dy, dx) * 180 / (float)M_PI - 150;
      if (a < -60) a += 360;
      if (a < RING_A0 || a >= RING_A1) continue;
      const int d = (int)floorf(a) - RING_A0;
      if (!pass) { s->at[d + 1]++; continue; }
      const float cover = 0.5f - out, v = out > 0 ? 1 - out / RING_SPILL : 1;
      s->px[fillAt[d]++] = {(uint16_t)x, (uint16_t)y, (int16_t)(a * 64),
                             (uint8_t)(255 * (cover < 0 ? 0 : cover > 1 ? 1 : cover)), (uint8_t)(255 * v * v)};
    }
    if (pass) break;
    for (int d = 0; d < RING_A1 - RING_A0; d++) { s->at[d + 1] += s->at[d]; fillAt[d] = s->at[d]; }
    s->px = (RingPx*)lv_malloc(s->at[RING_A1 - RING_A0] * sizeof(RingPx));
    if (!s->px) return nullptr;
  }
  return s;
}

static inline uint32_t blendRgb(uint32_t a, uint32_t b, uint32_t t) {   // t = 0..255
  t += t >> 7;
  const uint32_t rb = ((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF;
  return rb | (((a & 0x00FF00) * (256 - t) + (b & 0x00FF00) * t) >> 8 & 0x00FF00);
}
// How far 1/64 degrees reach over a pixel's edge, 0..255.
static inline uint32_t over(int d, int soft) { const int v = 128 + d * soft / 2; return v < 0 ? 0 : v > 255 ? 255 : v; }

// Repaints the ring from degree `from` to `to`.
static void paint(Ring& g, int from, int to) {
  if (!g.buf) return;
  const RingShape& s = *g.shape;
  if (from < RING_A0) from = RING_A0;
  if (to > RING_A1) to = RING_A1;
  if (from >= to) return;
  int x0 = s.w, y0 = s.h, x1 = -1, y1 = -1;
  const int end = g.deg * 64;
  uint8_t* const base = g.buf->data;
  const uint32_t stride = g.buf->header.stride;
  for (const RingPx *p = s.px + s.at[from - RING_A0], *e = s.px + s.at[to - RING_A0]; p < e; p++) {
    // Only pixels next to an end of the scale or of the fill need the soft edge.
    const int a = p->angle;
    const uint32_t inScale = a > 64 && a < 240 * 64 - 64 ? 255 : (over(a, s.soft) * over(240 * 64 - a, s.soft)) >> 8;
    const uint32_t filled = a > 64 && a < end - 64 ? 255 : g.deg > 0 ? (over(end - a, s.soft) * over(a, s.soft)) >> 8 : 0;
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
  lv_obj_get_coords(g.img, &at);
  const lv_area_t dirty = {at.x1 + x0, at.y1 + y0, at.x1 + x1, at.y1 + y1};
  if (x1 >= 0) lv_obj_invalidate_area(g.img, &dirty);
}

void ringColors(Ring& g, uint32_t bg, uint32_t track, uint32_t color) {
  if (!g.buf || (g.bg == bg && g.track == track && g.color == color)) return;
  if (g.bg != bg || lv_image_get_src(g.img) == nullptr) {
    const uint16_t c = (bg >> 8 & 0xF800) | (bg >> 5 & 0x07E0) | (bg >> 3 & 0x1F);
    for (int y = 0; y < g.shape->h; y++) {
      uint16_t* row = (uint16_t*)(g.buf->data + y * g.buf->header.stride);
      for (int x = 0; x < g.shape->w; x++) row[x] = c;
    }
  }
  g.bg = bg; g.track = track; g.color = color;
  if (!lv_image_get_src(g.img)) lv_image_set_src(g.img, g.buf);
  paint(g, RING_A0, RING_A1);
}

// Moves the light; strength 0 takes it away.
void ringLight(Ring& g, int at, int strength) {
  if (!g.light && !strength) return;
  int from = 999, to = -999;
  auto add = [&](int a) { from = LV_MIN(from, a / 64 - LIGHT_HALF - 1); to = LV_MAX(to, a / 64 + LIGHT_HALF + 2); };
  if (g.light) add(g.lightAt);
  if (strength) add(at);
  g.lightAt = at; g.light = strength;
  paint(g, from, LV_MIN(to, g.deg + 2));
}

void ringSet(Ring& g, int deg) {
  if (deg == g.deg) return;
  const int was = g.deg < 0 ? 0 : g.deg;
  g.deg = deg;
  paint(g, LV_MIN(was, deg) - 2, LV_MAX(was, deg) + 2);
}

void ringCreate(Ring& g, lv_obj_t* parent, int cx, int cy, int radius, int width) {
  g = {};
  g.img = lv_image_create(parent);
  g.shape = shapeFor(radius, width);
  if (g.shape) {
    lv_obj_set_pos(g.img, cx - g.shape->cx, cy - g.shape->cx);
    g.buf = lv_draw_buf_create(g.shape->w, g.shape->h, LV_COLOR_FORMAT_RGB565, 0);
  }
  g.bg = g.track = g.color = 0xFF000000;         // no colours yet
  g.deg = -1;
}

#endif  // HAS_UI_LVGL
