#pragma once

// Save-state slot thumbnails: downscaled RGB565 snapshot next to each .ssN.
// Path: <rom>.thN (same basename pattern as .ssN). Format is a tiny raw
// container (not PNG) so we never need an encoder on-device.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EMU_THUMB_W       80
#define EMU_THUMB_H       60
#define EMU_THUMB_MAGIC   "SSTH"
#define EMU_THUMB_VERSION 1u

void emu_thumb_path(char *out, size_t n, const char *rom_path, int slot);

bool emu_thumb_exists(const char *rom_path, int slot);

// Nearest-neighbour shrink of src (RGB565, stride in pixels) into a .thN file.
bool emu_thumb_save(const char *rom_path, int slot,
                    const uint16_t *src, int src_w, int src_h, int src_stride);

// Load into out (must hold EMU_THUMB_W * EMU_THUMB_H). Sets *out_w/*out_h.
bool emu_thumb_load(const char *rom_path, int slot,
                    uint16_t *out, int *out_w, int *out_h);

// Blit loaded thumb to the top-right of the LCD (beside slot toast UX).
bool emu_thumb_show_lcd(const char *rom_path, int slot);

void emu_thumb_remove(const char *rom_path, int slot);
