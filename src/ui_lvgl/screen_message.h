#ifndef SCREEN_MESSAGE_H
#define SCREEN_MESSAGE_H

// One screen for everything that is a message rather than a dashboard: WiFi
// setup, connecting, firmware update, portal PIN, plug confirm, printer off.

#include <lvgl.h>
#include "ui_model.h"

lv_obj_t* messageCreate();
void messageUpdate(const UiMessage& m);

#endif  // SCREEN_MESSAGE_H
