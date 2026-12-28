#include "hosted_mem.h"

#if WIFI_VIA_COPROCESSOR
#include <esp_heap_caps.h>
extern "C" {
#include <esp_hosted_os_abstraction.h>
}

// ESP-Hosted reads what the C6 has queued into one block (28 KB seen), which
// internal RAM may not have. Those blocks go to PSRAM, single packets only when
// internal RAM is out. 128 = L2 cache line, required for DMA from PSRAM.
static void* hostedAlloc(size_t size, size_t align) {
  constexpr uint32_t CAPS = MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
  constexpr size_t PACKET_MAX = 2048, LINE = 128;
  void* p = size <= PACKET_MAX ? heap_caps_aligned_alloc(align, size, CAPS | MALLOC_CAP_INTERNAL) : nullptr;
  if (!p) p = heap_caps_aligned_alloc(LINE, (size + LINE - 1) & ~(LINE - 1), CAPS | MALLOC_CAP_SPIRAM);
  return p ? p : heap_caps_aligned_alloc(align, size, CAPS | MALLOC_CAP_INTERNAL);
}

void hostedMemoryBegin() {
  // The core keeps mallocs up to 4 KB internal, and lwIP may queue 64 KB per
  // connection in such pieces: one portal page load took all of it.
  heap_caps_malloc_extmem_enable(128);
  g_hosted_osi_funcs._h_malloc_align = hostedAlloc;
}
#endif
