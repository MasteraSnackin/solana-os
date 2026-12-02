// Settings: user preferences (core/os_settings) plus shortcuts to system
// tools. One row per item; SELECT (or LEFT/RIGHT on a choice) changes it.
// Brightness steps with LEFT/RIGHT (SELECT goes round from brightest to dimmest).
// Invert colours flips with SELECT or LEFT/RIGHT, at once, so wrong colours
// (RED on cyan: a prototype's panel) are put right where they're seen.
// Software update opens the update screen (apps/update). Factory reset asks
// again in an OS confirm dialog (SELECT twice).

#include <stdio.h>
#include <string.h>
#include "apps/emu_perf.h"
#include "core/os.h"
#include "core/os_api.h"
#include "core/os_cloud.h"
#include "esp_app_desc.h"
#include "core/os_settings.h"
#include "core/ui.h"

enum {
    ROW_THEME,
    ROW_BRIGHTNESS,
    ROW_INVERT,
    ROW_EMU_NES,
    ROW_EMU_SNES,
    ROW_EMU_GBA,
    ROW_UPDATE,
    ROW_CALIB,
    ROW_RESET,
    ROW_COUNT
};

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
    case ROW_EMU_NES: {
        emu_perf_preset_t p = emu_perf_clamp(os_setting(OS_SET_EMU_NES));
        strlcpy(r->title, "NES speed", sizeof(r->title));
        snprintf(r->sub, sizeof(r->sub), "Frameskip %d — applies next ROM",
                 emu_perf_nes_frameskip(p));
        strlcpy(r->right, emu_perf_short(p), sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_EMU_SNES: {
        emu_perf_preset_t p = emu_perf_clamp(os_setting(OS_SET_EMU_SNES));
        emu_perf_snes_t s = emu_perf_snes(p);
        strlcpy(r->title, "SNES speed", sizeof(r->title));
        snprintf(r->sub, sizeof(r->sub), "Skip %d%s — applies next ROM",
                 s.frameskip, s.overclock ? " + CPU OC" : "");
        strlcpy(r->right, emu_perf_short(p), sizeof(r->right));
        r->right_color = COL_TEXT;
        break;
    }
    case ROW_EMU_GBA: {
        emu_perf_preset_t p = emu_perf_clamp(os_setting(OS_SET_EMU_GBA));
        emu_perf_gba_t g = emu_perf_gba(p);
        strlcpy(r->title, "GBA speed", sizeof(r->title));
        snprintf(r->sub, sizeof(r->sub), "Skip %d tiled / %d bitmap — next ROM",
                 g.tiled_skip, g.bitmap_skip);
        strlcpy(r->right, emu_perf_short(p), sizeof(r->right));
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
    bool emu_row = (i == ROW_EMU_NES || i == ROW_EMU_SNES || i == ROW_EMU_GBA);
    bool change = k == OS_KEY_SELECT ||
                  ((k == OS_KEY_LEFT || k == OS_KEY_RIGHT) &&
                   (i == ROW_THEME || i == ROW_INVERT || emu_row));
    if (!change || repeat) {
        return k != OS_KEY_BACK;
    }
    switch (i) {
    case ROW_THEME:
        os_setting_set(OS_SET_THEME, ui_light() ? OS_THEME_DARK : OS_THEME_LIGHT);
        os_theme_apply();       // rebuilds this app too; s_list is new afterwards
        break;
    case ROW_INVERT:
        os_setting_set(OS_SET_LCD_INVERT, !os_setting(OS_SET_LCD_INVERT));
        os_invert_apply();
        ui_list_refresh(s_list);
        break;
    case ROW_EMU_NES:
    case ROW_EMU_SNES:
    case ROW_EMU_GBA: {
        os_setting_t set = (i == ROW_EMU_NES) ? OS_SET_EMU_NES
                         : (i == ROW_EMU_SNES) ? OS_SET_EMU_SNES
                                               : OS_SET_EMU_GBA;
        emu_perf_preset_t cur = emu_perf_clamp(os_setting(set));
        emu_perf_preset_t next = (k == OS_KEY_LEFT) ? emu_perf_prev(cur) : emu_perf_next(cur);
        os_setting_set(set, (int)next);
        ui_list_refresh(s_list);
        break;
    }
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
