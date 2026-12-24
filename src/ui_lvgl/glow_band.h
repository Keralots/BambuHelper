#ifndef GLOW_BAND_H
#define GLOW_BAND_H

// The edge glow as four translucent strips over whatever screen is up. What it
// announces and for how long is decided in display_edge_glow.cpp.

#include <lvgl.h>
#include <stdint.h>

struct GlowLook {
  bool     active;
  uint8_t  style;      // 0 sweep, 1 pulse, 2 storm
  bool     rainbow;
  uint32_t color;      // 0xRRGGBB, unless rainbow
  uint8_t  fade;       // 255 = full
};

// `buf` holds glowBandBytes() bytes, 4-byte aligned (PSRAM is fine).
size_t glowBandBytes(int w, int h);
void glowBandCreate(int w, int h, void* buf);
void glowBandSet(const GlowLook& look);    // call often; it paces its own drawing

#endif  // GLOW_BAND_H
