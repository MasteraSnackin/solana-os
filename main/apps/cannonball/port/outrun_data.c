#include "outrun_data.h"
#include "outrun_data_priv.h"

#include <stdio.h>

/*
 * Container for the packed OutRun data image (PSRAM-only on Solana OS).
 * The badge has no dedicated OutRun flash partition; ROMs are packed from
 * microSD into PSRAM at boot via outrun_sdload.cpp.
 */

static const char *const region_name[OUTRUN_REGION_COUNT] = {
    "rom0", "rom1", "tiles", "sprites", "road", "z80", "pcm",
};

static const uint8_t *s_base;
static outrun_data_source_t s_source;

const uint8_t *outrun_data_flash_base(void)
{
    return NULL;
}

static bool validate(const outrun_data_header_t *h, uint32_t cap)
{
    if (h->magic != OUTRUN_DATA_MAGIC) {
        printf("[cannonball] no image (magic %08lx)\n", (unsigned long)h->magic);
        return false;
    }
    if (h->version != OUTRUN_DATA_VERSION) {
        printf("[cannonball] version %lu, expected %u\n",
               (unsigned long)h->version, OUTRUN_DATA_VERSION);
        return false;
    }
    if (h->total_size < sizeof(*h) || h->total_size > cap) {
        printf("[cannonball] total_size %lu does not fit %lu\n",
               (unsigned long)h->total_size, (unsigned long)cap);
        return false;
    }
    for (int i = 0; i < OUTRUN_REGION_COUNT; i++) {
        uint32_t off = h->region[i].offset;
        uint32_t sz = h->region[i].size;
        if (off < sizeof(*h) || sz > h->total_size || off > h->total_size - sz) {
            printf("[cannonball] region %d %s out of bounds\n", i, region_name[i]);
            return false;
        }
    }
    return true;
}

static void dump(const outrun_data_header_t *h)
{
    printf("[cannonball] image total %lu crc %08lx\n",
           (unsigned long)h->total_size, (unsigned long)h->crc32);
    for (int i = 0; i < OUTRUN_REGION_COUNT; i++) {
        printf("[cannonball]   %-7s off %lu size %lu\n", region_name[i],
               (unsigned long)h->region[i].offset,
               (unsigned long)h->region[i].size);
    }
}

bool outrun_data_try_flash(void)
{
    /* No dedicated flash image on Solana OS. */
    return false;
}

bool outrun_data_adopt_psram(const uint8_t *base, uint32_t cap)
{
    const outrun_data_header_t *h = (const outrun_data_header_t *)base;
    if (!validate(h, cap)) {
        printf("[cannonball] packed image failed validation\n");
        return false;
    }
    dump(h);
    s_base = base;
    s_source = OUTRUN_DATA_SOURCE_PSRAM;
    return true;
}

const uint8_t *outrun_data_base(void)
{
    return s_base;
}

outrun_data_source_t outrun_data_source(void)
{
    return s_source;
}

bool outrun_data_valid(void)
{
    return s_base != NULL;
}

void outrun_data_reset(void)
{
    s_base = NULL;
    s_source = OUTRUN_DATA_SOURCE_NONE;
}

const uint8_t *outrun_data_region(outrun_region_t region, uint32_t *size_out)
{
    if (size_out) {
        *size_out = 0;
    }
    if (region < 0 || region >= OUTRUN_REGION_COUNT || !s_base) {
        return NULL;
    }
    const outrun_data_header_t *h = (const outrun_data_header_t *)s_base;
    if (h->region[region].size == 0) {
        return NULL;
    }
    if (size_out) {
        *size_out = h->region[region].size;
    }
    return s_base + h->region[region].offset;
}
