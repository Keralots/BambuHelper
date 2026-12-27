#ifndef SCREEN_GAUGES_H
#define SCREEN_GAUGES_H

// The 1024x600 print screen: six gauges and the finish time on the left, every
// AMS unit on the right, plate preview / temperature chart where units leave room.

#include <lvgl.h>
#include "ui_model.h"

typedef void (*GaugesTapCb)();

// `onName` runs when the printer name is tapped.
lv_obj_t* gaugesCreate(GaugesTapCb onName);
// `plate` = plateSize x plateSize native RGB565 pixels; must stay valid.
void gaugesUpdate(const UiModel& m, const uint16_t* plate);

// Side of the plate picture this model has room for, 0 = none.
int16_t gaugesPlateSize(const UiModel& m);

// The point belongs to one of this screen's own controls.
bool gaugesOwnsTouch(int16_t x, int16_t y);

#endif  // SCREEN_GAUGES_H
