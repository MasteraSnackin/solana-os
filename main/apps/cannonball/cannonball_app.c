// Cannonball (OutRun): plays from a MAME 'outrun' Rev B romset on microSD.
//
// Engine is Chris White's Cannonball (via pico-outrun's SDL-free subset),
// under vendor/cannonball. Sound is muted. No ROMs ship with the firmware —
// copy a legally owned set onto the card. Do not commit copyrighted ROMs.
//
// Threads: OS callbacks on the OS task. Game loop in a FreeRTOS task
// (32 KB stack in PSRAM, prio 4). While racing, Wi-Fi / mesh / cloud /
// game tick / Lua / BLE pause.
//
// Screen: native 320x224 letterboxed on 320x240 (8px bars). RGB565 blit.
//
// Button chords (6 front keys + BOOT):
//   LEFT / RIGHT          steer
//   UP                    view change (with Start chord)
//   DOWN                  (unused / brake alias via CANCEL)
//   SELECT                accelerate
//   CANCEL                brake
//   UP+DOWN / SELECT+CANCEL  Start (begin race / confirm)
//   LEFT+RIGHT            Coin (freeplay still uses Start)
//   L/R chords            gear toggle
//   SELECT+UP+DOWN        exit to menu
//   BOOT (HOME)           OS exit

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifndef SOLANA_OS_EMULATOR
#include "freertos/idf_additions.h"
#endif
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"

#include "bsp.h"
#include "core/os.h"
#include "core/theme_battle.h"
#include "core/ui.h"
#include "apps/emu_pad.h"
#include "cannonball_host.h"

static const char *TAG = "cannonball";

#define CHORD_MS        250
#define ROMS_DIR        BSP_SD_MOUNT "/cannonball"
#define ROMS_DIR_ALT    BSP_SD_MOUNT "/roms/ORUN"
#define TASK_STACK      32768
#define TASK_PRIO       4
#define BLIT_TASK_STACK 3072
#define BLIT_TASK_PRIO  4
#define SCALE_W         CANNONBALL_WIDTH
#define SCALE_H         CANNONBALL_HEIGHT
#define CB_BLIT_X       0
#define CB_BLIT_Y       0
#define CB_FB_BYTES     ((size_t)SCALE_W * (size_t)SCALE_H * sizeof(uint16_t))
#define FRAME_US        33333   /* ~30 Hz display budget */

_Static_assert(CANNONBALL_WIDTH == BOARD_LCD_H_RES, "Cannonball width matches panel");
_Static_assert(CANNONBALL_HEIGHT == BOARD_LCD_V_RES, "Cannonball height matches panel");

static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;
static volatile bool s_quit;
static volatile bool s_back_to_list;

static uint16_t *s_blit_fb[2];
static TaskHandle_t s_blit_task;
static SemaphoreHandle_t s_blit_kick;
static SemaphoreHandle_t s_blit_done;
static portMUX_TYPE s_blit_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int s_blit_pending = -1;
static volatile int s_blit_sending = -1;
static volatile int s_blit_packing = -1;
static volatile bool s_blit_quit;

static lv_obj_t *s_root, *s_msg, *s_hint, *s_banner;
static char s_play_dir[96];
static int64_t s_exit_since;
static emu_pad_t s_pad;

static uint32_t joypad(void)
{
    uint32_t held = emu_pad_joy(&s_pad);
    emu_pad_log(&s_pad, held, TAG);
    return held;
}

static void chords(int64_t now)
{
    if (s_pad.exit_chord) {
        if (!s_exit_since) {
            s_exit_since = now;
        } else if (now - s_exit_since >= CHORD_MS * 1000LL) {
            s_back_to_list = true;
            s_quit = true;
        }
    } else {
        s_exit_since = 0;
    }
}

static void blit_task(void *arg)
{
    (void)arg;
    while (!s_blit_quit) {
        if (xSemaphoreTake(s_blit_kick, pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }
        for (;;) {
            portENTER_CRITICAL(&s_blit_mux);
            int i = s_blit_pending;
            if (i < 0 || i == s_blit_packing) {
                portEXIT_CRITICAL(&s_blit_mux);
                break;
            }
            s_blit_pending = -1;
            s_blit_sending = i;
            portEXIT_CRITICAL(&s_blit_mux);
            (void)bsp_lcd_blit_rgb565(CB_BLIT_X, CB_BLIT_Y, SCALE_W, SCALE_H,
                                      s_blit_fb[i], SCALE_W);
            portENTER_CRITICAL(&s_blit_mux);
            s_blit_sending = -1;
            portEXIT_CRITICAL(&s_blit_mux);
        }
    }
    if (s_blit_done) {
        xSemaphoreGive(s_blit_done);
    }
#ifndef SOLANA_OS_EMULATOR
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

static bool present(const uint16_t *fb)
{
    if (s_quit || !fb) {
        return false;
    }
    if (s_blit_fb[0] && s_blit_fb[1] && s_blit_kick) {
        portENTER_CRITICAL(&s_blit_mux);
        bool busy0 = (s_blit_sending == 0 || s_blit_pending == 0);
        bool busy1 = (s_blit_sending == 1 || s_blit_pending == 1);
        if (busy0 && busy1) {
            portEXIT_CRITICAL(&s_blit_mux);
            return false;
        }
        int i = busy0 ? 1 : 0;
        if (s_blit_pending == i) {
            s_blit_pending = -1;
        }
        s_blit_packing = i;
        portEXIT_CRITICAL(&s_blit_mux);
        memcpy(s_blit_fb[i], fb, CB_FB_BYTES);
        portENTER_CRITICAL(&s_blit_mux);
        s_blit_packing = -1;
        s_blit_pending = i;
        portEXIT_CRITICAL(&s_blit_mux);
        xSemaphoreGive(s_blit_kick);
        return true;
    }
    return bsp_lcd_blit_rgb565(CB_BLIT_X, CB_BLIT_Y, SCALE_W, SCALE_H, fb,
                               CANNONBALL_FB_STRIDE) == ESP_OK;
}

static void blit_stop(void)
{
    if (s_blit_task) {
        s_blit_quit = true;
        if (s_blit_kick) {
            xSemaphoreGive(s_blit_kick);
        }
        if (s_blit_done) {
            (void)xSemaphoreTake(s_blit_done, pdMS_TO_TICKS(2000));
        }
        s_blit_task = NULL;
    }
    if (s_blit_kick) {
        vSemaphoreDelete(s_blit_kick);
        s_blit_kick = NULL;
    }
    if (s_blit_done) {
        vSemaphoreDelete(s_blit_done);
        s_blit_done = NULL;
    }
    heap_caps_free(s_blit_fb[0]);
    heap_caps_free(s_blit_fb[1]);
    s_blit_fb[0] = s_blit_fb[1] = NULL;
    s_blit_pending = s_blit_sending = s_blit_packing = -1;
}

static bool blit_start(void)
{
    blit_stop();
    s_blit_fb[0] = heap_caps_malloc(CB_FB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_blit_fb[1] = heap_caps_malloc(CB_FB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_blit_kick = xSemaphoreCreateBinary();
    s_blit_done = xSemaphoreCreateBinary();
    s_blit_quit = false;
    s_blit_pending = s_blit_sending = s_blit_packing = -1;
    bool task_ok = false;
    if (s_blit_fb[0] && s_blit_fb[1] && s_blit_kick && s_blit_done) {
#ifndef SOLANA_OS_EMULATOR
        task_ok = xTaskCreateWithCaps(blit_task, "cblit", BLIT_TASK_STACK, NULL,
                                      BLIT_TASK_PRIO, &s_blit_task,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
#else
        task_ok = xTaskCreate(blit_task, "cblit", BLIT_TASK_STACK, NULL,
                              BLIT_TASK_PRIO, &s_blit_task) == pdPASS;
#endif
    }
    if (!task_ok) {
        ESP_LOGW(TAG, "async blit unavailable");
        if (s_blit_kick) {
            vSemaphoreDelete(s_blit_kick);
            s_blit_kick = NULL;
        }
        if (s_blit_done) {
            vSemaphoreDelete(s_blit_done);
            s_blit_done = NULL;
        }
        s_blit_task = NULL;
        heap_caps_free(s_blit_fb[1]);
        s_blit_fb[1] = NULL;
        if (!s_blit_fb[0]) {
            blit_stop();
        }
        return false;
    }
    return true;
}

static void play_video(bool on)
{
    if (on) {
        bsp_display_pause_lvgl(true);
    } else {
        blit_stop();
        bsp_display_pause_lvgl(false);
        if (s_root) {
            lv_obj_set_hidden(s_root, false);
        }
    }
}

static void show_menu(void);

static void back_to_menu(void *arg)
{
    (void)arg;
    if (s_task) {
        s_quit = true;
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(8000)) != pdTRUE) {
            ESP_LOGW(TAG, "task did not stop; leaking");
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    cannonball_core_halt();
    os_background_unpause();
    s_back_to_list = false;
    play_video(false);
    if (s_root) {
        lv_obj_clean(s_root);
        show_menu();
    }
}

static void emu_task(void *arg)
{
    const char *dir = (const char *)arg;
    ESP_LOGI(TAG, "emu_task %s", dir);
    os_background_pause();
    if (!cannonball_core_boot(dir)) {
        ESP_LOGE(TAG, "boot failed: %s", cannonball_core_status());
        os_toast(cannonball_core_status()[0] ? cannonball_core_status()
                                             : "Cannonball failed");
        s_back_to_list = true;
        goto out;
    }
    (void)blit_start();
    ESP_LOGI(TAG, "running %s", cannonball_core_status());
    s_exit_since = 0;
    emu_pad_reset(&s_pad);

    int64_t next = esp_timer_get_time(), last_idle = next;
    while (!s_quit) {
        int64_t now = esp_timer_get_time();
        emu_pad_sample(&s_pad);
        chords(now);
        if (s_quit) {
            break;
        }
        const uint16_t *fb = NULL;
        int n = cannonball_core_tick(joypad(), &fb);
        if (n < 0) {
            s_back_to_list = true;
            break;
        }
        if (n > 0) {
            (void)present(fb);
            next += FRAME_US;
        }
        now = esp_timer_get_time();
        if (now - last_idle >= 1000000) {
            vTaskDelay(1);
            last_idle = now;
        } else if (next - now >= 10000) {
            vTaskDelay(pdMS_TO_TICKS((next - now) / 1000));
        } else {
            if (now - next > 100000) {
                next = now;
            }
            taskYIELD();
        }
    }
out:
    blit_stop();
    cannonball_core_halt();
    xSemaphoreGive(s_done);
    if (s_back_to_list) {
        os_post(back_to_menu, NULL);
    }
#ifndef SOLANA_OS_EMULATOR
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

static bool dir_has_probe(const char *dir)
{
    /* One master CPU ROM from the Rev B set. */
    char path[160];
    snprintf(path, sizeof(path), "%s/epr-10380b.133", dir);
    struct stat st;
    if (stat(path, &st) == 0) {
        return true;
    }
    snprintf(path, sizeof(path), "%s/outrun/epr-10380b.133", dir);
    return stat(path, &st) == 0;
}

static void paint_banner(void)
{
    s_banner = battle_card(s_root, 8, 4, OS_ROOT_W - 16, 36, T_ORANGE);
    lv_obj_t *title = battle_label(s_banner, &sol_font_20, T_NAVY, "Cannonball");
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 12, BATTLE_STRIPE_H / 2);
}

static void message(const char *text)
{
    lv_obj_t *card = battle_card(s_root, 16, 56, OS_ROOT_W - 32, 120, T_YELLOW);
    s_msg = battle_label(card, &sol_font_14, T_INK, text);
    lv_obj_set_width(s_msg, OS_ROOT_W - 56);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_msg, LV_ALIGN_CENTER, 0, BATTLE_STRIPE_H / 2);
}

static void show_menu(void)
{
    s_msg = s_hint = s_banner = NULL;
    battle_paint_stage(s_root);
    paint_banner();

    bsp_sd_info_t in;
    bsp_sd_get_info(&in);
    if (in.state != BSP_SD_MOUNTED) {
        message("No microSD card.\nPut OutRun Rev B ROMs in\n/cannonball or /roms/ORUN.");
        s_hint = battle_hint(s_root, "CANCEL exit");
        s_play_dir[0] = 0;
        return;
    }

    if (dir_has_probe(ROMS_DIR)) {
        strlcpy(s_play_dir, ROMS_DIR, sizeof(s_play_dir));
    } else if (dir_has_probe(ROMS_DIR_ALT)) {
        strlcpy(s_play_dir, ROMS_DIR_ALT, sizeof(s_play_dir));
    } else {
        message("No OutRun ROMs found.\nCopy MAME 'outrun' Rev B into\n/cannonball (see docs).");
        s_hint = battle_hint(s_root, "CANCEL exit");
        s_play_dir[0] = 0;
        return;
    }

    char buf[192];
    snprintf(buf, sizeof(buf),
             "Romset ready:\n%s\n\nMuted. Pack ~2.7 MB PSRAM.\nSELECT = race",
             s_play_dir);
    message(buf);
    s_hint = battle_hint(s_root, "SELECT play   CANCEL exit");
}

static void start(void)
{
#ifdef SOLANA_OS_EMULATOR
    os_toast("Cannonball runs on the badge, not the web emulator");
    return;
#else
    if (!s_play_dir[0]) {
        return;
    }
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
    message("Packing ROMs…\n(this can take a few seconds)");
    lv_refr_now(NULL);
    play_video(true);

    s_quit = false;
    s_back_to_list = false;
    ESP_LOGI(TAG, "start %s", s_play_dir);
    os_background_pause();
    s_done = xSemaphoreCreateBinary();
    if (!s_done || xTaskCreateWithCaps(emu_task, "cannon", TASK_STACK, s_play_dir,
                                       TASK_PRIO, &s_task,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "xTaskCreate failed");
        os_toast("Can't start Cannonball");
        if (s_done) {
            vSemaphoreDelete(s_done);
            s_done = NULL;
        }
        s_task = NULL;
        os_background_unpause();
        play_video(false);
        lv_obj_clean(s_root);
        show_menu();
        return;
    }
    os_toast("SELECT gas  CANCEL brake  U+D start");
#endif
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_task = NULL;
    s_done = NULL;
    s_quit = false;
    s_back_to_list = false;
    show_menu();
}

static void leave(void)
{
    s_back_to_list = false;
    if (s_task) {
        s_quit = true;
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(8000)) != pdTRUE) {
            ESP_LOGW(TAG, "task did not stop; leaking");
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    cannonball_core_halt();
    os_background_unpause();
    play_video(false);
    s_root = NULL;
}

static bool key(os_key_t k, bool repeat)
{
    if (s_task) {
        return true;
    }
    if (k == OS_KEY_SELECT && !repeat && s_play_dir[0]) {
        start();
        return true;
    }
    return false;
}

const os_app_t app_cannonball = {
    .id = "cannonball",
    .name = "Cannonball",
    .symbol = LV_SYMBOL_PLAY,
    .accent = T_ORANGE,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = key,
};
