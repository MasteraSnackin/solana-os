// Recent-avoid + browse history for pkcard (host-testable, no LVGL).
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifndef PKCARD_HIST_N
#define PKCARD_HIST_N 8
#endif

typedef struct {
    int32_t recent[PKCARD_HIST_N];
    int recent_n;
    int32_t hist[PKCARD_HIST_N];
    int hist_n;
    int hist_i;
} pkcard_hist_t;

static inline void pkcard_hist_init(pkcard_hist_t *h)
{
    memset(h, 0, sizeof(*h));
}

static inline void pkcard_hist_remember(pkcard_hist_t *h, int32_t slot)
{
    if (h->recent_n < PKCARD_HIST_N) {
        h->recent[h->recent_n++] = slot;
    } else {
        memmove(h->recent, h->recent + 1, (PKCARD_HIST_N - 1) * sizeof(h->recent[0]));
        h->recent[PKCARD_HIST_N - 1] = slot;
    }
}

static inline void pkcard_hist_push(pkcard_hist_t *h, int32_t slot)
{
    if (h->hist_n > 0 && h->hist_i < h->hist_n - 1) {
        h->hist_n = h->hist_i + 1;
    }
    if (h->hist_n < PKCARD_HIST_N) {
        h->hist[h->hist_n++] = slot;
    } else {
        memmove(h->hist, h->hist + 1, (PKCARD_HIST_N - 1) * sizeof(h->hist[0]));
        h->hist[PKCARD_HIST_N - 1] = slot;
    }
    h->hist_i = h->hist_n - 1;
}

/* Returns true if hist_i moved to a prior/next entry; false if out of range.
 * When delta>0 and already at the end, *need_pick is set so the caller can
 * draw a new card (SELECT / RIGHT past end). */
static inline bool pkcard_hist_step(pkcard_hist_t *h, int delta, bool *need_pick)
{
    if (need_pick) {
        *need_pick = false;
    }
    if (h->hist_n <= 0) {
        return false;
    }
    int ni = h->hist_i + delta;
    if (ni < 0 || ni >= h->hist_n) {
        if (need_pick && delta > 0 && ni >= h->hist_n) {
            *need_pick = true;
        }
        return false;
    }
    h->hist_i = ni;
    return true;
}

static inline bool pkcard_hist_recent_contains(const pkcard_hist_t *h, int32_t slot)
{
    for (int k = 0; k < h->recent_n; k++) {
        if (h->recent[k] == slot) {
            return true;
        }
    }
    return false;
}
