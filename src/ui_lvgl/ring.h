#ifndef UI_RING_H
#define UI_RING_H

// The 240 degree ring of a gauge with a light that can run along its fill.

#include "lvgl.h"

struct RingShape;
struct Ring {
  lv_obj_t* img;
  lv_draw_buf_t* buf;               // nullptr = no memory: nothing is drawn
  const RingShape* shape;
  uint32_t bg, track, color;
  int deg;                          // filled part, 0..240
  int lightAt, light;               // 1/64 degree from the start; strength 0..255
};

// Two different sizes at most, see s_shape.
void ringCreate(Ring& g, lv_obj_t* parent, int cx, int cy, int radius, int width);
void ringColors(Ring& g, uint32_t bg, uint32_t track, uint32_t color);
void ringSet(Ring& g, int deg);
void ringLight(Ring& g, int at, int strength);   // strength 0 takes it away

#endif  // UI_RING_H
