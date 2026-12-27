#ifndef CLOCK_FACE_H
#define CLOCK_FACE_H

// "HH:MM" as three labels: Inter's colon sits on the baseline, so it is lifted
// to the middle of the digits, and it blinks once a second.

#include <lvgl.h>
#include <stdint.h>

struct ClockFace {
  lv_obj_t *row, *hours, *colon, *minutes;
};

// `font` holds the digits and the colon only.
void clockFaceCreate(ClockFace& f, lv_obj_t* parent, const lv_font_t* font);
void clockFaceSet(ClockFace& f, const char* time, uint32_t color);   // "" hides it

#endif  // CLOCK_FACE_H
