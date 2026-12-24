#ifndef SCREEN_BREAKOUT_H
#define SCREEN_BREAKOUT_H

// The Breakout clock at the full panel size. Plays itself; the digits hop when
// the minute changes.

#include <lvgl.h>
#include "ui_model.h"

lv_obj_t* breakoutCreate();
void breakoutUpdate(const UiClock& m);
int  breakoutWalls();         // cleared so far
void breakoutTick();          // moves the game; call it on every pass while it is on the glass

#endif  // SCREEN_BREAKOUT_H
