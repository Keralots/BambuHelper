#include "knob.h"
#include "config.h"

#if HAS_KNOB

// One full quadrature cycle per detent, and a detent always rests with A high while
// B is undefined there. So a detent counts when A comes back high, and only if the
// steps since the last rest point clearly one way: B flickering at rest adds nothing.
static volatile int8_t  steps   = 0;
static volatile int16_t detents = 0;
static volatile uint8_t prevAB  = 3;

static void IRAM_ATTR onEdge() {
  static const int8_t DRAM_ATTR dir[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
  const uint8_t ab = (digitalRead(KNOB_PIN_A) << 1) | digitalRead(KNOB_PIN_B);
  if (ab == prevAB) return;
  steps = steps + dir[(prevAB << 2) | ab];
  const bool aRose = (ab & 2) && !(prevAB & 2);
  prevAB = ab;
  if (!aRose) return;
  if (steps <= -2)     detents = detents + 1;   // clockwise: B falls first
  else if (steps >= 2) detents = detents - 1;
  steps = 0;
}

void knobInit() {
  pinMode(KNOB_PIN_A, INPUT_PULLUP);
  pinMode(KNOB_PIN_B, INPUT_PULLUP);
  prevAB = (digitalRead(KNOB_PIN_A) << 1) | digitalRead(KNOB_PIN_B);
  attachInterrupt(digitalPinToInterrupt(KNOB_PIN_A), onEdge, CHANGE);
  attachInterrupt(digitalPinToInterrupt(KNOB_PIN_B), onEdge, CHANGE);
}

int16_t knobTake() {
  noInterrupts();
  const int16_t n = detents;
  detents = 0;
  interrupts();
  return n;
}

#endif // HAS_KNOB
