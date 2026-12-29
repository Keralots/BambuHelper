#ifndef SCREEN_DRYING_H
#define SCREEN_DRYING_H

// The AMS units that are drying, in place of the gauges: a part of the gauges
// screen, which keeps its header, AMS column and bottom bar.

#include "lvgl.h"
#include "ui_model.h"

void dryingCreate(lv_obj_t* screen, int x, int y, int w, int h);
void dryingUpdate(const UiModel& m);   // hides itself in every other mode

#endif  // SCREEN_DRYING_H
