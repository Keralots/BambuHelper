#ifndef KNOB_H
#define KNOB_H

#include <Arduino.h>

// Rotary encoder on KNOB_PIN_A / KNOB_PIN_B (HAS_KNOB boards).
void knobInit();
// Detents turned since the last call, clockwise positive.
int16_t knobTake();

#endif // KNOB_H
