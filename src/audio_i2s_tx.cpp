// I2S TX on the IDF 5 channel driver. See audio_i2s_tx.h.
#include "core_compat.h"

#if defined(BOARD_HAS_ES8311_AUDIO) || defined(BOARD_HAS_NS4168_AUDIO)

#include "audio_i2s_tx.h"
#include <driver/i2s_std.h>

static i2s_chan_handle_t s_tx = nullptr;

static gpio_num_t pinOrUnused(int pin) {
  return pin >= 0 ? (gpio_num_t)pin : I2S_GPIO_UNUSED;
}

bool i2sTxBegin(const I2sTxConfig& c) {
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG((i2s_port_t)c.port, I2S_ROLE_MASTER);
  chan.dma_desc_num  = c.dmaBufCount;
  chan.dma_frame_num = c.dmaBufFrames;
  chan.auto_clear    = true;            // underrun plays silence, not the last buffer
  if (i2s_new_channel(&chan, &s_tx, nullptr) != ESP_OK) {
    Serial.println("I2S: new channel failed");
    s_tx = nullptr;
    return false;
  }

  i2s_std_config_t std = {
    .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(c.sampleRate),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = pinOrUnused(c.mclk),
      .bclk = pinOrUnused(c.bclk),
      .ws   = pinOrUnused(c.lrc),
      .dout = pinOrUnused(c.dout),
      .din  = I2S_GPIO_UNUSED,
      .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
    },
  };
  std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

  if (i2s_channel_init_std_mode(s_tx, &std) != ESP_OK || i2s_channel_enable(s_tx) != ESP_OK) {
    Serial.println("I2S: std init failed");
    i2s_del_channel(s_tx);
    s_tx = nullptr;
    return false;
  }
  return true;
}

size_t i2sTxWrite(const void* data, size_t bytes, uint32_t timeoutMs) {
  if (!s_tx) return 0;
  size_t written = 0;
  i2s_channel_write(s_tx, data, bytes, &written, timeoutMs);
  return written;
}

void i2sTxEnd() {
  if (!s_tx) return;
  i2s_channel_disable(s_tx);
  i2s_del_channel(s_tx);
  s_tx = nullptr;
}

#endif
