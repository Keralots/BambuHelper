#ifndef SCREEN_ERRORS_H
#define SCREEN_ERRORS_H

// Printer errors in full: every entry with its sentence, worst first, and a QR
// code to the portal, which links each code to its wiki page.

#include <lvgl.h>
#include "ui_model.h"

lv_obj_t* errorsCreate(void (*onClose)());
void errorsUpdate(const UiErrors& m);
// The list scrolls and the button closes; a tap anywhere else closes too.
bool errorsOwnsTouch(int16_t x, int16_t y);

#endif  // SCREEN_ERRORS_H
