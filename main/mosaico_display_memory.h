#ifndef __MOSAICO_DISPLAY_MEMORY_H__
#define __MOSAICO_DISPLAY_MEMORY_H__

#include <stdlib.h>
#include "esp_heap_caps.h"

/* Force-included only for the Mosaico SPI panel IO and LVGL v9 bridge.
 * IDF 6.1.1 uses one calloc for the IO handle and its transaction pool.
 * esp_lvgl_adapter 0.8.0~1 uses one for the completion callback context.
 * The SPI ISR reads both, independently of pixel buffer DMA placement.
 * Keep the original NULL and free() contracts without a PSRAM fallback. */
#define calloc(count, size) heap_caps_calloc((count), (size), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

#endif /* __MOSAICO_DISPLAY_MEMORY_H__ */
