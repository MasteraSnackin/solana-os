#pragma once

// Launcher favorites + recent apps, NVS namespace "launcher".
// Skin / layout choices live in os_settings (OS_SET_LAUNCHER_*).

#include <stdbool.h>

#define LAUNCHER_ID_MAX     16
#define LAUNCHER_FAV_MAX    16
#define LAUNCHER_RECENT_MAX 12
#define LAUNCHER_QUICK_MAX  4

enum {
    OS_LAUNCHER_SKIN_POCKET = 0,    // pocket-battle
    OS_LAUNCHER_SKIN_SCOTT  = 1,    // Scott vs World comic
    OS_LAUNCHER_SKIN_NIGHT  = 2,    // dark / night stage
};

enum {
    OS_LAUNCHER_LAYOUT_GRID = 0,
    OS_LAUNCHER_LAYOUT_LIST = 1,
};

void launcher_prefs_load(void);

bool launcher_fav_has(const char *id);
bool launcher_fav_toggle(const char *id);   // returns new state (true = favorited)
int launcher_fav_count(void);
const char *launcher_fav_at(int i);         // NULL if out of range

void launcher_recent_push(const char *id);
int launcher_recent_count(void);
const char *launcher_recent_at(int i);      // 0 = most recent

// Hold-CANCEL quick switcher (last LAUNCHER_QUICK_MAX recents). OS task.
void launcher_quick_switch_open(void);
