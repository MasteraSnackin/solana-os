// Super Nintendo: plays a .sfc / .smc ROM from the microSD card (/sdcard/roms).
//
// The CPU/PPU core is snes9x2002 (PocketSNES / Snes9x 1.39), vendored under
// vendor/snes9x2002. Interpreter only (no ARM asm). No ROM ships with the
// firmware: copy a legally owned dump onto the card.
//
// Threads: OS callbacks run on the OS task (LVGL locked). Emulation runs in
// its own FreeRTOS task at priority 3 (below the prio-4 blit helper and OS),
// with the 16 KB stack in PSRAM so xTaskCreate still works after Game Boy
// leaves internal heap fragmented (~28 KB free).
// Background radios and services (Wi-Fi, ESP-NOW mesh, cloud, game tick,
// Lua host, BLE) pause for the ROM and restore on the list, HOME, or exit.
//
// Screen: 256x224 stretched nearest-neighbour to the full 320x240 ILI9341
// at (0, 0), same fill as GB fullscreen (covers the status bar). Drawn
// frames are packed into a PSRAM double-buffer (2x153 KB) and a prio-4 blit
// task sends them to the ILI9341 (not an LVGL image). Pack buffers are
// allocated after the ROM so a 4 MB cart still gets the large PSRAM block.
// Frameskip 3 (1 of 4 PPU frames drawn); the interpreter will not hit 60 on
// 240 MHz. Sound is off.
//
// Button chords (6 front keys + BOOT on the back; calibrated os_key map):
//   d-pad                 SNES d-pad
//   SELECT                A
//   CANCEL                B
//   UP+DOWN               START (latched; d-pad swallowed until both release)
//   SELECT+CANCEL         START (second mapping; does not steal HOME)
//   LEFT+RIGHT            SELECT
//   LEFT+RIGHT+UP / DOWN  L / R
//   SELECT+START          exit to ROM list  (badge SELECT + UP+DOWN)
//   SELECT+A              save state to current slot (.ssN on SD)
//   SELECT+B              load state from current slot
//   START+LEFT / RIGHT    previous / next save-state slot (0–9)
//   BOOT (HOME)           OS exit; battery SRAM is written
//   console `key start|a|b|l|r [ms]` injects those SNES buttons (default 2000)
// Battery SRAM still auto-writes to <rom>.sav when dirty and on quit.
// Save states are <rom>.ss0 … <rom>.ss9 next to the ROM. X/Y are not on the pad.

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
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
#include "core/ui.h"
#include "apps/emu_cover.h"
#include "apps/emu_pad.h"
#include "apps/emu_state.h"
#include "apps/emu_thumb.h"
#include "apps/rom_browser.h"
#include "snesemu_host.h"

static const char *TAG = "snesemu";

#define FRAME_US        16743
#define SAVE_EVERY_US   (60 * 1000000LL)
#define SAVE_IDLE_US    (2 * 1000000LL)
#define PATH_MAX_LEN    200
#define CHORD_MS        250
#define ROMS_DIR        BSP_SD_MOUNT "/roms"
#define TASK_STACK      16384
#define TASK_PRIO       3   // below blit/OS; OS is parked on the button queue during play
#define BLIT_TASK_STACK 3072
#define BLIT_TASK_PRIO  4   // same as LVGL: start DMA, then block so emu runs
#define SCALE_W         BOARD_LCD_H_RES
#define SCALE_H         BOARD_LCD_V_RES
#define SNES_BLIT_X     0
#define SNES_BLIT_Y     0
#define SNES_FB_BYTES   ((size_t)SCALE_W * (size_t)SCALE_H * sizeof(uint16_t))

_Static_assert(SNES_WIDTH * 5 / 4 == SCALE_W, "SNES width 4:5");
_Static_assert(SNES_HEIGHT * 15 / 14 == SCALE_H, "SNES height 14:15");

static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;
static volatile bool s_quit;
static volatile bool s_back_to_list;

// Direct blit: emu packs into the buffer the DMA task is not sending. Pending
// is cleared while packing so the blit task cannot start DMA on a live copy.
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
static volatile unsigned s_fb_nonblack;
static volatile bool s_have_picture;
static int64_t s_exit_since, s_state_since;
static bool s_state_armed = true;
static bool s_slot_armed = true;
static int s_state_slot;
static lv_obj_t *s_root, *s_msg, *s_hint, *s_path_lbl;
static emu_cover_t s_cover;
static int s_cover_sel = -1;
static ui_list_t *s_list;
static EXT_RAM_BSS_ATTR rom_browser_t s_browser;
static char s_play_path[PATH_MAX_LEN];
static char s_sav_path[PATH_MAX_LEN];
static emu_pad_t s_pad;
static const uint16_t *s_last_fb;

static void sav_from_rom(char *sav, size_t n, const char *rom)
{
    strlcpy(sav, rom, n);
    char *slash = strrchr(sav, '/');
    char *dot = strrchr(slash ? slash + 1 : sav, '.');
    if (dot) {
        strlcpy(dot, ".sav", n - (size_t)(dot - sav));
    } else {
        strlcat(sav, ".sav", n);
    }
}

static uint32_t joypad(void)
{
    uint32_t held = emu_pad_joy(&s_pad);
    emu_pad_log(&s_pad, held, TAG);
    return held;
}

static void toast_slot(void)
{
    char msg[28];
    bool used = emu_state_exists(s_play_path, s_state_slot);
    snprintf(msg, sizeof(msg), "Slot %d%s", s_state_slot, used ? "" : " (empty)");
    os_toast(msg);
    if (used) {
        (void)emu_thumb_show_lcd(s_play_path, s_state_slot);
    }
}

static void toast_state(bool save, bool ok)
{
    char msg[32];
    if (save) {
        snprintf(msg, sizeof(msg), ok ? "Saved slot %d" : "Save slot %d failed",
                 s_state_slot);
    } else {
        snprintf(msg, sizeof(msg), ok ? "Loaded slot %d" : "Slot %d empty/fail",
                 s_state_slot);
    }
    os_toast(msg);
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

    if (s_pad.slot_dec_chord || s_pad.slot_inc_chord) {
        if (s_slot_armed) {
            s_state_slot = emu_state_clamp_slot(
                s_state_slot + (s_pad.slot_inc_chord ? 1 : -1));
            toast_slot();
            s_slot_armed = false;
        }
    } else {
        s_slot_armed = true;
    }

    if (s_pad.save_chord || s_pad.load_chord) {
        if (s_state_armed && (!s_state_since || now - s_state_since >= CHORD_MS * 1000LL)) {
            char path[PATH_MAX_LEN];
            emu_state_path(path, sizeof(path), s_play_path, s_state_slot);
            if (s_pad.save_chord) {
                bool ok = snes_core_state_save(path);
                if (ok && s_last_fb) {
                    (void)emu_thumb_save(s_play_path, s_state_slot, s_last_fb,
                                         SNES_WIDTH, SNES_HEIGHT, SNES_FB_STRIDE);
                } else if (!ok) {
                    emu_thumb_remove(s_play_path, s_state_slot);
                }
                toast_state(true, ok);
            } else {
                toast_state(false, snes_core_state_load(path));
            }
            s_state_since = now;
            s_state_armed = false;
        }
    } else {
        s_state_armed = true;
        s_state_since = 0;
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
            (void)bsp_lcd_blit_rgb565(SNES_BLIT_X, SNES_BLIT_Y, SCALE_W, SCALE_H,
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

static unsigned fb_nonblack(const uint16_t *fb, int stride)
{
    unsigned n = 0;
    for (int r = 0; r < SNES_HEIGHT; r++) {
        const uint16_t *row = fb + r * stride;
        for (int c = 0; c < SNES_WIDTH; c++) {
            if (row[c]) {
                n++;
            }
        }
    }
    return n;
}

// Nearest-neighbour 256x224 → 320x240. Width: 5 dest from 4 src (first
// duplicated). Height: 15 dest from 14 src (first of each 14 duplicated).
static void stretch_nn(uint16_t *dst, const uint16_t *src)
{
    for (int g = 0; g < 16; g++) {
        for (int r = 0; r < 14; r++) {
            const uint16_t *s = src + (size_t)(g * 14 + r) * SNES_FB_STRIDE;
            uint16_t *d = dst;
            for (int x = 0; x < SNES_WIDTH; x += 4) {
                uint16_t a = s[x], b = s[x + 1], c = s[x + 2], e = s[x + 3];
                d[0] = a;
                d[1] = a;
                d[2] = b;
                d[3] = c;
                d[4] = e;
                d += 5;
            }
            dst += SCALE_W;
            if (r == 0) {
                memcpy(dst, dst - SCALE_W, SCALE_W * sizeof(uint16_t));
                dst += SCALE_W;
            }
        }
    }
}

static bool present(const uint16_t *fb)
{
    if (s_quit || !fb) {
        return false;
    }
    unsigned nb = fb_nonblack(fb, SNES_FB_STRIDE);
    s_fb_nonblack = nb;
    // Forced-blank / uninit pix is all 0. Blitting that punched a black 240x160
    // hole through the frozen "Loading…" label, which looked like a hang.
    if (!s_have_picture && nb < 80) {
        return true;
    }
    s_have_picture = true;
    if (!s_blit_fb[0] || !s_blit_fb[1] || !s_blit_kick) {
        if (s_blit_fb[0]) {
            stretch_nn(s_blit_fb[0], fb);
            return bsp_lcd_blit_rgb565(SNES_BLIT_X, SNES_BLIT_Y, SCALE_W, SCALE_H,
                                       s_blit_fb[0], SCALE_W) == ESP_OK;
        }
        return bsp_lcd_blit_rgb565((BOARD_LCD_H_RES - SNES_WIDTH) / 2, 8,
                                   SNES_WIDTH, SNES_HEIGHT, fb, SNES_FB_STRIDE) == ESP_OK;
    }

    portENTER_CRITICAL(&s_blit_mux);
    bool busy0 = (s_blit_sending == 0 || s_blit_shot == 0);
    bool busy1 = (s_blit_sending == 1 || s_blit_shot == 1);
    if (busy0 && busy1) {
        portEXIT_CRITICAL(&s_blit_mux);
        return true;
    }
    int i = busy0 ? 1 : 0;
    if (s_blit_pending == i) {
        s_blit_pending = -1;
    }
    s_blit_packing = i;
    portEXIT_CRITICAL(&s_blit_mux);

    stretch_nn(s_blit_fb[i], fb);

    portENTER_CRITICAL(&s_blit_mux);
    s_blit_packing = -1;
    s_blit_pending = i;
    portEXIT_CRITICAL(&s_blit_mux);
    xSemaphoreGive(s_blit_kick);
    return true;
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
    s_fb_nonblack = 0;
}

static bool snes_direct_shot(void)
{
    uint16_t *fb = NULL;
    unsigned nb = s_fb_nonblack;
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
    printf("\nsnes shot %s %u nonblack\n", picture ? "picture" : "loading", (unsigned)nb);
    printf("SHOT-BEGIN %d %d\n", BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    static uint16_t row[BOARD_LCD_H_RES];
    static unsigned char b64[BOARD_LCD_H_RES * 2 * 4 / 3 + 8];
    for (int y = 0; y < BOARD_LCD_V_RES; y++) {
        memset(row, 0, sizeof(row));
        if (picture && fb) {
            memcpy(row, fb + y * SCALE_W, SCALE_W * sizeof(uint16_t));
        }
        size_t n = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &n, (const unsigned char *)row,
                              sizeof(row));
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
    s_blit_fb[0] = heap_caps_malloc(SNES_FB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_blit_fb[1] = heap_caps_malloc(SNES_FB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_blit_kick = xSemaphoreCreateBinary();
    s_blit_done = xSemaphoreCreateBinary();
    s_blit_quit = false;
    s_blit_pending = s_blit_sending = s_blit_packing = s_blit_shot = -1;
    bool task_ok = false;
    if (s_blit_fb[0] && s_blit_fb[1] && s_blit_kick && s_blit_done) {
#ifndef SOLANA_OS_EMULATOR
        task_ok = xTaskCreateWithCaps(blit_task, "snesblit", BLIT_TASK_STACK, NULL,
                                      BLIT_TASK_PRIO, &s_blit_task,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
#else
        task_ok = xTaskCreate(blit_task, "snesblit", BLIT_TASK_STACK, NULL,
                              BLIT_TASK_PRIO, &s_blit_task) == pdPASS;
#endif
    }
    if (!task_ok) {
        ESP_LOGW(TAG, "async blit unavailable (SRAM %u PSRAM %u largest %u); stretch on the emu task",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        // Keep one stretch buffer so shot and the panel still fill 320x240.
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
    ESP_LOGI(TAG, "fullscreen blit 320x240 at (%d,%d), pack %u B x2",
             SNES_BLIT_X, SNES_BLIT_Y, (unsigned)SNES_FB_BYTES);
    return true;
}

static void play_video(bool on)
{
    if (on) {
        // Keep the last LVGL frame (a "Loading…" label) on the panel while
        // the ROM copies.
        os_set_direct_shot(snes_direct_shot);
        bsp_display_pause_lvgl(true);
        // blit_start() waits until snes_core_boot so a 4 MB cart still gets
        // the large PSRAM block. Pack buffers are the 320x240 stretch (2x153 KB).
    } else {
        os_set_direct_shot(NULL);
        blit_stop();
        bsp_display_pause_lvgl(false);
        if (s_root) {
            lv_obj_set_hidden(s_root, false);
        }
    }
}

static void show_picker(void);
static void picker_forget_ui(void);

static void back_to_list(void *arg)
{
    (void)arg;
    if (s_task) {
        s_quit = true;
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(8000)) != pdTRUE) {
            ESP_LOGW(TAG, "emulator task did not stop; leaking it");
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    snes_core_halt();
    os_background_unpause();
    s_back_to_list = false;
    play_video(false);
    if (s_root) {
        lv_obj_clean(s_root);
        picker_forget_ui();
        show_picker();
    }
}

static void emu_task(void *arg)
{
    const char *path = (const char *)arg;
    ESP_LOGI(TAG, "emu_task %s", path);
    sav_from_rom(s_sav_path, sizeof(s_sav_path), path);
    os_background_pause();
    if (!snes_core_boot(path, s_sav_path)) {
        s_back_to_list = true;
        goto out;
    }
    if (!blit_start()) {
        ESP_LOGW(TAG, "pack buffers unavailable; stretch 320x240 on the emu task");
    }
    ESP_LOGI(TAG, "running %s", snes_core_title()[0] ? snes_core_title() : path);
    s_exit_since = s_state_since = 0;
    s_state_armed = true;
    s_slot_armed = true;
    s_state_slot = 0;
    emu_pad_reset(&s_pad);

    int64_t next = esp_timer_get_time(), last_save = next, stat_t = next, last_touch = next;
    int64_t last_idle = next;
    int emulated = 0, shown = 0, late = 0, stalls = 0;
    s_have_picture = false;
    s_fb_nonblack = 0;
    s_last_fb = NULL;
    while (!s_quit) {
        int64_t now = esp_timer_get_time();
        emu_pad_sample(&s_pad);
        chords(now);
        if (s_quit) {
            break;
        }
        const uint16_t *fb = NULL;
        int n = snes_core_frame(joypad(), &fb);
        if (n > 0) {
            emulated += n;
            if (fb) {
                s_last_fb = fb;
            }
            shown += present(fb);
            if (snes_core_save_dirty()) {
                last_touch = now;
            }
            next += (int64_t)n * FRAME_US;
        } else {
            stalls++;
        }
        now = esp_timer_get_time();
        // IDLE (prio 0) pets the task WDT. Yielding never runs it; one tick
        // every ~1 s is enough and costs ~1% vs 10 ms every frame.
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
            ESP_LOGI(TAG, "%.1f emulated fps, %.1f shown (skip %d), %.0f ms/emu-frame, %d resyncs, %u nonblack%s%s",
                     emulated / s, shown / s, snes_core_frameskip(),
                     s * 1000.0 / (emulated > 0 ? emulated : 1), late,
                     (unsigned)s_fb_nonblack,
                     s_have_picture ? "" : " loading",
                     stalls ? " stall" : "");
            stat_t = now;
            emulated = shown = late = stalls = 0;
        }
        if (snes_core_save_dirty() && now - last_touch >= SAVE_IDLE_US) {
            snes_core_save(s_sav_path, false);
            last_save = now;
        } else if (snes_core_save_dirty() && now - last_save >= SAVE_EVERY_US) {
            snes_core_save(s_sav_path, false);
            last_save = now;
        }
    }
    snes_core_save(s_sav_path, false);
out:
    snes_core_halt();
    xSemaphoreGive(s_done);
    if (s_back_to_list) {
        os_post(back_to_list, NULL);
    }
    vTaskDeleteWithCaps(NULL);
}

static bool is_rom(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".sfc") || !strcasecmp(dot, ".smc"));
}

static void rom_row(int i, ui_row_t *row, void *ctx)
{
    (void)ctx;
    rom_browser_fill_row(&s_browser, i, row);
}

static void picker_forget_ui(void)
{
    s_list = NULL;
    s_hint = s_msg = s_path_lbl = NULL;
    emu_cover_init(&s_cover);
    s_cover_sel = -1;
}

static void clear_picker_ui(void)
{
    if (s_list) {
        ui_list_show(s_list, false);
        s_list = NULL;
    }
    if (s_hint) {
        lv_obj_delete(s_hint);
        s_hint = NULL;
    }
    if (s_msg) {
        lv_obj_delete(s_msg);
        s_msg = NULL;
    }
    if (s_path_lbl) {
        lv_obj_delete(s_path_lbl);
        s_path_lbl = NULL;
    }
    emu_cover_clear(&s_cover);
    s_cover_sel = -1;
}

static void refresh_cover(void)
{
    if (!s_list || !s_cover.img) {
        return;
    }
    int i = ui_list_selected(s_list);
    if (i == s_cover_sel) {
        return;
    }
    s_cover_sel = i;
    const char *rom = rom_browser_rom_path(&s_browser, i);
    char cover[ROM_BROWSER_PATH_MAX];
    if (rom && rom_browser_cover_path(rom, s_browser.nvs_ns, cover, sizeof(cover))) {
        (void)emu_cover_show(&s_cover, cover);
    } else {
        emu_cover_hide(&s_cover);
    }
}

static void message(const char *text)
{
    s_msg = ui_label(s_root, &sol_font_14, COL_TEXT, text);
    lv_obj_set_width(s_msg, OS_ROOT_W - 32);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_msg, LV_ALIGN_CENTER, 0, -8);
}

static void show_picker(void)
{
    clear_picker_ui();
    /* Park Wi-Fi/BLE/mesh before the SD ROM scan so DMA buffers fit under keep-all DRAM pressure. */
    os_background_pause();

    bsp_sd_info_t in;
    bsp_sd_get_info(&in);
    if (in.state != BSP_SD_MOUNTED) {
        message("No microSD card.\nInsert one with a .sfc/.smc file in /roms.");
        return;
    }
    rom_browser_scan(&s_browser);
    ESP_LOGI(TAG, "picker %d entries in %s", s_browser.count, s_browser.cwd);
    if (!s_browser.count) {
        message("No ROM found.\nCopy a .sfc or .smc file to /roms on the card.");
        return;
    }

    s_path_lbl = ui_label(s_root, &sol_mono_12, COL_DIM, "");
    lv_label_set_text_fmt(s_path_lbl, "roms%s", rom_browser_rel_cwd(&s_browser));
    lv_obj_set_width(s_path_lbl, OS_ROOT_W - 12);
    lv_label_set_long_mode(s_path_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_path_lbl, LV_ALIGN_TOP_LEFT, 6, 2);

    const int path_h = 18;
    const int cover_w = 110;
    const int list_w = OS_ROOT_W - cover_w - 8;
    s_list = ui_list_create_at(s_root, 0, path_h, list_w, OS_ROOT_H - UI_HINT_H - path_h,
                               rom_row, NULL);
    ui_list_set_count(s_list, s_browser.count);
    if (s_browser.focus >= 0) {
        ui_list_select(s_list, s_browser.focus);
    }
    emu_cover_attach(&s_cover, s_root, list_w + 2, path_h + 2, cover_w, cover_w);
    s_cover_sel = -1;
    refresh_cover();
    s_hint = ui_hint(s_root,
                     rom_browser_at_root(&s_browser)
                         ? LV_SYMBOL_UP LV_SYMBOL_DOWN " choose   SELECT play   CANCEL exit"
                         : LV_SYMBOL_UP LV_SYMBOL_DOWN " choose   SELECT open   CANCEL back");
}

static void start(const char *path)
{
#ifdef SOLANA_OS_EMULATOR
    os_toast("SNES runs on the badge, not the web emulator");
    return;
#else
    clear_picker_ui();
    rom_browser_remember(&s_browser, path);
    message("Loading…");
    lv_refr_now(NULL);
    play_video(true);

    s_quit = false;
    s_back_to_list = false;
    strlcpy(s_play_path, path, sizeof(s_play_path));
    ESP_LOGI(TAG, "start %s", s_play_path);
    // Park Wi-Fi before the emu task exists. After Game Boy, internal heap is
    // ~28 KB free and fragmented; a 16 KB SRAM stack then fails xTaskCreate.
    os_background_pause();
    s_done = xSemaphoreCreateBinary();
    if (!s_done || xTaskCreateWithCaps(emu_task, "snesemu", TASK_STACK, s_play_path,
                                       TASK_PRIO, &s_task,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "xTaskCreate snesemu failed (done %p SRAM %u largest %u)",
                 s_done, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        os_toast("Can't start the emulator task");
        if (s_done) {
            vSemaphoreDelete(s_done);
            s_done = NULL;
        }
        s_task = NULL;
        os_background_unpause();
        play_video(false);
        lv_obj_clean(s_root);
        picker_forget_ui();
        show_picker();
        return;
    }
    os_toast("SELECT+A/B = state  START+LEFT/RIGHT = slot");
#endif
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_task = NULL;
    s_done = NULL;
    s_quit = false;
    s_back_to_list = false;
    s_path_lbl = NULL;
    rom_browser_init(&s_browser, ROMS_DIR, "snesemu", is_rom);
    show_picker();
}

static void leave(void)
{
    s_back_to_list = false;
    if (s_task) {
        s_quit = true;
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(8000)) != pdTRUE) {
            ESP_LOGW(TAG, "emulator task did not stop; leaking it");
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    snes_core_halt();
    os_background_unpause();
    play_video(false);
    s_root = NULL;
}

static bool key(os_key_t k, bool repeat)
{
    if (s_task) {
        return true;
    }
    if (!s_list) {
        return false;
    }
    if (k == OS_KEY_SELECT && !repeat) {
        int i = ui_list_selected(s_list);
        if (i < 0) {
            return true;
        }
        if (rom_browser_enter_dir(&s_browser, i)) {
            show_picker();
            return true;
        }
        const char *path = rom_browser_rom_path(&s_browser, i);
        if (path) {
            start(path);
        }
        return true;
    }
    if (k == OS_KEY_BACK && !repeat) {
        if (rom_browser_up(&s_browser)) {
            show_picker();
            return true;
        }
        return false;
    }
    bool used = ui_list_key(s_list, k, repeat);
    if (used) {
        refresh_cover();
    }
    return used;
}

const os_app_t app_snesemu = {
    .id = "snesemu",
    .name = "Super Nintendo",
    .symbol = LV_SYMBOL_PLAY,
    .accent = COL_GREEN,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = key,
};
