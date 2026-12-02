#pragma once

// Pure idle-sleep timing for wearable apps (Wear Mode, Nameplate,
// Social Battery). Host-tested; no hardware.

#include <stdbool.h>
#include <stdint.h>

#define WEAR_IDLE_TIMEOUT_MIN_S     10
#define WEAR_IDLE_TIMEOUT_MAX_S     300
#define WEAR_IDLE_TIMEOUT_DEFAULT_S 30
#define WEAR_IDLE_TIMEOUT_STEP_S    5

// Backlight PWM duty while asleep (matches Settings brightness step 1).
#define WEAR_IDLE_DIM_PCT           6

// LED channel ceiling while asleep (full awake cap is OS_LED_MAX = 24).
#define WEAR_IDLE_LED_CAP           4

static inline int wear_idle_clamp_timeout_s(int seconds)
{
    if (seconds < WEAR_IDLE_TIMEOUT_MIN_S) {
        return WEAR_IDLE_TIMEOUT_MIN_S;
    }
    if (seconds > WEAR_IDLE_TIMEOUT_MAX_S) {
        return WEAR_IDLE_TIMEOUT_MAX_S;
    }
    return seconds;
}

static inline int wear_idle_ticks_for_timeout(int seconds, int tick_ms)
{
    seconds = wear_idle_clamp_timeout_s(seconds);
    if (tick_ms <= 0) {
        tick_ms = 100;
    }
    return (seconds * 1000) / tick_ms;
}

// Effective LED max for the current sleep state.
static inline int wear_idle_led_ceiling(bool asleep, int awake_max)
{
    if (awake_max < 0) {
        awake_max = 0;
    }
    if (!asleep) {
        return awake_max;
    }
    return WEAR_IDLE_LED_CAP < awake_max ? WEAR_IDLE_LED_CAP : awake_max;
}

// Scale an already-capped channel for sleep (0..awake_max → 0..ceiling).
static inline uint8_t wear_idle_scale_channel(uint8_t value, bool asleep,
                                             int awake_max)
{
    int ceiling = wear_idle_led_ceiling(asleep, awake_max);
    if (!asleep || awake_max <= 0 || ceiling >= awake_max) {
        return value;
    }
    return (uint8_t)((int)value * ceiling / awake_max);
}

typedef struct {
    int idle_ticks;
    int timeout_ticks;
    bool asleep;
    bool enabled;
} wear_idle_state_t;

static inline void wear_idle_state_reset(wear_idle_state_t *st, int timeout_ticks,
                                        bool enabled)
{
    if (!st) {
        return;
    }
    st->idle_ticks = 0;
    st->timeout_ticks = timeout_ticks > 0 ? timeout_ticks : 1;
    st->asleep = false;
    st->enabled = enabled;
}

// Advance idle timer. Returns true when newly entering sleep.
static inline bool wear_idle_state_tick(wear_idle_state_t *st)
{
    if (!st || !st->enabled || st->asleep) {
        return false;
    }
    st->idle_ticks++;
    if (st->idle_ticks < st->timeout_ticks) {
        return false;
    }
    st->idle_ticks = st->timeout_ticks;
    st->asleep = true;
    return true;
}

// Any input: reset timer. Returns true if this input woke from sleep
// (caller should treat it as wake-only and not run the normal binding).
static inline bool wear_idle_state_input(wear_idle_state_t *st)
{
    if (!st) {
        return false;
    }
    bool woke = st->asleep;
    st->asleep = false;
    st->idle_ticks = 0;
    return woke;
}
