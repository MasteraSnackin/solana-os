#pragma once

// Pure display / drain logic shared by the firmware UI and host-side tests.

#include <stdbool.h>
#include <stdint.h>

#define SOCIAL_BATTERY_MIN       0
#define SOCIAL_BATTERY_MAX       100
#define SOCIAL_BATTERY_STEP      10
#define SOCIAL_BATTERY_DEFAULT   60

// Auto-drain drops one step every SOCIAL_BATTERY_DRAIN_MS while enabled.
#define SOCIAL_BATTERY_DRAIN_MS  (5 * 60 * 1000)

static inline int social_battery_clamp(int level)
{
    if (level < SOCIAL_BATTERY_MIN) {
        return SOCIAL_BATTERY_MIN;
    }
    if (level > SOCIAL_BATTERY_MAX) {
        return SOCIAL_BATTERY_MAX;
    }
    return level;
}

static inline int social_battery_snap(int level)
{
    level = social_battery_clamp(level);
    return ((level + SOCIAL_BATTERY_STEP / 2) / SOCIAL_BATTERY_STEP) *
           SOCIAL_BATTERY_STEP;
}

static inline uint32_t social_battery_lerp(uint32_t from, uint32_t to,
                                           int amount, int range)
{
    int fr = (from >> 16) & 0xff;
    int fg = (from >> 8) & 0xff;
    int fb = from & 0xff;
    int tr = (to >> 16) & 0xff;
    int tg = (to >> 8) & 0xff;
    int tb = to & 0xff;
    int r = fr + (tr - fr) * amount / range;
    int g = fg + (tg - fg) * amount / range;
    int b = fb + (tb - fb) * amount / range;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t social_battery_color(int level)
{
    level = social_battery_clamp(level);
    if (level <= 50) {
        return social_battery_lerp(0xe33b30, 0xf5a623, level, 50);
    }
    return social_battery_lerp(0xf5a623, 0x2ecc71, level - 50, 50);
}

static inline const char *social_battery_label(int level)
{
    level = social_battery_clamp(level);
    if (level == 0) {
        return "DO NOT DISTURB";
    }
    if (level <= 20) {
        return "RUNNING ON EMPTY";
    }
    if (level <= 40) {
        return "LOW BANDWIDTH";
    }
    if (level <= 60) {
        return "SELECTIVE SOCIAL";
    }
    if (level <= 80) {
        return "OPEN TO CHAT";
    }
    if (level < 100) {
        return "FEELING SOCIAL";
    }
    return "FULLY CHARGED";
}

static inline int social_battery_position(int level, int left, int right)
{
    level = social_battery_clamp(level);
    if (right <= left) {
        return left;
    }
    return left + (right - left) * level / SOCIAL_BATTERY_MAX;
}

// How many of `led_count` WS2812 LEDs should be lit for this level.
static inline int social_battery_leds_lit(int level, int led_count)
{
    if (led_count <= 0) {
        return 0;
    }
    level = social_battery_clamp(level);
    return (level * led_count + SOCIAL_BATTERY_MAX / 2) / SOCIAL_BATTERY_MAX;
}

// True when LED `index` (0 .. led_count-1) should be on for `level`.
static inline bool social_battery_led_on(int level, int index, int led_count)
{
    if (index < 0 || index >= led_count) {
        return false;
    }
    return index < social_battery_leds_lit(level, led_count);
}

// Red→amber→green colour for LED `index` along the strip (matches the meter).
static inline uint32_t social_battery_led_color(int index, int led_count)
{
    if (led_count <= 0) {
        return social_battery_color(0);
    }
    if (index < 0) {
        index = 0;
    }
    if (index >= led_count) {
        index = led_count - 1;
    }
    int level = ((index + 1) * SOCIAL_BATTERY_MAX + led_count / 2) / led_count;
    return social_battery_color(level);
}

// One auto-drain step: drop by SOCIAL_BATTERY_STEP, never below 0.
static inline int social_battery_drain_once(int level)
{
    return social_battery_snap(level - SOCIAL_BATTERY_STEP);
}

static inline const char *social_battery_autodrain_label(bool on)
{
    return on ? "AUTO-DRAIN  ON" : "AUTO-DRAIN  OFF";
}
