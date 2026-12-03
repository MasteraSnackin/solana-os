#include "outrun_alloc.hpp"

#include <cstdlib>
#include "esp_heap_caps.h"

extern "C" void *outrun_psram_alloc(size_t bytes)
{
    void *p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        p = malloc(bytes);
    }
    return p;
}

extern "C" void outrun_psram_free(void *p)
{
    free(p);
}

extern "C" void *outrun_sram_alloc(size_t bytes)
{
    void *p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!p) {
        p = malloc(bytes);
    }
    return p;
}

extern "C" void outrun_sram_free(void *p)
{
    free(p);
}
