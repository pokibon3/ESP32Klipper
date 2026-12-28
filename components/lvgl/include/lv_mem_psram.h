// LVGL's memory (objects, styles, temporary masks).  On boards with PSRAM it
// goes there: these are small blocks, which malloc() would keep in the
// scarce internal RAM (< SPIRAM_MALLOC_ALWAYSINTERNAL).  The draw buffers
// are allocated by the board components and stay in internal RAM.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if defined(ESP_PLATFORM) && CONFIG_SPIRAM
#include "esp_heap_caps.h"

static inline void *
lv_psram_malloc(size_t size)
{
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_8BIT);
}

static inline void *
lv_psram_realloc(void *p, size_t size)
{
    return heap_caps_realloc_prefer(p, size, 2,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                    MALLOC_CAP_8BIT);
}
#else
#define lv_psram_malloc malloc
#define lv_psram_realloc realloc
#endif
