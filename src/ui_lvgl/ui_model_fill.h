#ifndef UI_MODEL_FILL_H
#define UI_MODEL_FILL_H

#include "ui_model.h"

// loop() side of the model. Everything but the plate picture.
void uiModelFill(UiModel& m, uint8_t slot, UiMode mode);
void uiErrorsFill(UiErrors& m, uint8_t slot);
void uiClockFill(UiClock& m);
void uiDryingFill(UiDrying& m, uint8_t slot);
// The screen loop() is on is a message. Cheap, for every pass.
bool uiIsMessage();
// False = nothing to say after all; keep what is shown.
bool uiMessageFill(UiMessage& m);
// Temperature history of every printer; call on each pass, it paces itself.
void uiModelSample();

#endif  // UI_MODEL_FILL_H
