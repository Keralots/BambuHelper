#include "audio_codec.h"

#if defined(BOARD_HAS_ES8311_AUDIO)

#ifndef AUDIO_CODEC_VOLUME
#define AUDIO_CODEC_VOLUME  75    // percent
#endif

namespace {
// ES8311 register addresses
constexpr uint8_t ES_REG_RESET  = 0x00;
constexpr uint8_t ES_REG_CLK1   = 0x01;
constexpr uint8_t ES_REG_CLK2   = 0x02;
constexpr uint8_t ES_REG_CLK3   = 0x03;
constexpr uint8_t ES_REG_CLK4   = 0x04;
constexpr uint8_t ES_REG_CLK5   = 0x05;
constexpr uint8_t ES_REG_CLK6   = 0x06;
constexpr uint8_t ES_REG_CLK7   = 0x07;
constexpr uint8_t ES_REG_CLK8   = 0x08;
constexpr uint8_t ES_REG_SDP_IN = 0x09;
constexpr uint8_t ES_REG_SDP_OUT = 0x0A;
constexpr uint8_t ES_REG_SYS_0D = 0x0D;
constexpr uint8_t ES_REG_SYS_0E = 0x0E;
constexpr uint8_t ES_REG_SYS_12 = 0x12;
constexpr uint8_t ES_REG_SYS_13 = 0x13;
constexpr uint8_t ES_REG_ADC_1C = 0x1C;
constexpr uint8_t ES_REG_DAC_31 = 0x31;
constexpr uint8_t ES_REG_DAC_32 = 0x32;
constexpr uint8_t ES_REG_DAC_37 = 0x37;
}  // namespace

bool audioCodecStart() {
  // Reset (20 ms settling required)
  if (!audioCodecWrite(ES_REG_RESET, 0x1F)) return false;
  delay(20);
  if (!audioCodecWrite(ES_REG_RESET, 0x00)) return false;
  if (!audioCodecWrite(ES_REG_RESET, 0x80)) return false;

  // Clock registers - tuned for ESP32 I2S master providing 4.096 MHz MCLK
  if (!audioCodecWrite(ES_REG_CLK1, 0x3F)) return false;
  if (!audioCodecWrite(ES_REG_CLK2, 0x00)) return false;
  if (!audioCodecWrite(ES_REG_CLK3, 0x10)) return false;
  if (!audioCodecWrite(ES_REG_CLK4, 0x10)) return false;
  if (!audioCodecWrite(ES_REG_CLK5, 0x00)) return false;

  uint8_t reg06 = 0;
  audioCodecRead(ES_REG_CLK6, reg06);
  reg06 = (reg06 & 0xE0) | 0x03;
  if (!audioCodecWrite(ES_REG_CLK6, reg06)) return false;

  if (!audioCodecWrite(ES_REG_CLK7, 0x00)) return false;
  if (!audioCodecWrite(ES_REG_CLK8, 0xFF)) return false;

  // I2S slave mode
  uint8_t reg00 = 0;
  if (!audioCodecRead(ES_REG_RESET, reg00)) return false;
  reg00 &= 0xBF;
  if (!audioCodecWrite(ES_REG_RESET, reg00)) return false;

  // 16-bit I2S format
  if (!audioCodecWrite(ES_REG_SDP_IN,  0x0C)) return false;
  if (!audioCodecWrite(ES_REG_SDP_OUT, 0x0C)) return false;

  // System power-up
  if (!audioCodecWrite(ES_REG_SYS_0D, 0x01)) return false;
  if (!audioCodecWrite(ES_REG_SYS_0E, 0x02)) return false;
  if (!audioCodecWrite(ES_REG_SYS_12, 0x00)) return false;
  if (!audioCodecWrite(ES_REG_SYS_13, 0x10)) return false;

  if (!audioCodecWrite(ES_REG_ADC_1C, 0x6A)) return false;
  if (!audioCodecWrite(ES_REG_DAC_37, 0x08)) return false;

  uint8_t vol = (AUDIO_CODEC_VOLUME == 0) ? 0 : (uint8_t)(((AUDIO_CODEC_VOLUME * 256) / 100) - 1);
  if (!audioCodecWrite(ES_REG_DAC_32, vol)) return false;

  uint8_t reg31 = 0;
  audioCodecRead(ES_REG_DAC_31, reg31);
  reg31 &= ~0x60;
  if (!audioCodecWrite(ES_REG_DAC_31, reg31)) return false;
  return true;
}

void audioCodecStandby() {
  audioCodecWrite(ES_REG_SYS_0D, 0x00);  // power down DAC
  audioCodecWrite(ES_REG_SYS_0E, 0x00);  // power down analog
}

#endif  // BOARD_HAS_ES8311_AUDIO
