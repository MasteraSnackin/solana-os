// Cave Story: NXEngine + official freeware data on microSD (/sdcard/cavestory).
//
// Core is libretro NXEngine (GPLv3), vendored under vendor/nxengine. No game
// data ships with the firmware — copy the freeware Doukutsu install onto the
// card (see docs). Sound is muted. While the game runs, Wi-Fi / mesh / cloud /
// game tick / Lua / BLE pause via os_background_pause.
//
// Screen: native 320x240 RGB565 full-bleed. PSRAM blit buffer + prio-4 blit
// task. Game task stack in PSRAM.
//
// Button chords (6 front keys + BOOT):
//   d-pad                 move
//   SELECT                jump
//   CANCEL                fire
//   UP+DOWN / SELECT+CANCEL  inventory (Start)
//   LEFT+RIGHT            map
//   LEFT+RIGHT+UP/DOWN    prev/next weapon
//   SELECT+UP+DOWN        exit to title card
//   BOOT (HOME)           OS exit

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
#include "cavestory_host.h"

static const char *TAG = "cavestory";

#define DATA_DIR        BSP_SD_MOUNT "/cavestory"
#define CHORD_MS        250
#define TASK_STACK      49152
#define TASK_PRIO       4
#define BLIT_TASK_STACK 3072
#define BLIT_TASK_PRIO  4
#define SCALE_W         CAVESTORY_WIDTH
#define SCALE_H         CAVESTORY_HEIGHT
#define FB_BYTES        ((size_t)SCALE_W * (size_t)SCALE_H * sizeof(uint16_t))
#define FRAME_US        33333   /* target ~30 Hz on C5; engine is 60 */

_Static_assert(CAVESTORY_WIDTH == BOARD_LCD_H_RES, "Cave Story width matches panel");
_Static_assert(CAVESTORY_HEIGHT == BOARD_LCD_V_RES, "Cave Story height matches panel");

static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;
static volatile bool s_quit;
static volatile bool s_back_to_menu;

static uint16_t *s_blit_fb[2];
static TaskHandle_t s_blit_task;
static SemaphoreHandle_t s_blit_kick;
static SemaphoreHandle_t s_blit_done;
static portMUX_TYPE s_blit_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int s_blit_pending = -1;
static volatile int s_blit_sending = -1;
static volatile int s_blit_packing = -1;
static volatile int s_blit_shot = -1;
static volatile bool s_blit_quit;
static volatile bool s_have_picture;
static int64_t s_exit_since;
static lv_obj_t *s_root, *s_msg, *s_hint, *s_banner;
static emu_pad_t s_pad;
static bool s_data_ok;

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
            s_back_to_menu = true;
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
            (void)bsp_lcd_blit_rgb565(0, 0, SCALE_W, SCALE_H, s_blit_fb[i], SCALE_W);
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
    s_have_picture = true;

    if (s_blit_fb[0] && s_blit_fb[1] && s_blit_kick) {
        portENTER_CRITICAL(&s_blit_mux);
        bool busy0 = (s_blit_sending == 0 || s_blit_shot == 0 || s_blit_pending == 0);
        bool busy1 = (s_blit_sending == 1 || s_blit_shot == 1 || s_blit_pending == 1);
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

        memcpy(s_blit_fb[i], fb, FB_BYTES);

        portENTER_CRITICAL(&s_blit_mux);
        s_blit_packing = -1;
        s_blit_pending = i;
        portEXIT_CRITICAL(&s_blit_mux);
        xSemaphoreGive(s_blit_kick);
        return true;
    }

    return bsp_lcd_blit_rgb565(0, 0, SCALE_W, SCALE_H, fb, CAVESTORY_FB_STRIDE) == ESP_OK;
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
    s_blit_pending = s_blit_sending = s_blit_packing = s_blit_shot = -1;
    s_have_picture = false;
}

static bool cavestory_direct_shot(void)
{
    uint16_t *fb = NULL;
    bool picture = s_have_picture;

    portENTER_CRITICAL(&s_blit_mux);
    int i = s_blit_pending;
    if (i < 0 || i == s_blit_packing) {
        i = s_blit_sending;
    }
    if (i < 0 || i == s_blit_packing) {
        i = (s_blit_packing == 0) ? 1 : 0;
    }
    if (s_blit_fb[i]) {
        s_blit_shot = i;
        fb = s_blit_fb[i];
    }
    portEXIT_CRITICAL(&s_blit_mux);

    esp_log_level_set("*", ESP_LOG_NONE);
    printf("\ncavestory shot %s\n", picture ? "picture" : "loading");
    printf("SHOT-BEGIN %d %d\n", BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    static uint16_t row[BOARD_LCD_H_RES];
    static unsigned char b64[BOARD_LCD_H_RES * 2 * 4 / 3 + 8];
    for (int y = 0; y < BOARD_LCD_V_RES; y++) {
        memset(row, 0, sizeof(row));
        if (picture && fb && y < SCALE_H) {
            memcpy(row, fb + y * SCALE_W, SCALE_W * sizeof(uint16_t));
        }
        size_t n = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &n, (const unsigned char *)row, sizeof(row));
        b64[n] = 0;
        printf("SHOT %d %d %d %s\n", 0, y, BOARD_LCD_H_RES, b64);
    }
    printf("SHOT-END\n");
    fflush(stdout);
    esp_log_level_set("*", ESP_LOG_INFO);

    portENTER_CRITICAL(&s_blit_mux);
    s_blit_shot = -1;
    portEXIT_CRITICAL(&s_blit_mux);
    return true;
}

static bool blit_start(void)
{
    blit_stop();
    s_blit_fb[0] = heap_caps_malloc(FB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_blit_fb[1] = heap_caps_malloc(FB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_blit_kick = xSemaphoreCreateBinary();
    s_blit_done = xSemaphoreCreateBinary();
    s_blit_quit = false;
    s_blit_pending = s_blit_sending = s_blit_packing = s_blit_shot = -1;
    bool task_ok = false;
    if (s_blit_fb[0] && s_blit_fb[1] && s_blit_kick && s_blit_done) {
#ifndef SOLANA_OS_EMULATOR
        task_ok = xTaskCreateWithCaps(blit_task, "csblit", BLIT_TASK_STACK, NULL,
                                      BLIT_TASK_PRIO, &s_blit_task,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
#else
        task_ok = xTaskCreate(blit_task, "csblit", BLIT_TASK_STACK, NULL,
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
        os_set_direct_shot(cavestory_direct_shot);
        bsp_display_pause_lvgl(true);
    } else {
        os_set_direct_shot(NULL);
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
            ESP_LOGW(TAG, "cavestory task did not stop; leaking it");
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    cavestory_core_halt();
    os_background_unpause();
    s_back_to_menu = false;
    play_video(false);
    if (s_root) {
        lv_obj_clean(s_root);
        show_menu();
    }
}

static void emu_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "emu_task %s", DATA_DIR);
    os_background_pause();
    if (!cavestory_core_boot(DATA_DIR)) {
        ESP_LOGE(TAG, "boot failed");
        os_toast("Cave Story failed to start");
        s_back_to_menu = true;
        goto out;
    }
    (void)blit_start();
    ESP_LOGI(TAG, "running %s", cavestory_core_title());
    s_exit_since = 0;
    emu_pad_reset(&s_pad);

    int64_t next = esp_timer_get_time(), stat_t = next, last_idle = next;
    int emulated = 0, shown = 0, skipped = 0, late = 0;
    s_have_picture = false;
    while (!s_quit) {
        int64_t now = esp_timer_get_time();
        emu_pad_sample(&s_pad);
        chords(now);
        if (s_quit) {
            break;
        }
        const uint16_t *fb = NULL;
        int n = cavestory_core_tick(joypad(), &fb);
        if (n < 0) {
            s_back_to_menu = true;
            break;
        }
        if (n > 0) {
            emulated += n;
            if (present(fb)) {
                shown++;
            } else if (fb) {
                skipped++;
            }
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
                late++;
            }
            taskYIELD();
        }
        if (now - stat_t >= 5000000) {
            double s = (now - stat_t) / 1e6;
            ESP_LOGI(TAG, "%.1f ticks/s, %.1f shown, %d skip, %d resyncs",
                     emulated / s, shown / s, skipped, late);
            stat_t = now;
            emulated = shown = skipped = late = 0;
        }
    }
out:
    blit_stop();
    cavestory_core_halt();
    xSemaphoreGive(s_done);
    if (s_back_to_menu) {
        os_post(back_to_menu, NULL);
    }
#ifndef SOLANA_OS_EMULATOR
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

static bool path_is_file(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool path_is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool data_present(void)
{
    char exe[220], npc[220];
    snprintf(exe, sizeof(exe), "%s/Doukutsu.exe", DATA_DIR);
    snprintf(npc, sizeof(npc), "%s/data/npc.tbl", DATA_DIR);
    return path_is_file(exe) && path_is_file(npc);
}

static void paint_banner(void)
{
    s_banner = battle_card(s_root, 8, 4, OS_ROOT_W - 16, 36, T_RED);
    lv_obj_t *title = battle_label(s_banner, &sol_font_20, T_NAVY, "Cave Story");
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

static void show_menu(void)
{
    s_msg = s_hint = s_banner = NULL;
    battle_paint_stage(s_root);
    paint_banner();

    bsp_sd_info_t in;
    bsp_sd_get_info(&in);
    if (in.state != BSP_SD_MOUNTED) {
        s_data_ok = false;
        message("No microSD card.\nInsert one with freeware\nCave Story in /cavestory.");
        s_hint = battle_hint(s_root, "CANCEL exit");
        return;
    }
    if (!path_is_dir(DATA_DIR) || !data_present()) {
        s_data_ok = false;
        message("Missing freeware data.\nPut Doukutsu.exe + data/\nin /cavestory on the card.");
        s_hint = battle_hint(s_root, "CANCEL exit");
        ESP_LOGI(TAG, "picker missing data under %s", DATA_DIR);
        return;
    }
    s_data_ok = true;
    message("Freeware data found.\nSELECT play\nSELECT+UP+DOWN exit game");
    s_hint = battle_hint(s_root, "SELECT play   CANCEL exit");
    ESP_LOGI(TAG, "picker ready %s", DATA_DIR);
}

static void start(void)
{
#ifdef SOLANA_OS_EMULATOR
    os_toast("Cave Story runs on the badge, not the web emulator");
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
    s_back_to_menu = false;
    ESP_LOGI(TAG, "start %s", DATA_DIR);
    os_background_pause();
    s_done = xSemaphoreCreateBinary();
    if (!s_done || xTaskCreateWithCaps(emu_task, "cavestory", TASK_STACK, NULL,
                                       TASK_PRIO, &s_task,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "xTaskCreate cavestory failed");
        os_toast("Can't start Cave Story");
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
    os_toast("SELECT jump  CANCEL fire  L+R map");
#endif
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_task = NULL;
    s_done = NULL;
    s_quit = false;
    s_back_to_menu = false;
    show_menu();
}

static void leave(void)
{
    s_back_to_menu = false;
    if (s_task) {
        s_quit = true;
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(8000)) != pdTRUE) {
            ESP_LOGW(TAG, "cavestory task did not stop; leaking it");
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    cavestory_core_halt();
    os_background_unpause();
    play_video(false);
    s_root = NULL;
}

static bool key(os_key_t k, bool repeat)
{
    if (s_task) {
        return true;
    }
    if (s_data_ok && k == OS_KEY_SELECT && !repeat) {
        start();
        return true;
    }
    return false;
}

const os_app_t app_cavestory = {
    .id = "cavestory",
    .name = "Cave Story",
    .symbol = LV_SYMBOL_PLAY,
    .accent = T_RED,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = key,
};
