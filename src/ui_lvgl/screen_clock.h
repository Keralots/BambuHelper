#ifndef SCREEN_CLOCK_H
#define SCREEN_CLOCK_H

// The clock screen, with a card per printer underneath when asked for.

#include <lvgl.h>
#include "ui_model.h"

lv_obj_t* clockCreate();
void clockUpdate(const UiClock& m);

#endif  // SCREEN_CLOCK_H
