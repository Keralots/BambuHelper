#ifndef SCREEN_DRYING_H
#define SCREEN_DRYING_H

// Every AMS unit that is drying, side by side. Opened by a tap during a print.

#include <lvgl.h>
#include "ui_model.h"

lv_obj_t* dryingCreate();
void dryingUpdate(const UiDrying& m);

#endif  // SCREEN_DRYING_H
