#ifndef BUZZER_BACKEND_H
#define BUZZER_BACKEND_H

#include <Arduino.h>

#include <math.h>
#include "settings.h"

extern int16_t buzzerTestVolume;   // percent while a test melody plays, else -1

// Peak of a tone at the volume in effect: half a dB per percent below 100.
inline int32_t audioTonePeak(int16_t full) {
  const uint8_t v = buzzerTestVolume >= 0 ? (uint8_t)buzzerTestVolume : buzzerSettings.volume;
  return v ? (int32_t)lroundf(full * powf(10.0f, ((float)v - 100.0f) / 40.0f)) : 0;
}

void buzzerBackendInit();
void buzzerBackendApplyStep(uint16_t freq);
void buzzerBackendStop();
void buzzerBackendTick();
void buzzerBackendShutdown();

#endif // BUZZER_BACKEND_H
