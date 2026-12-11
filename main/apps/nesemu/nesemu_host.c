// Retro-Go nofrendo glue for Solana OS on ESP32-C5.
// Frame-driven (nes_emulate), APU buffered but unused, 256x224 RGB565.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "core/os.h"
#include "core/os_mem.h"
#include "apps/emu_ips.h"
#include "apps/emu_pad.h"
#include "nesemu_host.h"

#include <nofrendo.h>
#include <nes/nes.h>
#include <nes/input.h>
#include <nes/rom.h>
#include <nes/ppu.h>
#include <nes/state.h>

static const char *TAG = "nesemu";

#ifndef NES_FRAMESKIP
#define NES_FRAMESKIP  0
#endif

/* Non-zero so apu_reset does not divide by zero; audio is discarded. */
#define NES_SAMPLE_RATE  22050

static bool s_booted;
static nes_t *s_nes;
static uint8_t *s_vid;          /* indexed NES_SCREEN_PITCH * NES_SCREEN_HEIGHT */
static uint16_t *s_rgb;         /* 256x224 RGB565 for Solana blit */
static uint16_t *s_pal;         /* 256-entry RGB565 palette */
static char s_title[64];
static char s_sav_path[256];
static int s_frameskip = NES_FRAMESKIP;
static int s_skip_i;
static uint8_t *s_sram_snap;
static size_t s_sram_bytes;
static bool s_save_dirty;

/* Called from vendor rom_loadfile after fread, before iNES parse. */
void nesemu_ips_softpatch(uint8_t *data, size_t size, const char *path)
{
    const char *err = NULL;
    emu_ips_status_t st = emu_ips_apply_sibling(path, data, size, &err);
    if (st == EMU_IPS_OK) {
        os_toast("IPS applied");
        ESP_LOGI(TAG, "IPS applied to %s", path ? path : "?");
    } else if (st == EMU_IPS_BAD) {
        os_toast(err && err[0] ? err : "IPS bad");
        ESP_LOGW(TAG, "IPS failed for %s: %s", path ? path : "?", err ? err : "?");
    }
}

static int joy_to_nes(uint32_t joy)
{
    int b = 0;
    if (joy & EMU_PAD_A) {
        b |= NES_PAD_A;
    }
    if (joy & EMU_PAD_B) {
        b |= NES_PAD_B;
    }
    if (joy & EMU_PAD_START) {
        b |= NES_PAD_START;
    }
    if (joy & EMU_PAD_SELECT) {
        b |= NES_PAD_SELECT;
    }
    if (joy & EMU_PAD_UP) {
        b |= NES_PAD_UP;
    }
    if (joy & EMU_PAD_DOWN) {
        b |= NES_PAD_DOWN;
    }
    if (joy & EMU_PAD_LEFT) {
        b |= NES_PAD_LEFT;
    }
    if (joy & EMU_PAD_RIGHT) {
        b |= NES_PAD_RIGHT;
    }
    return b;
}

static void index_to_rgb(void)
{
    /* Crop 8 lines top/bottom overscan → 224 visible, ignore side overdraw. */
    const int y0 = (NES_SCREEN_HEIGHT - NES_HEIGHT) / 2;
    for (int y = 0; y < NES_HEIGHT; y++) {
        const uint8_t *src = s_vid + (size_t)(y0 + y) * NES_SCREEN_PITCH + NES_SCREEN_OVERDRAW;
        uint16_t *dst = s_rgb + (size_t)y * NES_FB_STRIDE;
        for (int x = 0; x < NES_WIDTH; x++) {
            dst[x] = s_pal[src[x]];
        }
    }
}

static void title_from_path(const char *path)
{
    s_title[0] = 0;
    if (!path) {
        return;
    }
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    strlcpy(s_title, base, sizeof(s_title));
    char *dot = strrchr(s_title, '.');
    if (dot) {
        *dot = 0;
    }
}

static size_t sram_len(void)
{
    rom_t *cart = s_nes ? s_nes->cart : NULL;
    if (!cart || !cart->battery || cart->prg_ram_banks < 1 || !cart->prg_ram) {
        return 0;
    }
    return (size_t)cart->prg_ram_banks * 0x2000u;
}

bool nes_core_boot(const char *rom_path, const char *sav_path)
{
    nes_core_halt();

    s_frameskip = NES_FRAMESKIP;
    s_skip_i = 0;
    s_save_dirty = false;
    if (sav_path) {
        strlcpy(s_sav_path, sav_path, sizeof(s_sav_path));
    } else {
        s_sav_path[0] = 0;
    }
    title_from_path(rom_path);

    s_vid = heap_caps_calloc(1, (size_t)NES_SCREEN_PITCH * NES_SCREEN_HEIGHT,
                             os_mem_bulk_caps());
    s_rgb = heap_caps_calloc(1, (size_t)NES_WIDTH * NES_HEIGHT * sizeof(uint16_t),
                             os_mem_bulk_caps());
    if (!s_vid || !s_rgb) {
        ESP_LOGE(TAG, "vid/rgb alloc failed");
        nes_core_halt();
        return false;
    }

    s_pal = nofrendo_buildpalette(NES_PALETTE_PVM, 16);
    if (!s_pal) {
        ESP_LOGE(TAG, "palette alloc failed");
        nes_core_halt();
        return false;
    }

    s_nes = nes_init(SYS_DETECT, NES_SAMPLE_RATE, false, NULL);
    if (!s_nes) {
        ESP_LOGE(TAG, "nes_init failed");
        nes_core_halt();
        return false;
    }
    nes_setvidbuf(s_vid);
    s_nes->blit_func = NULL;

    int ret = nes_loadfile(rom_path);
    if (ret < 0) {
        ESP_LOGE(TAG, "nes_loadfile %s failed (%d)", rom_path, ret);
        nes_core_halt();
        return false;
    }

    if (s_sav_path[0]) {
        rom_loadsram(s_sav_path);
    }

    s_sram_bytes = sram_len();
    if (s_sram_bytes) {
        s_sram_snap = heap_caps_malloc(s_sram_bytes, os_mem_bulk_caps());
        if (s_sram_snap && s_nes->cart && s_nes->cart->prg_ram) {
            memcpy(s_sram_snap, s_nes->cart->prg_ram, s_sram_bytes);
        }
    }

    /* Warm two frames like Retro-Go host. */
    nes_emulate(false);
    nes_emulate(false);

    s_booted = true;
    ESP_LOGI(TAG, "booted %s (rg-nofrendo, mapper %d, skip %d)",
             s_title[0] ? s_title : rom_path,
             s_nes->cart ? s_nes->cart->mapper_number : -1,
             s_frameskip);
    return true;
}

void nes_core_halt(void)
{
    s_booted = false;
    if (s_nes) {
        nes_shutdown();
        s_nes = NULL;
    }
    heap_caps_free(s_vid);
    heap_caps_free(s_rgb);
    free(s_pal);
    heap_caps_free(s_sram_snap);
    s_vid = NULL;
    s_rgb = NULL;
    s_pal = NULL;
    s_sram_snap = NULL;
    s_sram_bytes = 0;
    s_title[0] = 0;
    s_sav_path[0] = 0;
}

int nes_core_frame(uint32_t joy, const uint16_t **fb)
{
    if (!s_booted || !s_nes) {
        return 0;
    }
    input_update(0, joy_to_nes(joy));

    int n = 0;
    bool drawn = false;
    while (!drawn && n < 8) {
        s_skip_i++;
        bool draw = false;
        if (s_skip_i > s_frameskip) {
            s_skip_i = 0;
            draw = true;
        }
        nes_emulate(draw);
        n++;
        if (draw) {
            index_to_rgb();
            drawn = true;
        }
    }
    if (fb) {
        *fb = drawn ? s_rgb : NULL;
    }
    if (s_sram_bytes && s_sram_snap && s_nes->cart && s_nes->cart->prg_ram) {
        if (memcmp(s_sram_snap, s_nes->cart->prg_ram, s_sram_bytes) != 0) {
            s_save_dirty = true;
        }
    }
    return n;
}

void nes_core_save(const char *sav_path, bool force)
{
    (void)force;
    const char *path = (sav_path && sav_path[0]) ? sav_path : s_sav_path;
    if (!s_booted || !path || !path[0] || !s_sram_bytes) {
        return;
    }
    if (!s_save_dirty && s_sram_snap && s_nes->cart && s_nes->cart->prg_ram &&
        memcmp(s_sram_snap, s_nes->cart->prg_ram, s_sram_bytes) == 0) {
        return;
    }
    rom_savesram(path);
    if (s_sram_snap && s_nes->cart && s_nes->cart->prg_ram) {
        memcpy(s_sram_snap, s_nes->cart->prg_ram, s_sram_bytes);
    }
    s_save_dirty = false;
}

bool nes_core_save_dirty(void)
{
    return s_booted && s_save_dirty;
}

void nes_core_state_set_slot(int slot)
{
    (void)slot; /* Slot is encoded in the .ssN path passed to save/load. */
}

bool nes_core_state_save(const char *path)
{
    if (!s_booted || !s_nes || !path || !path[0]) {
        return false;
    }
    int rc = state_save(path);
    if (rc == 0) {
        size_t n = sram_len();
        if (s_sram_snap && n && s_nes->cart && s_nes->cart->prg_ram) {
            memcpy(s_sram_snap, s_nes->cart->prg_ram, n);
        }
        s_save_dirty = false;
        ESP_LOGI(TAG, "state saved %s", path);
        return true;
    }
    ESP_LOGW(TAG, "state save failed (%d) %s", rc, path);
    return false;
}

bool nes_core_state_load(const char *path)
{
    if (!s_booted || !s_nes || !path || !path[0]) {
        return false;
    }
    int rc = state_load(path);
    if (rc == 0) {
        size_t n = sram_len();
        if (s_sram_snap && n && s_nes->cart && s_nes->cart->prg_ram) {
            memcpy(s_sram_snap, s_nes->cart->prg_ram, n);
        }
        s_save_dirty = false;
        s_skip_i = 0;
        ESP_LOGI(TAG, "state loaded %s", path);
        return true;
    }
    ESP_LOGW(TAG, "state load failed (%d) %s", rc, path);
    return false;
}

const char *nes_core_title(void)
{
    return s_title;
}

int nes_core_frameskip(void)
{
    return s_frameskip;
}
