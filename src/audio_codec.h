#pragma once
// The codec chip behind buzzer_backend_codec.cpp, one audio_codec_<chip>.cpp each.
// The bit clock already runs when these are called: 16 kHz, 16-bit stereo I2S.
#include <Arduino.h>
#include "config.h"

#if AUDIO_HAS_I2C_CODEC
bool audioCodecStart();      // reset, clocks, DAC on; false = a write was not answered
void audioCodecStandby();    // DAC and analog part off

// On the board's codec address, implemented by the backend.
bool audioCodecWrite(uint8_t reg, uint8_t val);
bool audioCodecRead(uint8_t reg, uint8_t& val);
#endif
