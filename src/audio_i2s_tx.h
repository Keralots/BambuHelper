#pragma once
// One 16-bit stereo Philips I2S TX channel for the tone backends, on the IDF 5
// channel driver (audio_i2s_tx.cpp). Every board with I2S audio is on core4;
// the legacy driver/i2s.h must not come back next to it (IDF 5 aborts at boot).

#include <Arduino.h>
#include "core_compat.h"

#if !CORE_IS_V3
#error "I2S audio backends need the core4 toolchain (platform = ${core4.platform})"
#endif

struct I2sTxConfig {
  int      port;
  uint32_t sampleRate;
  int      mclk;          // -1 = no MCLK output; otherwise 256 x sampleRate
  int      bclk;
  int      lrc;
  int      dout;
  int      dmaBufCount;
  int      dmaBufFrames;
};

bool   i2sTxBegin(const I2sTxConfig& cfg);   // starts clocking silence
size_t i2sTxWrite(const void* data, size_t bytes, uint32_t timeoutMs);
void   i2sTxEnd();                           // stops BCLK, frees the channel
