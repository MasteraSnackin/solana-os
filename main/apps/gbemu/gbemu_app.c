// Game Boy / Game Boy Color: plays a .gb / .gbc ROM from microSD (/sdcard/roms).
//
// The CPU/PPU core is Walnut-CGB (walnut_cgb.h, MIT) — Peanut-GB with full CGB
// support. walnut_cgb_cpu.c builds the interpreter at -O3 with hot paths in
// IRAM (__gb_step_cpu_x, read/write, draw_line). We call gb_run_frame()
// (8-bit Peanut dispatch), not dual-fetch.
// No ROM ships with the firmware: copy a legally owned dump onto the card.
//
// Threads: OS callbacks run on the OS task (LVGL locked). Emulation runs in
// its own FreeRTOS task at priority 4 (same as the blit helper; OS is prio 5
// so HOME still preempts). Late frames do not yield. A prio-4 blit helper sends
// packed 320x240 frames to the ILI9341; Peanut-GB only copies, it does not
// wait on SPI. Background radios and services (Wi-Fi, ESP-NOW mesh, cloud,
// game tick, Lua host, BLE) pause for the ROM and restore on the list, HOME,
// or exit — same as GBA.
//
// Screen: 160x144 stretched nearest-neighbour to the full 320x240 ILI9341
// (fills the panel, including over the status bar). LVGL's refresh timer is
// paused while a ROM runs. Status-bar objects still tick every 5 s but are
// not flushed (SPI2 is the SD card; a flush also punched the bar through
// the stretch). Every emulated frame is drawn (Peanut-GB frame_skip off).
//
// Button chords (6 front keys + BOOT on the back; calibrated os_key map):
//   d-pad                 GB d-pad
//   SELECT                A
//   CANCEL                B
//   UP+DOWN               START (latched; d-pad swallowed until both release)
//   SELECT+CANCEL         START (second mapping; does not steal HOME)
//   LEFT+RIGHT            SELECT (GB)
//   SELECT+START          exit to ROM list  (badge SELECT + UP+DOWN)
//   SELECT+A              save state to current slot (.ssN on SD)
//   SELECT+B              load state from current slot
//   START+LEFT / RIGHT    previous / next save-state slot (0–9)
//   BOOT (HOME)           OS exit; cart RAM is saved
//   console `key start` injects GB START for 350 ms
// Battery SRAM still auto-writes to <rom>.sav when dirty and on quit.
// Save states are <rom>.ss0 … <rom>.ss9 next to the ROM.

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"
#include "bsp.h"
#include "core/os.h"
#include "core/os_mem.h"
#include "core/ui.h"
#include "apps/emu_cover.h"
#include "apps/emu_ips.h"
#include "apps/emu_pad.h"
#include "apps/emu_state.h"
#include "apps/emu_thumb.h"
#include "apps/rom_browser.h"

#define ENABLE_SOUND                 0
#define ENABLE_LCD                   1
#define WALNUT_GB_IS_LITTLE_ENDIAN   1
#define WALNUT_FULL_GBC_SUPPORT      1
#define WALNUT_GB_12_COLOUR          1
#define WALNUT_GB_HEADER_ONLY
#include "walnut_cgb.h"

static const char *TAG = "gbemu";

#define SCALE_W         BOARD_LCD_H_RES
#define SCALE_H         BOARD_LCD_V_RES
#define FRAME_US        16743
#define SAVE_EVERY_US   (60 * 1000000LL)
#define SAVE_IDLE_US    (1 * 1000000LL)
#define ROM_MAX         (4u << 20)
#define PATH_MAX_LEN    200
/* emu_t holds struct gb_s (~50 KB with CGB WRAM/VRAM) — keep SRAM free. */
#define SRAM_KEEP       (64 * 1024)
#define CHORD_MS        250
#define ROMS_DIR        BSP_SD_MOUNT "/roms"
#define TASK_PRIO       4   /* same as blit; OS is prio 5 so HOME preempts */
#define TASK_STACK      8192  /* words; stack in PSRAM like GBA/SNES */
#define BLIT_TASK_STACK 3072
#define BLIT_TASK_PRIO  4
#define GB_BLIT_BUFS    3
#define GB_BLIT_X       0
#define GB_BLIT_Y       0
#define GB_FB_BYTES     ((size_t)SCALE_W * (size_t)SCALE_H * sizeof(uint16_t))

static const uint32_t PALETTE_HEX[4] = {0xE0F8D0, 0x88C070, 0x346856, 0x081820};

typedef struct {
    struct gb_s gb;
    uint8_t *rom;
    size_t rom_size;
    uint8_t *ram;
    size_t ram_size;
    bool ram_dirty;
    int64_t ram_touch_us;
    uint16_t pal[4];
    uint16_t *fb;
    bool drawn;
    char rom_path[PATH_MAX_LEN];
    char sav_path[PATH_MAX_LEN];
} emu_t;

static emu_t *s_emu;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;
static volatile bool s_quit;
static volatile bool s_back_to_list;
static int64_t s_exit_since, s_state_since;
static bool s_state_armed = true;
static bool s_slot_armed = true;
static int s_state_slot;
static lv_obj_t *s_root, *s_msg, *s_hint, *s_path_lbl;
static emu_cover_t s_cover;
static int s_cover_sel = -1;
static uint16_t *s_blit_fb[GB_BLIT_BUFS];
static TaskHandle_t s_blit_task;
static SemaphoreHandle_t s_blit_kick;
static SemaphoreHandle_t s_blit_done;
static portMUX_TYPE s_blit_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int s_blit_pending = -1;
static volatile int s_blit_sending = -1;
static volatile int s_draw;
static volatile bool s_blit_quit;
static ui_list_t *s_list;
static EXT_RAM_BSS_ATTR rom_browser_t s_browser;
static emu_pad_t s_pad;

static IRAM_ATTR uint8_t rom_read(struct gb_s *gb, const uint_fast32_t addr)
{
    emu_t *e = gb->direct.priv;
    return addr < e->rom_size ? e->rom[addr] : 0xFF;
}

static IRAM_ATTR uint16_t rom_read16(struct gb_s *gb, const uint_fast32_t addr)
{
    emu_t *e = gb->direct.priv;
    if (addr + 1 >= e->rom_size) {
        return 0xFFFF;
    }
    const uint8_t *p = e->rom + addr;
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static IRAM_ATTR uint32_t rom_read32(struct gb_s *gb, const uint_fast32_t addr)
{
    emu_t *e = gb->direct.priv;
    if (addr + 3 >= e->rom_size) {
        return 0xFFFFFFFF;
    }
    const uint8_t *p = e->rom + addr;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static IRAM_ATTR uint8_t ram_read(struct gb_s *gb, const uint_fast32_t addr)
{
    emu_t *e = gb->direct.priv;
    return addr < e->ram_size ? e->ram[addr] : 0xFF;
}

static IRAM_ATTR void ram_write(struct gb_s *gb, const uint_fast32_t addr, const uint8_t val)
{
    emu_t *e = gb->direct.priv;
    if (addr < e->ram_size && e->ram[addr] != val) {
        e->ram[addr] = val;
        e->ram_dirty = true;
        e->ram_touch_us = esp_timer_get_time();
    }
}

static void gb_err(struct gb_s *gb, const enum gb_error_e err, const uint16_t addr)
{
    (void)gb;
    ESP_LOGE(TAG, "emulation error %d at 0x%04X", (int)err, addr);
    os_toast("Game Boy error %d at %04X", (int)err, addr);
    s_quit = true;
}

// Line y of 144 into the 320x240 back buffer. Width is 2x. Height is 5 dest
// rows from 3 src (2, 2, then 1) so 144 fills 240. Stretch fills the panel.
// CGB: pixels are indices into gb->cgb.fixPalette (RGB565). DMG: shade in
// low 2 bits (12-colour layer bits ignored — we keep the 4-shade DMG look).
static IRAM_ATTR void draw_line(struct gb_s *gb, const uint8_t *px, const uint_fast8_t y)
{
    emu_t *e = gb->direct.priv;
    int g = y / 3;
    int r = y - g * 3;
    int row = g * 5 + (r == 2 ? 4 : r * 2);
    uint16_t *dst = e->fb + row * SCALE_W;
    /* Write the duplicated stretch row in the same pass (avoids a second
     * PSRAM walk via memcpy for 2 of every 3 source lines). */
    uint16_t *dst2 = (r != 2) ? e->fb + (row + 1) * SCALE_W : NULL;
#if WALNUT_FULL_GBC_SUPPORT
    if (gb->cgb.cgbMode) {
        const uint16_t *fp = gb->cgb.fixPalette;
        for (int x = 0; x < LCD_WIDTH; x += 2) {
            uint16_t a = fp[px[x]], b = fp[px[x + 1]];
            dst[0] = a;
            dst[1] = a;
            dst[2] = b;
            dst[3] = b;
            dst += 4;
            if (dst2) {
                dst2[0] = a;
                dst2[1] = a;
                dst2[2] = b;
                dst2[3] = b;
                dst2 += 4;
            }
        }
    } else
#endif
    {
        for (int x = 0; x < LCD_WIDTH; x += 2) {
            uint16_t a = e->pal[px[x] & 3], b = e->pal[px[x + 1] & 3];
            dst[0] = a;
            dst[1] = a;
            dst[2] = b;
            dst[3] = b;
            dst += 4;
            if (dst2) {
                dst2[0] = a;
                dst2[1] = a;
                dst2[2] = b;
                dst2[3] = b;
                dst2 += 4;
            }
        }
    }
    if (y == LCD_HEIGHT - 1) {
        e->drawn = true;
    }
}

static bool load_file(const char *path, uint8_t **out, size_t *size, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    bool ok = n > 0 && (size_t)n <= max;
    uint8_t *buf = ok ? heap_caps_malloc((size_t)n, os_mem_bulk_caps()) : NULL;
    ok = buf && fread(buf, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) {
        heap_caps_free(buf);
        return false;
    }
    *out = buf;
    *size = (size_t)n;
    return true;
}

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

static void save_ram(emu_t *e, bool toast)
{
    if (!e->ram_size || !e->ram_dirty) {
        return;
    }
    FILE *f = fopen(e->sav_path, "wb");
    if (f && fwrite(e->ram, 1, e->ram_size, f) == e->ram_size) {
        e->ram_dirty = false;
        ESP_LOGI(TAG, "saved %u B to %s", (unsigned)e->ram_size, e->sav_path);
        if (toast) {
            os_toast("Saved");
        }
    } else {
        ESP_LOGW(TAG, "save to %s failed", e->sav_path);
        if (toast) {
            os_toast("Save failed");
        }
    }
    if (f) {
        fclose(f);
    }
}

static void gb_rebind(emu_t *e)
{
    e->gb.gb_rom_read = rom_read;
    e->gb.gb_rom_read_16bit = rom_read16;
    e->gb.gb_rom_read_32bit = rom_read32;
    e->gb.gb_cart_ram_read = ram_read;
    e->gb.gb_cart_ram_write = ram_write;
    e->gb.gb_error = gb_err;
    e->gb.gb_serial_tx = NULL;
    e->gb.gb_serial_rx = NULL;
    e->gb.gb_bootrom_read = NULL;
    e->gb.display.lcd_draw_line = draw_line;
    e->gb.direct.priv = e;
}

static bool state_save(emu_t *e, int slot)
{
    char path[PATH_MAX_LEN];
    emu_state_path(path, sizeof(path), e->rom_path, slot);
    /* struct gb_s is ~50 KB — never put it on the GB task stack. */
    struct gb_s *snap = heap_caps_malloc(sizeof(*snap), os_mem_bulk_caps());
    if (!snap) {
        return false;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        heap_caps_free(snap);
        return false;
    }
    *snap = e->gb;
    snap->gb_rom_read = NULL;
    snap->gb_rom_read_16bit = NULL;
    snap->gb_rom_read_32bit = NULL;
    snap->gb_cart_ram_read = NULL;
    snap->gb_cart_ram_write = NULL;
    snap->gb_error = NULL;
    snap->gb_serial_tx = NULL;
    snap->gb_serial_rx = NULL;
    snap->gb_bootrom_read = NULL;
    snap->display.lcd_draw_line = NULL;
    snap->direct.priv = NULL;

    uint32_t ver = EMU_STATE_VERSION;
    uint32_t gb_sz = (uint32_t)sizeof(struct gb_s);
    uint32_t ram_sz = (uint32_t)e->ram_size;
    bool ok = fwrite(EMU_STATE_MAGIC, 1, 4, f) == 4 &&
              fwrite(&ver, 1, 4, f) == 4 &&
              fwrite(&gb_sz, 1, 4, f) == 4 &&
              fwrite(&ram_sz, 1, 4, f) == 4 &&
              fwrite(snap, 1, sizeof(*snap), f) == sizeof(*snap) &&
              (ram_sz == 0 || (e->ram && fwrite(e->ram, 1, ram_sz, f) == ram_sz));
    fclose(f);
    heap_caps_free(snap);
    if (ok) {
        ESP_LOGI(TAG, "state saved slot %d %s (%u+%u)", slot, path,
                 (unsigned)sizeof(struct gb_s), (unsigned)ram_sz);
        if (e->fb) {
            (void)emu_thumb_save(e->rom_path, slot, e->fb, SCALE_W, SCALE_H, SCALE_W);
        }
    } else {
        remove(path);
        emu_thumb_remove(e->rom_path, slot);
    }
    return ok;
}

static bool state_load(emu_t *e, int slot)
{
    char path[PATH_MAX_LEN];
    emu_state_path(path, sizeof(path), e->rom_path, slot);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    struct gb_s *snap = heap_caps_malloc(sizeof(*snap), os_mem_bulk_caps());
    if (!snap) {
        fclose(f);
        return false;
    }
    char magic[4];
    uint32_t ver = 0, gb_sz = 0, ram_sz = 0;
    bool ok = fread(magic, 1, 4, f) == 4 &&
              memcmp(magic, EMU_STATE_MAGIC, 4) == 0 &&
              fread(&ver, 1, 4, f) == 4 && ver == EMU_STATE_VERSION &&
              fread(&gb_sz, 1, 4, f) == 4 && gb_sz == (uint32_t)sizeof(struct gb_s) &&
              fread(&ram_sz, 1, 4, f) == 4 && ram_sz == (uint32_t)e->ram_size &&
              fread(snap, 1, sizeof(*snap), f) == sizeof(*snap) &&
              (ram_sz == 0 || (e->ram && fread(e->ram, 1, ram_sz, f) == ram_sz));
    fclose(f);
    if (!ok) {
        heap_caps_free(snap);
        ESP_LOGW(TAG, "state load rejected %s", path);
        return false;
    }
    e->gb = *snap;
    heap_caps_free(snap);
    gb_rebind(e);
    e->ram_dirty = false;
    e->drawn = false;
    ESP_LOGI(TAG, "state loaded slot %d %s", slot, path);
    return true;
}

static uint8_t joypad(void)
{
    uint32_t held = emu_pad_joy(&s_pad);
    emu_pad_log(&s_pad, held, TAG);
    return (uint8_t)~held;
}

static void toast_slot(emu_t *e)
{
    char msg[28];
    bool used = emu_state_exists(e->rom_path, s_state_slot);
    snprintf(msg, sizeof(msg), "Slot %d%s", s_state_slot, used ? "" : " (empty)");
    os_toast(msg);
    if (used) {
        (void)emu_thumb_show_lcd(e->rom_path, s_state_slot);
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

static void chords(emu_t *e, int64_t now)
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
            toast_slot(e);
            s_slot_armed = false;
        }
    } else {
        s_slot_armed = true;
    }

    if (s_pad.save_chord || s_pad.load_chord) {
        if (s_state_armed && (!s_state_since || now - s_state_since >= CHORD_MS * 1000LL)) {
            if (s_pad.save_chord) {
                toast_state(true, state_save(e, s_state_slot));
            } else {
                toast_state(false, state_load(e, s_state_slot));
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
            if (i < 0 || i == s_draw) {
                portEXIT_CRITICAL(&s_blit_mux);
                break;
            }
            s_blit_pending = -1;
            s_blit_sending = i;
            portEXIT_CRITICAL(&s_blit_mux);
            (void)bsp_lcd_blit_rgb565(GB_BLIT_X, GB_BLIT_Y, SCALE_W, SCALE_H,
                                      s_blit_fb[i], SCALE_W);
            portENTER_CRITICAL(&s_blit_mux);
            s_blit_sending = -1;
            portEXIT_CRITICAL(&s_blit_mux);
        }
    }
    if (s_blit_done) {
        xSemaphoreGive(s_blit_done);
    }
    vTaskDelete(NULL);
}

static bool present(emu_t *e)
{
    if (s_quit || !e || !e->fb) {
        return false;
    }
    if (!s_blit_fb[0] || !s_blit_kick) {
        return bsp_lcd_blit_rgb565(GB_BLIT_X, GB_BLIT_Y, SCALE_W, SCALE_H,
                                   e->fb, SCALE_W) == ESP_OK;
    }

    portENTER_CRITICAL(&s_blit_mux);
    int i = s_draw;
    s_blit_pending = i;
    int next = i;
    for (int n = 0; n < GB_BLIT_BUFS; n++) {
        if (n != i && n != s_blit_sending) {
            next = n;
            break;
        }
    }
    s_draw = next;
    e->fb = s_blit_fb[next];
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
    for (int i = 0; i < GB_BLIT_BUFS; i++) {
        heap_caps_free(s_blit_fb[i]);
        s_blit_fb[i] = NULL;
    }
    s_blit_pending = s_blit_sending = -1;
    s_draw = 0;
}

static bool blit_start(void)
{
    blit_stop();
    for (int i = 0; i < GB_BLIT_BUFS; i++) {
        s_blit_fb[i] = heap_caps_malloc(GB_FB_BYTES, os_mem_bulk_caps());
    }
    s_blit_kick = xSemaphoreCreateBinary();
    s_blit_done = xSemaphoreCreateBinary();
    s_blit_quit = false;
    s_blit_pending = s_blit_sending = -1;
    s_draw = 0;
    if (!s_blit_fb[0] || !s_blit_fb[1] || !s_blit_fb[2] || !s_blit_kick || !s_blit_done ||
        xTaskCreate(blit_task, "gbblit", BLIT_TASK_STACK, NULL,
                    BLIT_TASK_PRIO, &s_blit_task) != pdPASS) {
        ESP_LOGW(TAG, "async blit unavailable; SPI waits on the emu task");
        blit_stop();
        return false;
    }
    return true;
}

static bool gb_direct_shot(void)
{
    uint16_t *fb = NULL;
    portENTER_CRITICAL(&s_blit_mux);
    int i = s_blit_pending;
    if (i < 0) {
        i = s_blit_sending;
    }
    if (i < 0) {
        i = s_draw;
    }
    if (i >= 0 && i < GB_BLIT_BUFS && s_blit_fb[i]) {
        fb = s_blit_fb[i];
    } else if (s_emu && s_emu->fb) {
        fb = s_emu->fb;
    }
    portEXIT_CRITICAL(&s_blit_mux);

    esp_log_level_set("*", ESP_LOG_NONE);
    printf("\nSHOT-BEGIN %d %d\n", BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    static uint16_t row[BOARD_LCD_H_RES];
    static unsigned char b64[BOARD_LCD_H_RES * 2 * 4 / 3 + 8];
    for (int y = 0; y < BOARD_LCD_V_RES; y++) {
        if (fb) {
            memcpy(row, fb + y * SCALE_W, SCALE_W * sizeof(uint16_t));
        } else {
            memset(row, 0, sizeof(row));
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
    return true;
}

static void play_video(bool on)
{
    if (on) {
        lv_obj_set_style_bg_color(s_root, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
        lv_obj_set_hidden(s_root, false);
        lv_refr_now(NULL);
        lv_obj_set_hidden(s_root, true);
        os_set_direct_shot(gb_direct_shot);
        bsp_display_pause_lvgl(true);
        blit_start();
    } else {
        os_set_direct_shot(NULL);
        blit_stop();
        bsp_display_pause_lvgl(false);
        if (s_root) {
            lv_obj_set_hidden(s_root, false);
        }
    }
}

static void free_emu(emu_t *e)
{
    if (!e) {
        return;
    }
    heap_caps_free(e->rom);
    heap_caps_free(e->ram);
    if (e->fb && e->fb != s_blit_fb[0] && e->fb != s_blit_fb[1] &&
            e->fb != s_blit_fb[2]) {
        heap_caps_free(e->fb);
    }
    e->fb = NULL;
    heap_caps_free(e);
}

static void show_picker(void);
static void picker_forget_ui(void);

static void back_to_list(void *arg)
{
    (void)arg;
    if (s_task) {
        s_quit = true;
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(3000)) != pdTRUE) {
            ESP_LOGW(TAG, "emulator task did not stop; leaking it");
            s_emu = NULL;
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    free_emu(s_emu);
    s_emu = NULL;
    s_back_to_list = false;
    os_background_unpause();
    play_video(false);
    if (s_root) {
        lv_obj_clean(s_root);
        picker_forget_ui();
        show_picker();
    }
}

static void emu_task(void *arg)
{
    (void)arg;
    emu_t *e = s_emu;
    if (!load_file(e->rom_path, &e->rom, &e->rom_size, ROM_MAX)) {
        os_toast("Can't read that ROM (max 4 MB)");
        goto out;
    }
    {
        const char *ips_err = NULL;
        emu_ips_status_t ips = emu_ips_apply_sibling(e->rom_path, e->rom, e->rom_size, &ips_err);
        if (ips == EMU_IPS_OK) {
            os_toast("IPS applied");
        } else if (ips == EMU_IPS_BAD) {
            os_toast(ips_err && ips_err[0] ? ips_err : "IPS bad");
        }
    }
    enum gb_init_error_e ie = gb_init(&e->gb, rom_read, rom_read16, rom_read32,
                                      ram_read, ram_write, gb_err, e);
    if (ie != GB_INIT_NO_ERROR) {
        os_toast(ie == GB_INIT_CARTRIDGE_UNSUPPORTED ? "Cartridge type not supported"
                                                    : "ROM header checksum is wrong");
        goto out;
    }
    size_t want = 0;
    gb_get_save_size_s(&e->gb, &want);
    if (want) {
        uint8_t *sav = NULL;
        size_t got = 0;
        if (load_file(e->sav_path, &sav, &got, want) && got == want) {
            e->ram = sav;
        } else {
            heap_caps_free(sav);
            e->ram = heap_caps_calloc(1, want, os_mem_bulk_caps());
        }
        if (!e->ram) {
            os_toast("Out of memory for save RAM");
            goto out;
        }
        e->ram_size = want;
    }
    gb_init_lcd(&e->gb, draw_line);
    // Draw every emulated frame. Skip 1-of-2 was ~30 shown / 60 emu after
    // the 320x240 stretch. false presents each one (Peanut-GB default).
    e->gb.direct.frame_skip = false;
    s_exit_since = s_state_since = 0;
    s_state_armed = true;
    s_slot_armed = true;
    s_state_slot = 0;
    emu_pad_reset(&s_pad);
    char title[17];
    ESP_LOGI(TAG, "%s: %u KB ROM, %u B cart RAM, cgb=%u emu_t %u B",
             gb_get_rom_name(&e->gb, title),
             (unsigned)(e->rom_size >> 10), (unsigned)e->ram_size,
#if WALNUT_FULL_GBC_SUPPORT
             (unsigned)e->gb.cgb.cgbMode,
#else
             0u,
#endif
             (unsigned)sizeof(*e));
    os_background_pause();

    int64_t next = esp_timer_get_time(), last_save = next, stat_t = next, last_idle = next;
    int frames = 0, shown = 0, late = 0;
    while (!s_quit) {
        int64_t now = esp_timer_get_time();
        emu_pad_sample(&s_pad);
        chords(e, now);
        if (s_quit) {
            break;
        }
        e->gb.direct.joypad = joypad();
        gb_run_frame(&e->gb);
        if (e->drawn) {
            e->drawn = false;
            shown += present(e);
        }
        now = esp_timer_get_time();
        next += FRAME_US;
        // IDLE pets the task WDT. Late frames skip yield so emu keeps the core;
        // one tick every ~1 s is enough. Ahead-of-time still sleeps.
        // OS runs at prio 5 so HOME still preempts this prio-4 emu task.
        if (now - last_idle >= 1000000) {
            vTaskDelay(1);
            last_idle = now;
        } else if (next - now >= 10000) {
            vTaskDelay(pdMS_TO_TICKS((next - now) / 1000));
        } else if (now - next > 100000) {
            next = now;
            late++;
        }
        frames++;
        if (now - stat_t >= 5000000) {
            double s = (now - stat_t) / 1e6;
            ESP_LOGI(TAG, "%.1f emulated fps (target 59.7), %.1f shown (skip 0), %d resyncs",
                     frames / s, shown / s, late);
            stat_t = now;
            frames = shown = late = 0;
        }
        if (e->ram_dirty && e->ram_touch_us && now - e->ram_touch_us >= SAVE_IDLE_US) {
            save_ram(e, false);
            last_save = now;
        } else if (e->ram_dirty && now - last_save >= SAVE_EVERY_US) {
            save_ram(e, false);
            last_save = now;
        }
    }
    save_ram(e, false);
out:
    xSemaphoreGive(s_done);
    if (s_back_to_list) {
        os_post(back_to_list, NULL);
    }
    vTaskDeleteWithCaps(NULL);
}

static bool is_rom(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".gb") || !strcasecmp(dot, ".gbc"));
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
        message("No microSD card.\nInsert one with a .gb file in /roms.");
        return;
    }
    rom_browser_scan(&s_browser);
    ESP_LOGI(TAG, "picker %d entries in %s", s_browser.count, s_browser.cwd);
    if (!s_browser.count) {
        message("No ROM found.\nCopy a .gb or .gbc file to /roms on the card.");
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
    /* struct gb_s with CGB WRAM/VRAM is ~50 KB — always put emu_t in PSRAM. */
    emu_t *e = heap_caps_calloc(1, sizeof(*e), os_mem_bulk_caps());
    if (!e) {
        os_toast("Out of memory");
        return;
    }
    (void)SRAM_KEEP;
    strlcpy(e->rom_path, path, sizeof(e->rom_path));
    sav_from_rom(e->sav_path, sizeof(e->sav_path), path);
    for (int i = 0; i < 4; i++) {
        e->pal[i] = lv_color_to_u16(lv_color_hex(PALETTE_HEX[i]));
    }

    clear_picker_ui();
    rom_browser_remember(&s_browser, path);
    play_video(true);
    if (s_blit_fb[0]) {
        e->fb = s_blit_fb[0];
        s_draw = 0;
    } else {
        e->fb = heap_caps_calloc(SCALE_W * SCALE_H, sizeof(uint16_t), os_mem_bulk_caps());
        if (!e->fb) {
            free_emu(e);
            play_video(false);
            os_toast("Out of memory");
            lv_obj_clean(s_root);
            picker_forget_ui();
            show_picker();
            return;
        }
    }
    for (int i = 0; i < SCALE_W * SCALE_H; i++) {
        e->fb[i] = e->pal[0];
    }

    s_emu = e;
    s_quit = false;
    s_back_to_list = false;
    /* Park radios before the emu task exists so a PSRAM-backed stack create
     * still succeeds under keep-all DRAM pressure (same pattern as GBA/SNES). */
    os_background_pause();
    s_done = xSemaphoreCreateBinary();
    if (!s_done || xTaskCreateWithCaps(emu_task, "gbemu", TASK_STACK, NULL, TASK_PRIO, &s_task,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "xTaskCreate gbemu failed (done %p SRAM %u largest %u)",
                 (void *)s_done, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        os_toast("Can't start the emulator task");
        if (s_done) {
            vSemaphoreDelete(s_done);
            s_done = NULL;
        }
        free_emu(e);
        s_emu = NULL;
        s_task = NULL;
        os_background_unpause();
        play_video(false);
        lv_obj_clean(s_root);
        picker_forget_ui();
        show_picker();
        return;
    }
    os_toast("SELECT+A/B = state  START+LEFT/RIGHT = slot");
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_task = NULL;
    s_emu = NULL;
    s_done = NULL;
    s_quit = false;
    s_back_to_list = false;
    s_path_lbl = NULL;
    rom_browser_init(&s_browser, ROMS_DIR, "gbemu", is_rom);
    show_picker();
}

static void leave(void)
{
    s_back_to_list = false;
    if (s_task) {
        s_quit = true;
        if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(3000)) != pdTRUE) {
            ESP_LOGW(TAG, "emulator task did not stop; leaking it");
            s_emu = NULL;
        }
        s_task = NULL;
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    free_emu(s_emu);
    s_emu = NULL;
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

const os_app_t app_gbemu = {
    .id = "gbemu",
    .name = "Game Boy",
    .symbol = LV_SYMBOL_PLAY,
    .accent = COL_GREEN,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = key,
};
