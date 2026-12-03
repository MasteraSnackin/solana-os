#pragma once

// SD layout helpers for user-supplied arcade ROM packs.
// No ROM dumps ship in firmware. See tools/arcade/README.md.

#include <stdbool.h>
#include "bsp.h"
#include "arcade_games.h"

#define ARCADE_SD_DIR   BSP_SD_MOUNT "/arcade"

/* True when /sdcard is mounted and the per-game pack or ROM folder exists. */
bool arcade_sd_ready(void);
bool arcade_sd_has_pack(arcade_game_id_t id);

/* Short status for the picker subtitle (never NULL). */
const char *arcade_sd_status(arcade_game_id_t id);
