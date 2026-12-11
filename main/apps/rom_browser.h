#pragma once

// Shared ROM picker for gbemu / gbaemu / snesemu / nesemu: folder navigation
// under /sdcard/roms, last-played + recent list (NVS), cover-art hints, and
// human titles from sanitized sd_put filenames (underscores, region tags).

#include <stdbool.h>
#include <stddef.h>

#include "core/ui.h"

#define ROM_BROWSER_PATH_MAX 200
#define ROM_BROWSER_NAME_MAX 64
#define ROM_BROWSER_MAX_ENTS 64
#define ROM_BROWSER_RECENT_MAX 8

typedef bool (*rom_browser_match_fn)(const char *name);

typedef struct {
    char name[ROM_BROWSER_NAME_MAX];
    char path[ROM_BROWSER_PATH_MAX];
    bool is_dir;
    bool is_up;
    bool is_last;     // most recent / last-played pin
    bool is_recent;   // older recent entry (root only)
    bool has_cover;   // PNG found next to ROM or under /sdcard/romart
    int  ss_count;    // occupied .ss0–.ss9 slots (-1 = not scanned)
} rom_browser_ent_t;

typedef struct {
    char root[ROM_BROWSER_PATH_MAX];
    char cwd[ROM_BROWSER_PATH_MAX];
    char last[ROM_BROWSER_PATH_MAX];
    char recent[ROM_BROWSER_RECENT_MAX][ROM_BROWSER_PATH_MAX];
    int recent_count;
    char nvs_ns[16];
    rom_browser_match_fn match;
    rom_browser_ent_t ents[ROM_BROWSER_MAX_ENTS];
    int count;
    int focus;      // preferred selection after scan (-1 = none)
} rom_browser_t;

void rom_browser_init(rom_browser_t *b, const char *root, const char *nvs_ns,
                      rom_browser_match_fn match);
void rom_browser_reset(rom_browser_t *b);   // cwd → root; reload last/recent from NVS
void rom_browser_scan(rom_browser_t *b);

bool rom_browser_at_root(const rom_browser_t *b);
bool rom_browser_up(rom_browser_t *b);              // false if already at root
bool rom_browser_enter_dir(rom_browser_t *b, int index);

// Full ROM path when index is a playable file (including last/recent pins).
const char *rom_browser_rom_path(const rom_browser_t *b, int index);

void rom_browser_remember(rom_browser_t *b, const char *path);

// basename → "Super Mario Bros." from Super_Mario_Bros._World.nes
void rom_browser_title(const char *filename_or_path, char *out, size_t n);

void rom_browser_fill_row(const rom_browser_t *b, int i, ui_row_t *row);

// Path relative to root for the breadcrumb ("" at root → "/").
const char *rom_browser_rel_cwd(const rom_browser_t *b);

// Resolve Retro-Go-style cover art for a ROM. Tries, in order:
//   <rom>.png
//   /sdcard/romart/<basename>.png
//   /sdcard/romart/<sys>/<basename>.png   (sys = nvs_ns without "emu", e.g. "gb")
// Returns true and writes out when a readable PNG exists.
bool rom_browser_cover_path(const char *rom_path, const char *nvs_ns,
                            char *out, size_t n);

// Count occupied .ss0–.ss9 next to rom_path (0–10).
int rom_browser_state_count(const char *rom_path);
