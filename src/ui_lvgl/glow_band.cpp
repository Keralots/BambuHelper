#include "config.h"
#if HAS_UI_LVGL

#include "glow_band.h"
#include <math.h>
#include <string.h>

static const int T = 18;                      // band thickness, px
static const uint32_t LAP_MS = 2000, PULSE_MS = 2000, FRAME_MS = 33;
static const int STORM_SEG = 16;              // px along the edge per bolt segment

static struct {
  int       w, h;
  lv_obj_t* strip[4];                         // top, right, bottom, left
  uint32_t* px[4];                            // ARGB8888
  GlowLook  look;
  uint32_t  last;
  bool      shown;
} g;

static int stripW(int s) { return s % 2 ? T : g.w; }
static int stripH(int s) { return s % 2 ? g.h - 2 * T : T; }

size_t glowBandBytes(int w, int h) { return (size_t)(2 * w * T + 2 * (h - 2 * T) * T) * 4; }

static uint32_t hue(uint32_t h) {
  h %= 360;
  const uint32_t up = h % 60 * 255 / 60, down = 255 - up;
  switch (h / 60) {
    case 0:  return 0xFF0000 | up << 8;
    case 1:  return down << 16 | 0x00FF00;
    case 2:  return 0x00FF00 | up;
    case 3:  return down << 8 | 0x0000FF;
    case 4:  return up << 16 | 0x0000FF;
    default: return 0xFF0000 | down;
  }
}

static uint32_t mixHash(uint32_t x) {
  x ^= x >> 15;
  x *= 0x85EBCA6Bu;
  return x ^ x >> 13;
}

void glowBandCreate(int w, int h, void* buf) {
  memset(&g, 0, sizeof(g));
  g.w = w;
  g.h = h;
  uint32_t* p = (uint32_t*)buf;
  const int x[4] = {0, w - T, 0, 0}, y[4] = {0, T, h - T, T};
  for (int s = 0; s < 4; s++) {
    g.px[s] = p;
    p += stripW(s) * stripH(s);
    g.strip[s] = lv_canvas_create(lv_layer_top());
    lv_canvas_set_buffer(g.strip[s], g.px[s], stripW(s), stripH(s), LV_COLOR_FORMAT_ARGB8888);
    lv_obj_set_pos(g.strip[s], x[s], y[s]);
    lv_obj_add_flag(g.strip[s], LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(g.strip[s], LV_OBJ_FLAG_CLICKABLE);
  }
}

// One frame. q runs clockwise along the outer edge from the top left corner.
static void paint(uint32_t now) {
  const int perim = 2 * (g.w + g.h), tail = perim / 4;
  const int head = (int)((uint64_t)(now % LAP_MS) * perim / LAP_MS);
  const uint32_t hueShift = now / 16;
  const uint32_t seed = now / 50 * 0x9E3779B9u;
  const uint32_t breath = (uint32_t)(40 + 215 * (0.5f - 0.5f * cosf(now % PULSE_MS * 6.2831853f / PULSE_MS)));
  uint32_t rowA[T];                           // strong outside, fading inwards
  for (int t = 0; t < T; t++) rowA[t] = 255 - (uint32_t)t * 235 / (T - 1);

  for (int s = 0; s < 4; s++) {
    const int len = s % 2 ? stripH(s) : stripW(s);
    for (int i = 0; i < len; i++) {
      const int q = s == 0 ? i : s == 1 ? g.w + T + i : s == 2 ? g.w + g.h + g.w - 1 - i : 2 * g.w + 2 * g.h - T - 1 - i;
      uint32_t a = breath, c = g.look.rainbow ? hue(hueShift) : g.look.color, h1 = 0, h2 = 0;
      if (g.look.style != 1) {
        int d = head - q;
        if (d < 0) d += perim;
        const uint32_t f = d < tail ? (uint32_t)(tail - d) * 255 / tail : 0;
        a = g.look.style == 0 ? f * f >> 8 : f;
        if (g.look.style == 2) {
          const uint32_t seg = q / STORM_SEG;
          h1 = mixHash(seg * 2654435761u ^ seed);
          h2 = mixHash(seg * 0x9E3779B9u ^ seed * 3u);
        } else if (g.look.rainbow) {
          c = hue((uint32_t)q * 360 / perim + hueShift);
        }
      }
      a = a * g.look.fade / 255;
      // In a corner both edges shine: fade by the distance to the nearer one.
      const int edge = s % 2 ? T : LV_MIN(i, len - 1 - i);
      for (int t = 0; t < T; t++) {
        uint32_t pa, pc = c;
        if (a == 0) {
          pa = 0;
        } else if (g.look.style == 2) {
          // Two bolts, each on a random row per segment: bright core, dim halo.
          const int b1 = LV_ABS(t - (int)(h1 % T)), b2 = LV_ABS(t - (int)(h2 % T));
          const int near = LV_MIN(b1, b2);
          pa = a * (near <= 1 ? 255 : near <= 3 ? 130 : 24) >> 8;
          if (g.look.rainbow) pc = hue(b1 <= b2 ? h1 : h2);
        } else {
          pa = a * rowA[LV_MIN(t, edge)] >> 8;
        }
        const uint32_t v = pa << 24 | pc;
        switch (s) {
          case 0:  g.px[0][t * g.w + i] = v; break;
          case 1:  g.px[1][i * T + T - 1 - t] = v; break;
          case 2:  g.px[2][(T - 1 - t) * g.w + i] = v; break;
          default: g.px[3][i * T + t] = v; break;
        }
      }
    }
    lv_obj_invalidate(g.strip[s]);
  }
}

void glowBandSet(const GlowLook& look) {
  g.look = look;
  if (look.active != g.shown) {
    g.shown = look.active;
    if (look.active) paint(lv_tick_get());    // never show the buffers' old content
    for (lv_obj_t* o : g.strip) {
      if (look.active) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    g.last = lv_tick_get();
    return;
  }
  if (!look.active || lv_tick_elaps(g.last) < FRAME_MS) return;
  g.last = lv_tick_get();
  paint(g.last);
}

#endif  // HAS_UI_LVGL
