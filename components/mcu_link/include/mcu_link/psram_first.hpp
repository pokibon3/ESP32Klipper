// Many small blocks that live long (the MCU's message tables, the objects
// of [exclude_object]) would fill the internal RAM: malloc() keeps blocks
// below SPIRAM_MALLOC_ALWAYSINTERNAL there.  While a PsramFirst exists,
// malloc() takes PSRAM first (as for printer.cfg in apps/plotter).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "sdkconfig.h"
#endif

namespace kl {

struct PsramFirst {
#if defined(ESP_PLATFORM) && CONFIG_SPIRAM_USE_MALLOC
    PsramFirst() { heap_caps_malloc_extmem_enable(0); }
    ~PsramFirst() {
        heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
    }
#else
    PsramFirst() {}
#endif
    PsramFirst(const PsramFirst &) = delete;
    PsramFirst &operator=(const PsramFirst &) = delete;
};

} // namespace kl
