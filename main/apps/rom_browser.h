#pragma once

// Shared ROM picker for gbemu / gbaemu / snesemu / nesemu: folder navigation
// under /sdcard/roms, last-played remember (NVS), and human titles from
// sanitized sd_put filenames (underscores, region tags).

#include <stdbool.h>
#include <stddef.h>

#include "core/ui.h"

#define ROM_BROWSER_PATH_MAX 200
#define ROM_BROWSER_NAME_MAX 64
#define ROM_BROWSER_MAX_ENTS 64

typedef bool (*rom_browser_match_fn)(const char *name);

typedef struct {
    char name[ROM_BROWSER_NAME_MAX];
    char path[ROM_BROWSER_PATH_MAX];
    bool is_dir;
    bool is_up;
    bool is_last;   // last-played pin (may be a shortcut to another folder)
} rom_browser_ent_t;

typedef struct {
    char root[ROM_BROWSER_PATH_MAX];
    char cwd[ROM_BROWSER_PATH_MAX];
    char last[ROM_BROWSER_PATH_MAX];
    char nvs_ns[16];
    rom_browser_match_fn match;
    rom_browser_ent_t ents[ROM_BROWSER_MAX_ENTS];
    int count;
    int focus;      // preferred selection after scan (-1 = none)
} rom_browser_t;

void rom_browser_init(rom_browser_t *b, const char *root, const char *nvs_ns,
                      rom_browser_match_fn match);
void rom_browser_reset(rom_browser_t *b);   // cwd → root; reload last from NVS
void rom_browser_scan(rom_browser_t *b);

bool rom_browser_at_root(const rom_browser_t *b);
bool rom_browser_up(rom_browser_t *b);              // false if already at root
bool rom_browser_enter_dir(rom_browser_t *b, int index);

// Full ROM path when index is a playable file (including last-played pin).
const char *rom_browser_rom_path(const rom_browser_t *b, int index);

void rom_browser_remember(rom_browser_t *b, const char *path);

// basename → "Super Mario Bros." from Super_Mario_Bros._World.nes
void rom_browser_title(const char *filename_or_path, char *out, size_t n);

void rom_browser_fill_row(const rom_browser_t *b, int i, ui_row_t *row);

// Path relative to root for the breadcrumb ("" at root → "/").
const char *rom_browser_rel_cwd(const rom_browser_t *b);
