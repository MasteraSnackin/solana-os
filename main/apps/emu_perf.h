#pragma once

// Per-system Quality / Balanced / Speed presets for NES, SNES, and GBA on the
// BP26 badge. Values are tuned for ESP32-C5 @ 240 MHz with radios paused.
// Hosts apply these at ROM boot from os_setting(OS_SET_EMU_*).

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    EMU_PERF_QUALITY = 0,   // more drawn frames / less hacks
    EMU_PERF_BALANCED = 1,  // current badge defaults
    EMU_PERF_SPEED = 2,     // more skip (+ SNES cycle OC)
    EMU_PERF_COUNT = 3,
} emu_perf_preset_t;

static inline emu_perf_preset_t emu_perf_clamp(int v)
{
    if (v < 0) {
        return EMU_PERF_QUALITY;
    }
    if (v >= EMU_PERF_COUNT) {
        return EMU_PERF_SPEED;
    }
    return (emu_perf_preset_t)v;
}

static inline const char *emu_perf_name(emu_perf_preset_t p)
{
    switch (emu_perf_clamp(p)) {
    case EMU_PERF_QUALITY:
        return "Quality";
    case EMU_PERF_BALANCED:
        return "Balanced";
    default:
        return "Speed";
    }
}

// Short right-column label for Settings rows.
static inline const char *emu_perf_short(emu_perf_preset_t p)
{
    switch (emu_perf_clamp(p)) {
    case EMU_PERF_QUALITY:
        return "Qual";
    case EMU_PERF_BALANCED:
        return "Bal";
    default:
        return "Speed";
    }
}

// NES: host draws 1 of (frameskip+1) PPU frames. Default Quality = 0.
static inline int emu_perf_nes_frameskip(emu_perf_preset_t p)
{
    static const int table[EMU_PERF_COUNT] = {0, 1, 2};
    return table[emu_perf_clamp(p)];
}

// SNES: frameskip + optional compatible CPU cycle overclock (snes9x2002).
typedef struct {
    int frameskip;
    bool overclock;
    int one_c;
    int slow_one_c;
    int two_c;
} emu_perf_snes_t;

static inline emu_perf_snes_t emu_perf_snes(emu_perf_preset_t p)
{
    // Quality: skip 1. Balanced: skip 3 (current default). Speed: skip 4 +
    // compatible OC (libretro snes9x2002 "compatible": 4/5/6 vs stock 6/8/12).
    static const emu_perf_snes_t table[EMU_PERF_COUNT] = {
        {1, false, 6, 8, 12},
        {3, false, 6, 8, 12},
        {4, true, 4, 5, 6},
    };
    return table[emu_perf_clamp(p)];
}

// GBA: tiled modes vs bitmap 3/4/5 (Doom 3D). Balanced matches Dave's skip 2
// tiled / skip 5 bitmap defaults.
typedef struct {
    int tiled_skip;
    int bitmap_skip;
} emu_perf_gba_t;

static inline emu_perf_gba_t emu_perf_gba(emu_perf_preset_t p)
{
    static const emu_perf_gba_t table[EMU_PERF_COUNT] = {
        {1, 3},
        {2, 5},
        {3, 6},
    };
    return table[emu_perf_clamp(p)];
}

static inline emu_perf_preset_t emu_perf_next(emu_perf_preset_t p)
{
    return (emu_perf_preset_t)((emu_perf_clamp(p) + 1) % EMU_PERF_COUNT);
}

static inline emu_perf_preset_t emu_perf_prev(emu_perf_preset_t p)
{
    return (emu_perf_preset_t)((emu_perf_clamp(p) + EMU_PERF_COUNT - 1) % EMU_PERF_COUNT);
}
