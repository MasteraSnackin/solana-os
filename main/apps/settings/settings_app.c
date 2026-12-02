// Settings: user preferences (core/os_settings) plus shortcuts to system
// tools. One row per item; SELECT (or LEFT/RIGHT on a choice) changes it.
// Brightness steps with LEFT/RIGHT (SELECT goes round from brightest to dimmest).
// Invert colours flips with SELECT or LEFT/RIGHT, at once, so wrong colours
// (RED on cyan: a prototype's panel) are put right where they're seen.
// Gossip and May become a leader (2.4.0) flip with SELECT or LEFT/RIGHT and
// tell the gossip services (game/gossip.h, game/gossip_role.h) at once.
// Software update opens the update screen (apps/update). Factory reset asks
// again in an OS confirm dialog (SELECT twice).

#include <stdio.h>
#include <string.h>
#include "core/os.h"
#include "core/os_api.h"
#include "core/os_cloud.h"
#include "esp_app_desc.h"
#include "core/launcher_prefs.h"
#include "apps/emu_perf.h"
#include "core/os_settings.h"
#include "core/ui.h"
#include "game/gossip.h"
#include "game/gossip_role.h"

enum { ROW_THEME, ROW_SKIN, ROW_LAYOUT, ROW_FONT, ROW_BRIGHTNESS, ROW_INVERT, ROW_EMU_NES, ROW_EMU_SNES, ROW_EMU_GBA, ROW_GOSSIP, ROW_LEADER, ROW_UPDATE, ROW_CALIB, ROW_RESET, ROW_COUNT };

static ui_list_t *s_list;

static void row(int i, ui_row_t *r, void *ctx)
{
    switch (i) {
    case ROW_THEME: {
        bool light = ui_light();
        strlcpy(r->title, "Theme", sizeof(r->title));
        strlcpy(r->sub, light ? "Black on white, QR code included" : "White on black, QR code included",
                sizeof(r->sub));
        strlcpy(r->right, light ? "Light" : "Dark", sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_SKIN: {
        int skin = os_setting(OS_SET_LAUNCHER_SKIN);
        strlcpy(r->title, "Launcher skin", sizeof(r->title));
        if (skin == OS_LAUNCHER_SKIN_SCOTT) {
            strlcpy(r->sub, "Scott vs World comic fight roster", sizeof(r->sub));
            strlcpy(r->right, "Scott", sizeof(r->right));
        } else if (skin == OS_LAUNCHER_SKIN_NIGHT) {
            strlcpy(r->sub, "Dark night stage — dim panels, cyan focus", sizeof(r->sub));
            strlcpy(r->right, "Night", sizeof(r->right));
        } else {
            strlcpy(r->sub, "Pocket-battle bright tiles", sizeof(r->sub));
            strlcpy(r->right, "Pocket", sizeof(r->right));
        }
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_LAYOUT: {
        bool list = os_setting(OS_SET_LAUNCHER_LAYOUT) == OS_LAUNCHER_LAYOUT_LIST;
        strlcpy(r->title, "Launcher view", sizeof(r->title));
        strlcpy(r->sub, list ? "Single-column list with big focus mark"
                             : "Paged 3×2 icon grid",
                sizeof(r->sub));
        strlcpy(r->right, list ? "List" : "Grid", sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_FONT: {
        bool large = os_setting(OS_SET_FONT_SCALE) == OS_FONT_LARGE;
        strlcpy(r->title, "Text size", sizeof(r->title));
        strlcpy(r->sub, large ? "Large body/title fonts for arm's-length wear"
                              : "Normal system fonts",
                sizeof(r->sub));
        strlcpy(r->right, large ? "Large" : "Normal", sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_BRIGHTNESS: {
        int level = os_setting(OS_SET_BRIGHTNESS);
        strlcpy(r->title, "Brightness", sizeof(r->title));
        strlcpy(r->sub, LV_SYMBOL_LEFT " dimmer  " LV_SYMBOL_RIGHT " brighter; dimmer saves battery",
                sizeof(r->sub));
        // A bar of filled and empty blocks: "#####" reads on both themes.
        char bar[OS_BRIGHTNESS_MAX + 1];
        for (int b = 0; b < OS_BRIGHTNESS_MAX; b++) {
            bar[b] = b < level ? '#' : '-';
        }
        bar[OS_BRIGHTNESS_MAX] = 0;
        strlcpy(r->right, bar, sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_INVERT: {
        bool on = os_setting(OS_SET_LCD_INVERT) != 0;
        strlcpy(r->title, "Invert colours", sizeof(r->title));
        strlcpy(r->sub, on ? "Turn it off only if red looks cyan" : "For prototype badges; on if red looks cyan",
                sizeof(r->sub));
        strlcpy(r->right, on ? "On" : "Off", sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_EMU_NES:
    case ROW_EMU_SNES:
    case ROW_EMU_GBA: {
        os_setting_t set = i == ROW_EMU_NES ? OS_SET_EMU_NES
                         : i == ROW_EMU_SNES ? OS_SET_EMU_SNES
                                             : OS_SET_EMU_GBA;
        emu_perf_preset_t p = emu_perf_clamp(os_setting(set));
        strlcpy(r->title, i == ROW_EMU_NES ? "NES speed"
                         : i == ROW_EMU_SNES ? "SNES speed"
                                            : "GBA speed", sizeof(r->title));
        strlcpy(r->sub, "Quality · Balanced · Speed (applies next ROM)", sizeof(r->sub));
        strlcpy(r->right, emu_perf_short(p), sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_GOSSIP: {
        bool on = os_setting(OS_SET_GOSSIP) != 0;
        strlcpy(r->title, "Gossip", sizeof(r->title));
        strlcpy(r->sub, on ? "Spread and catch programs nearby" : "Off: nothing heard, nothing spread",
                sizeof(r->sub));
        strlcpy(r->right, on ? "On" : "Off", sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_LEADER: {
        bool on = os_setting(OS_SET_LEADER) != 0;
        strlcpy(r->title, "May become a leader", sizeof(r->title));
        strlcpy(r->sub, "Gossip roles: Leader, MEV Bot and more", sizeof(r->sub));
        strlcpy(r->right, on ? "On" : "Off", sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_UPDATE: {
        os_cloud_info_t *in = lv_malloc(sizeof(*in));
        if (in) {
            os_cloud_get_info(in);
        }
        strlcpy(r->title, "Software update", sizeof(r->title));
        if (in && in->update[0]) {
            snprintf(r->sub, sizeof(r->sub), "Solana OS %.16s is ready to install", in->update);
            strlcpy(r->right, "New", sizeof(r->right));
            r->right_color = COL_GREEN;
        } else {
            snprintf(r->sub, sizeof(r->sub), "Solana OS %.32s", esp_app_get_description()->version);
            strlcpy(r->right, LV_SYMBOL_RIGHT, sizeof(r->right));
        }
        lv_free(in);
        break;
    }
    case ROW_CALIB:
        strlcpy(r->title, "Calibrate buttons", sizeof(r->title));
        strlcpy(r->sub, "Map the front buttons again", sizeof(r->sub));
        strlcpy(r->right, LV_SYMBOL_RIGHT, sizeof(r->right));
        break;
    case ROW_RESET:
        strlcpy(r->title, "Factory reset", sizeof(r->title));
        strlcpy(r->sub, "Release the owner, erase Wi-Fi and data", sizeof(r->sub));
        strlcpy(r->right, LV_SYMBOL_TRASH, sizeof(r->right));
        r->title_color = COL_ERR;
        break;
    }
}

static void reset_answer(bool yes, void *ctx)
{
    if (yes) {
        os_toast("Erasing this badge...");
        os_cloud_factory_reset();
    }
}

// Offline the server can't release the owner: say where to do it.
static void ask_reset(void)
{
    os_cloud_info_t *in = lv_malloc(sizeof(*in));
    if (!in) {
        return;
    }
    os_cloud_get_info(in);
    char text[200];
    snprintf(text, sizeof(text), "Erase this badge? Wi-Fi, apps and data on it are wiped and it restarts. "
             "Your !LAMPs and pages stay in your account.%s",
             in->claimed && !os_api_online() ? " Wi-Fi is off: also release it on the web (Profile)." : "");
    lv_free(in);
    os_confirm(text, reset_answer, NULL);
}

// LEFT/RIGHT step (and repeat), stopping at either end; SELECT goes round.
static void set_brightness(os_key_t k)
{
    int level = os_setting(OS_SET_BRIGHTNESS);
    int next = k == OS_KEY_LEFT ? level - 1 : level + 1;
    if (k == OS_KEY_SELECT && next > OS_BRIGHTNESS_MAX) {
        next = OS_BRIGHTNESS_MIN;
    }
    if (next < OS_BRIGHTNESS_MIN || next > OS_BRIGHTNESS_MAX) {
        return;
    }
    os_setting_set(OS_SET_BRIGHTNESS, next);
    os_brightness_apply();
    ui_list_refresh(s_list);
}

static void enter(lv_obj_t *root)
{
    s_list = ui_list_create(root, 4, OS_ROOT_H - 4 - UI_HINT_H, row, NULL);
    ui_list_set_count(s_list, ROW_COUNT);
    ui_hint(root, LV_SYMBOL_UP LV_SYMBOL_DOWN " pick  SELECT change  CANCEL exit");
}

static bool on_key(os_key_t k, bool repeat)
{
    if (ui_list_key(s_list, k, repeat)) {
        return true;
    }
    int i = ui_list_selected(s_list);
    if (i == ROW_BRIGHTNESS && (k == OS_KEY_LEFT || k == OS_KEY_RIGHT || (k == OS_KEY_SELECT && !repeat))) {
        set_brightness(k);
        return true;
    }
    bool change = k == OS_KEY_SELECT
               || ((k == OS_KEY_LEFT || k == OS_KEY_RIGHT)
                   && (i == ROW_THEME || i == ROW_SKIN || i == ROW_LAYOUT || i == ROW_FONT
                       || i == ROW_INVERT || i == ROW_EMU_NES || i == ROW_EMU_SNES
                       || i == ROW_EMU_GBA || i == ROW_GOSSIP || i == ROW_LEADER));
    if (!change || repeat) {
        return k != OS_KEY_BACK;
    }
    switch (i) {
    case ROW_THEME:
        os_setting_set(OS_SET_THEME, ui_light() ? OS_THEME_DARK : OS_THEME_LIGHT);
        os_theme_apply();       // rebuilds this app too; s_list is new afterwards
        break;
    case ROW_SKIN: {
        int cur = os_setting(OS_SET_LAUNCHER_SKIN);
        int next = (cur == OS_LAUNCHER_SKIN_POCKET) ? OS_LAUNCHER_SKIN_SCOTT
                 : (cur == OS_LAUNCHER_SKIN_SCOTT)  ? OS_LAUNCHER_SKIN_NIGHT
                                                   : OS_LAUNCHER_SKIN_POCKET;
        os_setting_set(OS_SET_LAUNCHER_SKIN, next);
        ui_list_refresh(s_list);
        os_toast(next == OS_LAUNCHER_SKIN_SCOTT ? "Scott skin — open home"
               : next == OS_LAUNCHER_SKIN_NIGHT ? "Night skin — open home"
                                                : "Pocket skin — open home");
        break;
    }
    case ROW_LAYOUT: {
        int cur = os_setting(OS_SET_LAUNCHER_LAYOUT);
        int next = (cur == OS_LAUNCHER_LAYOUT_LIST) ? OS_LAUNCHER_LAYOUT_GRID
                                                    : OS_LAUNCHER_LAYOUT_LIST;
        os_setting_set(OS_SET_LAUNCHER_LAYOUT, next);
        ui_list_refresh(s_list);
        os_toast(next == OS_LAUNCHER_LAYOUT_LIST ? "List view — open home"
                                                 : "Grid view — open home");
        break;
    }
    case ROW_FONT: {
        int cur = os_setting(OS_SET_FONT_SCALE);
        int next = cur == OS_FONT_LARGE ? OS_FONT_NORMAL : OS_FONT_LARGE;
        os_setting_set(OS_SET_FONT_SCALE, next);
        ui_list_refresh(s_list);
        os_toast(next == OS_FONT_LARGE ? "Large text" : "Normal text");
        break;
    }
    case ROW_EMU_NES:
    case ROW_EMU_SNES:
    case ROW_EMU_GBA: {
        os_setting_t set = i == ROW_EMU_NES ? OS_SET_EMU_NES
                         : i == ROW_EMU_SNES ? OS_SET_EMU_SNES
                                             : OS_SET_EMU_GBA;
        emu_perf_preset_t cur = emu_perf_clamp(os_setting(set));
        emu_perf_preset_t next = (k == OS_KEY_LEFT) ? emu_perf_prev(cur) : emu_perf_next(cur);
        os_setting_set(set, next);
        ui_list_refresh(s_list);
        os_toast("%s", emu_perf_name(next));
        break;
    }
    case ROW_INVERT:
        os_setting_set(OS_SET_LCD_INVERT, !os_setting(OS_SET_LCD_INVERT));
        os_invert_apply();
        ui_list_refresh(s_list);
        break;
    case ROW_GOSSIP:
        os_setting_set(OS_SET_GOSSIP, !os_setting(OS_SET_GOSSIP));
        gossip_setting_changed();
        ui_list_refresh(s_list);
        break;
    case ROW_LEADER:
        os_setting_set(OS_SET_LEADER, !os_setting(OS_SET_LEADER));
        gossip_role_setting_changed();
        ui_list_refresh(s_list);
        break;
    case ROW_UPDATE:
        os_launch(&app_update);
        break;
    case ROW_CALIB:
        os_launch(&os_calibrate);
        break;
    case ROW_RESET:
        ask_reset();
        break;
    }
    return true;
}

const os_app_t app_settings = {
    .id = "settings",
    .name = "Settings",
    .symbol = LV_SYMBOL_LIST,
    .accent = COL_BLUE,
    .on_enter = enter,
    .on_key = on_key,
};
