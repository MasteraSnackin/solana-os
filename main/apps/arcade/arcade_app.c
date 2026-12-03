// Arcade: one launcher for Galaga / Pac-Man / Donkey Kong on the BP26 badge.
//
// Galagino-style trio in a single os_app_t so keep-all OTA only pays one
// registry tile and one shared RGB565 playfield. Cores are compact native
// recreations (no Fayzullin Z80 in flash). User-supplied MAME ROM sets or
// .pak packs may live under /sdcard/arcade/ — never committed to the tree.
// See tools/arcade/README.md and docs/galagino/README.md.
//
// UP/DOWN pick a game; SELECT plays; BACK leaves the list or (in-game) is
// handled by each core (pause / exit to list).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"

#include "bsp.h"
#include "core/os.h"
#include "core/os_mem.h"
#include "core/theme_battle.h"
#include "core/ui.h"
#include "assets/assets.h"

#include "arcade_games.h"
#include "arcade_sd.h"

static const char *TAG = "arcade";

#define HUD_H 22

typedef enum {
    MODE_LIST = 0,
    MODE_PLAY,
} mode_t;

static lv_obj_t *s_root, *s_banner, *s_hud, *s_hint, *s_canvas;
static ui_list_t *s_list;
static lv_image_dsc_t s_dsc;
static uint16_t *s_fb;
static mode_t s_mode;
static const arcade_game_ops_t *s_ops;

static void set_hint(const char *t)
{
    battle_set_hint(s_hint, t);
}

static void set_hud(const char *t)
{
    if (s_hud) {
        lv_label_set_text(s_hud, t ? t : "");
    }
}

static void redraw_play(void)
{
    if (!s_fb || !s_ops) {
        return;
    }
    s_ops->draw(s_fb);
    if (s_canvas) {
        lv_obj_invalidate(s_canvas);
    }
    set_hud(s_ops->hud());
    set_hint(s_ops->hint());
}

static void leave_play(void)
{
    s_mode = MODE_LIST;
    s_ops = NULL;
    if (s_canvas) {
        lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_hud) {
        lv_obj_add_flag(s_hud, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_banner) {
        lv_obj_clear_flag(s_banner, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_list) {
        ui_list_show(s_list, true);
        ui_list_refresh(s_list);
    }
    set_hint(LV_SYMBOL_UP LV_SYMBOL_DOWN " choose   SELECT play   CANCEL exit");
}

static void start_play(arcade_game_id_t id)
{
    const arcade_game_ops_t *ops = arcade_ops_for(id);
    if (!ops || !s_fb) {
        return;
    }
    s_ops = ops;
    s_mode = MODE_PLAY;
    ops->reset(esp_random());

    if (s_list) {
        ui_list_show(s_list, false);
    }
    if (s_banner) {
        lv_obj_add_flag(s_banner, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_hud) {
        lv_obj_clear_flag(s_hud, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_canvas) {
        lv_obj_clear_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
    }

    ESP_LOGI(TAG, "start %s (%s)", ops->id, arcade_sd_status(id));
    redraw_play();
}

static void list_row(int i, ui_row_t *row, void *ctx)
{
    (void)ctx;
    if (i < 0 || i >= ARCADE_GAME_COUNT) {
        row->title[0] = 0;
        row->sub[0] = 0;
        return;
    }
    const arcade_game_ops_t *ops = arcade_ops_for((arcade_game_id_t)i);
    strlcpy(row->title, ops->title, sizeof(row->title));
    snprintf(row->sub, sizeof(row->sub), "%s · %s", ops->subtitle,
             arcade_sd_status((arcade_game_id_t)i));
    row->right[0] = 0;
    row->title_color = 0;
    row->right_color = 0;
}

static void paint_banner(void)
{
    s_banner = battle_card(s_root, 8, 4, OS_ROOT_W - 16, 36, T_ORANGE);
    lv_obj_t *title = battle_label(s_banner, &sol_font_20, T_NAVY, "Arcade");
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 12, BATTLE_STRIPE_H / 2);
}

static bool alloc_fb(void)
{
    size_t bytes = (size_t)ARCADE_FIELD_W * (size_t)ARCADE_FIELD_H * sizeof(uint16_t);
    s_fb = heap_caps_malloc(bytes, os_mem_bulk_caps());
    if (!s_fb) {
        s_fb = malloc(bytes);
    }
    if (!s_fb) {
        return false;
    }
    memset(s_fb, 0, bytes);
    memset(&s_dsc, 0, sizeof(s_dsc));
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = ARCADE_FIELD_W;
    s_dsc.header.h = ARCADE_FIELD_H;
    s_dsc.header.stride = ARCADE_FIELD_W * 2;
    s_dsc.data = (const uint8_t *)s_fb;
    s_dsc.data_size = bytes;
    return true;
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_mode = MODE_LIST;
    s_ops = NULL;
    s_list = NULL;
    s_banner = s_hud = s_hint = s_canvas = NULL;

    battle_paint_stage(root);
    paint_banner();

    s_hud = battle_label(root, &sol_font_14, T_CREAM, "Arcade");
    lv_obj_set_pos(s_hud, 8, 4);
    lv_obj_add_flag(s_hud, LV_OBJ_FLAG_HIDDEN);

    if (!alloc_fb()) {
        s_hint = battle_hint(root, "Out of memory");
        ESP_LOGE(TAG, "framebuffer alloc failed");
        return;
    }

    s_canvas = lv_image_create(root);
    lv_image_set_src(s_canvas, &s_dsc);
    lv_obj_set_pos(s_canvas, 0, HUD_H);
    lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);

    s_list = ui_list_create(root, 44, OS_ROOT_H - UI_HINT_H - 44, list_row, NULL);
    ui_list_set_count(s_list, ARCADE_GAME_COUNT);
    s_hint = battle_hint(root, LV_SYMBOL_UP LV_SYMBOL_DOWN " choose   SELECT play   CANCEL exit");

    ESP_LOGI(TAG, "picker ready; SD %s", arcade_sd_ready() ? "mounted" : "absent");
}

static void leave(void)
{
    s_ops = NULL;
    s_mode = MODE_LIST;
    if (s_fb) {
        free(s_fb);
        s_fb = NULL;
    }
    s_root = s_banner = s_hud = s_hint = s_canvas = NULL;
    s_list = NULL;
}

static bool on_key(os_key_t k, bool repeat)
{
    if (s_mode == MODE_PLAY && s_ops) {
        bool stay = s_ops->on_key(k, repeat);
        if (!stay) {
            leave_play();
            return true;
        }
        redraw_play();
        return true;
    }

    if (k == OS_KEY_BACK) {
        return false;
    }
    if (k == OS_KEY_SELECT) {
        int i = s_list ? ui_list_selected(s_list) : 0;
        if (i >= 0 && i < ARCADE_GAME_COUNT) {
            start_play((arcade_game_id_t)i);
        }
        return true;
    }
    if (s_list && ui_list_key(s_list, k, repeat)) {
        return true;
    }
    return true;
}

static void on_tick(void)
{
    if (s_mode == MODE_PLAY && s_ops) {
        s_ops->tick();
        redraw_play();
    }
}

const os_app_t app_arcade = {
    .id = "arcade",
    .name = "Arcade",
    .symbol = LV_SYMBOL_PLAY,
    .accent = T_ORANGE,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = on_key,
    .on_tick = on_tick,
};
