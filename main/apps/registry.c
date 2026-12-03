// Every installed app, in launcher order. To add an app: create
// apps/<name>/<name>_app.c exporting an os_app_t, add it to SOLANA_OS_SRCS in
// main/sources.cmake (the badge and the emulator both build from it) and list
// it here.
//
// Keep-all on Solana OS 2.5.1: stock apps (mailbox/services/collab) plus every
// custom app from cursor/emulator-dram-fix-6a0a, plus Cannonball (OutRun).

#include "core/os.h"

extern const os_app_t app_wifi, app_scanner, app_paint, app_badge, app_ledbadge, app_social_battery, app_wear_mode, app_tgclient, app_guide, app_xdex;
extern const os_app_t app_trade, app_quests, app_beacon, app_store, app_apps, app_timer, app_calc, app_snake;
extern const os_app_t app_tetris, app_dino, app_breakout, app_pong, app_level, app_weather, app_nameplate, app_gbemu;
extern const os_app_t app_gbaemu, app_snesemu, app_nesemu, app_vidplayer, app_contact, app_hermes, app_filebrowser, app_browser, app_gutenberg;
extern const os_app_t app_ebook, app_wifispeed, app_doom, app_cannonball, app_dopewars, app_memory;
extern const os_app_t app_mailbox, app_services, app_collab;
extern const os_app_t app_espnow, app_debug, app_settings, app_about;

const os_app_t *const os_apps[] = {
    &app_wifi,
    &app_scanner,
    &app_wifispeed,
    &app_paint,
    &app_badge,
    &app_ledbadge,
    &app_social_battery,
    &app_wear_mode,
    &app_tgclient,
    &app_mailbox,
    &app_guide,
    &app_xdex,
    &app_trade,
    &app_quests,
    &app_beacon,            // only on badges paired as a quest beacon (visible())
    &app_store,
    &app_apps,
    &app_services,
    &app_collab,
    &app_timer,
    &app_calc,
    &app_snake,
    &app_tetris,
    &app_dino,
    &app_breakout,
    &app_pong,
    &app_level,
    &app_weather,
    &app_nameplate,
    &app_gbemu,
    &app_gbaemu,
    &app_snesemu,
    &app_nesemu,
    &app_vidplayer,
    &app_contact,
    &app_hermes,
    &app_filebrowser,
    &app_browser,
    &app_gutenberg,
    &app_ebook,
    &app_doom,
    &app_cannonball,
    &app_dopewars,
    &app_memory,
    &app_espnow,
    &app_debug,
    &app_settings,
    &app_about,
};

const int os_app_count = sizeof(os_apps) / sizeof(os_apps[0]);
