#pragma once

// Small Retro-Go-style cover preview for the shared ROM picker.
// Decodes a PNG (via lua_png) into RGB565 in PSRAM and shows it with lv_image.
// Artwork is aspect-fit into the attach box (no crop, no screen overflow).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#define EMU_COVER_MAX_W   120
#define EMU_COVER_MAX_H   120

typedef struct {
    lv_obj_t *img;
    lv_image_dsc_t dsc;
    uint16_t *pixels;
    char path[200];
    int w, h;
    int box_x, box_y, box_w, box_h; /* attach slot; widget stays inside this */
} emu_cover_t;

void emu_cover_init(emu_cover_t *c);
void emu_cover_clear(emu_cover_t *c);

// Place an empty image widget at (x,y) with max size (w,h). Call from LVGL task.
void emu_cover_attach(emu_cover_t *c, lv_obj_t *parent, int x, int y, int w, int h);

// Load PNG at path (or clear if path is NULL/empty/missing). Safe to call often;
// no-ops when the path is unchanged. Scales with aspect fit into the attach box.
bool emu_cover_show(emu_cover_t *c, const char *png_path);

void emu_cover_hide(emu_cover_t *c);
