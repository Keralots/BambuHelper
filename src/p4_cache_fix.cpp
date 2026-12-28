// ESP32-P4 silicon bug, confirmed by Espressif (esp-idf #19369): with the L1 data
// cache arbiter in mode 1-3, one core polling a cached word can block the cache
// misses of the other until it takes an access fault at a valid address. ESP-IDF
// 6.1 selects mode 2 at boot. Mode 0 is safe. Drop this file once the core has the fix.
#include <sdkconfig.h>

#if defined(CONFIG_IDF_TARGET_ESP32P4) && CONFIG_ESP32P4_REV_MIN_FULL >= 300
#include <soc/cache_struct.h>

// Runs before the scheduler starts, where most of the crashes were.
__attribute__((constructor(101))) static void p4SafeCacheArbiter() {
  CACHE.l1_dcache_ctrl.l1_dcache_undef_op = 0;
}
#endif
