// Weighted random card selection from the on-card PKIX v2 index
// (same layout as the Arduino kit CardPicker.h).
//
// Index file layout (little-endian):
//   char[4] "PKIX" | u16 version=2 | u32 slotBytes | u32 count |
//   u32 totalWeight | u32 crc32 | u32 cumulative[count]
// crc32 (standard CRC-32) covers the cumulative table.
// cumulative[i] = sum of weights of cards 0..i.
//
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t (*pkcard_rng_fn)(void *ctx);

typedef struct {
    const uint8_t *cum;
    uint32_t slot_bytes;
    uint32_t count;
    uint32_t total;
} pkcard_picker_t;

enum { PKCARD_PICKER_HEADER_BYTES = 22 };

static inline uint16_t pkcard_rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t pkcard_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint32_t pkcard_crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

static inline uint32_t pkcard_cumulative(const pkcard_picker_t *p, uint32_t i)
{
    return pkcard_rd32(p->cum + (size_t)i * 4);
}

static inline bool pkcard_picker_load(pkcard_picker_t *p, const uint8_t *buf, size_t len)
{
    if (!p || !buf || len < PKCARD_PICKER_HEADER_BYTES || memcmp(buf, "PKIX", 4) != 0) {
        return false;
    }
    uint16_t version = pkcard_rd16(buf + 4);
    p->slot_bytes = pkcard_rd32(buf + 6);
    p->count = pkcard_rd32(buf + 10);
    p->total = pkcard_rd32(buf + 14);
    uint32_t crc = pkcard_rd32(buf + 18);
    if (version != 2 || p->count == 0 || p->total == 0) {
        return false;
    }
    if (len < PKCARD_PICKER_HEADER_BYTES + (size_t)p->count * 4) {
        return false;
    }
    p->cum = buf + PKCARD_PICKER_HEADER_BYTES;
    if (pkcard_crc32(p->cum, (size_t)p->count * 4) != crc) {
        return false;
    }
    if (pkcard_cumulative(p, p->count - 1) != p->total) {
        return false;
    }
    for (uint32_t i = 1; i < p->count; i++) {
        if (pkcard_cumulative(p, i) <= pkcard_cumulative(p, i - 1)) {
            return false;
        }
    }
    return true;
}

static inline uint32_t pkcard_picker_weight(const pkcard_picker_t *p, uint32_t i)
{
    return pkcard_cumulative(p, i) - (i ? pkcard_cumulative(p, i - 1) : 0);
}

static inline uint32_t pkcard_picker_draw(const pkcard_picker_t *p, pkcard_rng_fn rng, void *ctx)
{
    uint32_t limit = (uint32_t)(0xFFFFFFFFull - (0x100000000ull % p->total));
    uint32_t r;
    do {
        r = rng(ctx);
    } while (r > limit);
    r %= p->total;
    uint32_t lo = 0, hi = p->count - 1;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (pkcard_cumulative(p, mid) > r) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return lo;
}

// Pick a card index, never one of the n_recent indices in recent (when avoidable).
static inline int32_t pkcard_picker_pick(const pkcard_picker_t *p, pkcard_rng_fn rng, void *ctx,
                                         const int32_t *recent, int n_recent)
{
    if (!p || p->count == 0) {
        return -1;
    }
    int32_t last = 0;
    for (int attempt = 0; attempt < 32; attempt++) {
        last = (int32_t)pkcard_picker_draw(p, rng, ctx);
        bool seen = false;
        for (int k = 0; k < n_recent; k++) {
            if (recent[k] == last) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            return last;
        }
    }
    return last;
}
