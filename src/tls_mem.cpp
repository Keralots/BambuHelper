#include "tls_mem.h"

#if TLS_RECORDS_IN_PSRAM

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>

// The core libraries put everything of mbedTLS into internal RAM, and each printer
// connection holds two record buffers of 17 KB there for as long as it lives. Only
// blocks of that kind move; the small ones are keys and running cipher state, which
// want the fast memory.
static const size_t LARGE = 4096;

static void* tlsCalloc(size_t n, size_t size) {
  size_t bytes;
  if (__builtin_mul_overflow(n, size, &bytes)) return nullptr;
  const uint32_t inside = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, outside = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  return bytes >= LARGE ? heap_caps_calloc_prefer(1, bytes, 2, outside, inside)
                        : heap_caps_calloc(1, bytes, inside);
}

void tlsMemoryBegin() {
  if (!psramFound()) return;
  // Blocks handed out before this are freed correctly too: it is the same heap.
  if (mbedtls_platform_set_calloc_free(tlsCalloc, heap_caps_free) != 0)
    Serial.println("TLS: could not move the record buffers to PSRAM");
}

#endif  // TLS_RECORDS_IN_PSRAM
