// SD presence checks for user-supplied arcade ROM packs / folders.
// Firmware never ships ROM dumps — only looks under /sdcard/arcade/.

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "bsp.h"
#include "arcade_sd.h"

static const char *const k_pack_name[ARCADE_GAME_COUNT] = {
    "galaga.pak",
    "pacman.pak",
    "dkong.pak",
};

static const char *const k_folder_name[ARCADE_GAME_COUNT] = {
    "galaga",
    "pacman",
    "dkong",
};

bool arcade_sd_ready(void)
{
    bsp_sd_info_t info;
    bsp_sd_get_info(&info);
    return info.state == BSP_SD_MOUNTED;
}

static bool path_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

bool arcade_sd_has_pack(arcade_game_id_t id)
{
    if (id < 0 || id >= ARCADE_GAME_COUNT || !arcade_sd_ready()) {
        return false;
    }
    char path[96];
    snprintf(path, sizeof(path), "%s/%s", ARCADE_SD_DIR, k_pack_name[id]);
    if (path_exists(path)) {
        return true;
    }
    snprintf(path, sizeof(path), "%s/%s", ARCADE_SD_DIR, k_folder_name[id]);
    return path_exists(path);
}

const char *arcade_sd_status(arcade_game_id_t id)
{
    if (!arcade_sd_ready()) {
        return "no SD — native core";
    }
    if (arcade_sd_has_pack(id)) {
        return "ROM pack on SD";
    }
    return "native core (opt. ROMs on SD)";
}
