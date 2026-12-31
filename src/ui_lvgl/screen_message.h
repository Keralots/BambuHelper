#ifndef SCREEN_MESSAGE_H
#define SCREEN_MESSAGE_H

// One screen for everything that is a message rather than a dashboard: WiFi
// setup, connecting, firmware update, portal PIN, plug confirm, printer off.

#include <lvgl.h>
#include "ui_model.h"

// onButton gets the index into UiMessage::button.
lv_obj_t* messageCreate(void (*onButton)(int));
void messageUpdate(const UiMessage& m);
bool messageOwnsTouch(int16_t x, int16_t y);   // on one of its buttons

#endif  // SCREEN_MESSAGE_H
