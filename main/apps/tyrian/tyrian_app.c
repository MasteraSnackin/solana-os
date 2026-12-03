// OpenTyrian: freeware Tyrian 2.1 data from microSD (/sdcard/tyrian).
//
// Engine vendored under vendor/opentyrian (+ mini-SDL). Sound muted.
// Game task in PSRAM; while playing, wifi/mesh/cloud/game/lua/ble pause.
// Screen: native 320x200 letterboxed on 320x240 ILI9341.
//
// Controls:
//   d-pad                 move
//   SELECT                fire (Space)
//   CANCEL                Escape / menu back
//   UP+DOWN               Enter (menu confirm)
//   LEFT+RIGHT            Escape
//   SELECT+UP+DOWN        exit to data check screen
//   BOOT (HOME)           OS exit

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifndef SOLANA_OS_EMULATOR
#include "freertos/idf_additions.h"
#endif
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "bsp.h"
#include "core/os.h"
#include "core/theme_battle.h"
#include "core/ui.h"
#include "apps/emu_pad.h"
#include "apps/tyrian/tyrian_host.h"

static const char *TAG = "tyrian";

#define DATA_DIR        BSP_SD_MOUNT "/tyrian"
#define DATA_DIR_ALT    BSP_SD_MOUNT "/games/tyrian"
#define MARKER_FILE     "tyrian1.lvl"
#define TASK_STACK      32768
#define TASK_PRIO       4
#define CHORD_MS        250

static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;
static volatile bool s_quit;
static lv_obj_t *s_root, *s_msg, *s_hint, *s_banner;
static emu_pad_t s_pad;
static int64_t s_exit_since;
static bool s_playing;

static bool data_present(void)
{
    struct stat st;
    char path[200];
    snprintf(path, sizeof(path), "%s/%s", DATA_DIR, MARKER_FILE);
    if (stat(path, &st) == 0) {
        return true;
    }
    snprintf(path, sizeof(path), "%s/%s", DATA_DIR_ALT, MARKER_FILE);
    return stat(path, &st) == 0;
}

static void play_video(bool on)
{
    if (on) {
        bsp_display_pause_lvgl(true);
    } else {
        bsp_display_pause_lvgl(false);
        if (s_root) {
            lv_obj_set_hidden(s_root, false);
        }
    }
}

static void show_home(void);

static void back_home(void *arg)
{
    (void)arg;
    if (s_task) {
        s_quit = true;
        tyrian_host_request_quit();
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(8000)) != pdTRUE) {
            ESP_LOGW(TAG, "tyrian task did not stop; leaking it");
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    tyrian_core_halt();
    os_background_unpause();
    s_playing = false;
    play_video(false);
    if (s_root) {
        lv_obj_clean(s_root);
        show_home();
    }
}

static void game_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "game_task start");
    os_background_pause();
    emu_pad_reset(&s_pad);
    s_exit_since = 0;

    /* OpenTyrian blocks in its own loop until title quit / soft exit. */
    (void)tyrian_core_boot();

    xSemaphoreGive(s_done);
    os_post(back_home, NULL);
#ifndef SOLANA_OS_EMULATOR
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

static void paint_banner(void)
{
    s_banner = battle_card(s_root, 8, 4, OS_ROOT_W - 16, 36, T_RED);
    lv_obj_t *title = battle_label(s_banner, &sol_font_20, T_NAVY, "Tyrian");
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 12, BATTLE_STRIPE_H / 2);
}

static void message(const char *text)
{
    lv_obj_t *card = battle_card(s_root, 16, 56, OS_ROOT_W - 32, 110, T_YELLOW);
    s_msg = battle_label(card, &sol_font_14, T_INK, text);
    lv_obj_set_width(s_msg, OS_ROOT_W - 56);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_msg, LV_ALIGN_CENTER, 0, BATTLE_STRIPE_H / 2);
}

static void show_home(void)
{
    s_msg = s_hint = s_banner = NULL;
    battle_paint_stage(s_root);
    paint_banner();

    bsp_sd_info_t in;
    bsp_sd_get_info(&in);
    if (in.state != BSP_SD_MOUNTED) {
        message("No microSD card.\nInsert one with Tyrian 2.1\ndata in /tyrian.");
        s_hint = battle_hint(s_root, "CANCEL exit");
        return;
    }
    if (!data_present()) {
        message("No Tyrian data.\nPut freeware 2.1 files in\n/tyrian (see docs).");
        s_hint = battle_hint(s_root, "CANCEL exit");
        return;
    }
    message("Tyrian 2.1 data found.\nSELECT to play (sound off).");
    s_hint = battle_hint(s_root, "SELECT play   CANCEL exit");
}

static void start_game(void)
{
#ifdef SOLANA_OS_EMULATOR
    os_toast("Tyrian runs on the badge, not the web emulator");
    return;
#else
    if (s_hint) {
        lv_obj_t *bar = lv_obj_get_parent(s_hint);
        lv_obj_delete(bar);
        s_hint = NULL;
    }
    if (s_msg) {
        lv_obj_t *card = lv_obj_get_parent(s_msg);
        lv_obj_delete(card);
        s_msg = NULL;
    }
    if (s_banner) {
        lv_obj_delete(s_banner);
        s_banner = NULL;
    }
    message("Loading…");
    lv_refr_now(NULL);
    play_video(true);

    s_quit = false;
    s_playing = true;
    os_background_pause();
    s_done = xSemaphoreCreateBinary();
    if (!s_done || xTaskCreateWithCaps(game_task, "tyrian", TASK_STACK, NULL,
                                       TASK_PRIO, &s_task,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "xTaskCreate tyrian failed");
        os_toast("Can't start Tyrian");
        if (s_done) {
            vSemaphoreDelete(s_done);
            s_done = NULL;
        }
        s_task = NULL;
        s_playing = false;
        os_background_unpause();
        play_video(false);
        lv_obj_clean(s_root);
        show_home();
        return;
    }
    os_toast("SELECT fire   CANCEL menu   UP+DOWN Enter");
#endif
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_task = NULL;
    s_done = NULL;
    s_quit = false;
    s_playing = false;
    show_home();
}

static void leave(void)
{
    if (s_task) {
        s_quit = true;
        /* Soft-exit runs on the game task via SDL_PollEvent / SDL_Delay. */
        tyrian_host_request_quit();
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(8000)) != pdTRUE) {
            ESP_LOGW(TAG, "tyrian task did not stop; leaking it");
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    tyrian_core_halt();
    os_background_unpause();
    play_video(false);
    s_playing = false;
    s_root = NULL;
}

static bool key(os_key_t k, bool repeat)
{
    if (s_playing || s_task) {
        /* Chord SELECT+UP+DOWN exits to home (emu_pad exit_chord). */
        emu_pad_sample(&s_pad);
        if (s_pad.exit_chord) {
            int64_t now = esp_timer_get_time();
            if (!s_exit_since) {
                s_exit_since = now;
            } else if (now - s_exit_since >= CHORD_MS * 1000LL) {
                os_post(back_home, NULL);
            }
        } else {
            s_exit_since = 0;
        }
        return true;
    }
    if (k == OS_KEY_SELECT && !repeat && data_present()) {
        start_game();
        return true;
    }
    return false;
}

const os_app_t app_tyrian = {
    .id = "tyrian",
    .name = "Tyrian",
    .symbol = LV_SYMBOL_PLAY,
    .accent = T_RED,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = key,
};
