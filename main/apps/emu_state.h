#pragma once

// Shared save-state slot helpers for gbemu / nesemu / snesemu / gbaemu.
// Files sit next to the ROM as <basename>.ss0 … <basename>.ss9 on the SD card.
// Matching thumbnails are <basename>.th0 … <basename>.th9 (see emu_thumb.h).

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define EMU_STATE_SLOTS   10
#define EMU_STATE_MAGIC   "SOSS"   /* Solana OS Save State container (GB) */
#define EMU_STATE_VERSION 1u

static inline int emu_state_clamp_slot(int slot)
{
    if (slot < 0) {
        return EMU_STATE_SLOTS - 1;
    }
    if (slot >= EMU_STATE_SLOTS) {
        return 0;
    }
    return slot;
}

// rom_path → out as same basename with ".ssN" (N = slot).
static inline void emu_state_path(char *out, size_t n, const char *rom_path, int slot)
{
    char ext[8];
    slot = emu_state_clamp_slot(slot);
    snprintf(ext, sizeof(ext), ".ss%d", slot);
    strlcpy(out, rom_path ? rom_path : "", n);
    char *slash = strrchr(out, '/');
    char *dot = strrchr(slash ? slash + 1 : out, '.');
    if (dot) {
        strlcpy(dot, ext, n - (size_t)(dot - out));
    } else {
        strlcat(out, ext, n);
    }
}

static inline bool emu_state_exists(const char *rom_path, int slot)
{
    char path[256];
    struct stat st;
    emu_state_path(path, sizeof(path), rom_path, slot);
    return path[0] && stat(path, &st) == 0 && st.st_size > 0;
}
