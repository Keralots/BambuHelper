#pragma once
// One RMT TX channel for a WS2812 pixel, on Arduino-ESP32 2.x and 3.x+
// (2.x hands out an rmt_obj_t*, 3.x addresses the channel by pin).

#include "core_compat.h"
#include <esp32-hal-rmt.h>

struct CompatRmtTx {
#if CORE_IS_V3
  int8_t pin = -1;
#else
  rmt_obj_t* obj = nullptr;
#endif
};

inline bool compatRmtActive(const CompatRmtTx& t) {
#if CORE_IS_V3
  return t.pin >= 0;
#else
  return t.obj != nullptr;
#endif
}

// tickNs = length of one duration unit in rmt_data_t.
inline bool compatRmtBegin(CompatRmtTx& t, uint8_t pin, uint32_t tickNs) {
#if CORE_IS_V3
  if (!rmtInit(pin, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_1, 1000000000UL / tickNs)) return false;
  t.pin = (int8_t)pin;
  return true;
#else
  t.obj = rmtInit(pin, RMT_TX_MODE, RMT_MEM_64);
  if (!t.obj) return false;
  rmtSetTick(t.obj, tickNs);
  return true;
#endif
}

inline void compatRmtWrite(CompatRmtTx& t, rmt_data_t* data, size_t n) {
#if CORE_IS_V3
  rmtWrite(t.pin, data, n, RMT_WAIT_FOR_EVER);
#else
  rmtWriteBlocking(t.obj, data, n);
#endif
}

inline void compatRmtEnd(CompatRmtTx& t) {
  if (!compatRmtActive(t)) return;
#if CORE_IS_V3
  rmtDeinit(t.pin);
  t.pin = -1;
#else
  rmtDeinit(t.obj);
  t.obj = nullptr;
#endif
}
