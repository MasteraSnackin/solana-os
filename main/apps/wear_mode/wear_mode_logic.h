#pragma once

// Pure cycle timing shared by Wear Mode firmware and host tests.

#include <stdbool.h>
#include <stdint.h>

#define WEAR_PAGE_NAMEPLATE   0
#define WEAR_PAGE_SOCIAL      1
#define WEAR_PAGE_COUNT       2

#define WEAR_INTERVAL_MIN_S   3
#define WEAR_INTERVAL_MAX_S   30
#define WEAR_INTERVAL_STEP_S  1
#define WEAR_INTERVAL_DEFAULT_S 8

static inline int wear_clamp_interval_s(int seconds)
{
    if (seconds < WEAR_INTERVAL_MIN_S) {
        return WEAR_INTERVAL_MIN_S;
    }
    if (seconds > WEAR_INTERVAL_MAX_S) {
        return WEAR_INTERVAL_MAX_S;
    }
    return seconds;
}

static inline int wear_ticks_for_interval(int seconds, int tick_ms)
{
    seconds = wear_clamp_interval_s(seconds);
    if (tick_ms <= 0) {
        tick_ms = 100;
    }
    return (seconds * 1000) / tick_ms;
}

static inline int wear_next_page(int page)
{
    return (page + 1) % WEAR_PAGE_COUNT;
}

static inline int wear_prev_page(int page)
{
    return (page + WEAR_PAGE_COUNT - 1) % WEAR_PAGE_COUNT;
}

// Advance the auto-cycle. Returns true when the page should flip.
static inline bool wear_timer_tick(int *elapsed_ticks, int interval_ticks,
                                   bool paused)
{
    if (paused || interval_ticks <= 0 || !elapsed_ticks) {
        return false;
    }
    (*elapsed_ticks)++;
    if (*elapsed_ticks < interval_ticks) {
        return false;
    }
    *elapsed_ticks = 0;
    return true;
}
