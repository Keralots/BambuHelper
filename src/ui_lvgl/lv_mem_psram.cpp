// LVGL's own memory: objects, styles, labels. Thousands of small blocks, which the
// heap would keep in internal RAM, each with its overhead. Internal RAM is only the
// reserve when PSRAM has run out.
#include "config.h"

#if HAS_UI_LVGL
#include <esp_heap_caps.h>
#include <lvgl.h>

#if LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM

static const uint32_t FIRST = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, RESERVE = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

extern "C" {
void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void*, size_t) { return nullptr; }
void lv_mem_remove_pool(lv_mem_pool_t) {}
void* lv_malloc_core(size_t size) { return heap_caps_malloc_prefer(size, 2, FIRST, RESERVE); }
void* lv_realloc_core(void* p, size_t size) { return heap_caps_realloc_prefer(p, size, 2, FIRST, RESERVE); }
void lv_free_core(void* p) { heap_caps_free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t*) {}
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
}

#endif
#endif  // HAS_UI_LVGL
