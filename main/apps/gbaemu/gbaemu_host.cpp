// Solana gbaemu host: Retro-Go gbsp (gpSP) core, interpreter path on ESP32-C5.
// Keeps the same C API as the prior 44VBA host so gbaemu_app.c stays unchanged.

#include "gbaemu_host.h"

#ifndef SOLANA_OS_EMULATOR

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
extern "C" {
#include "core/os.h"
}
#include "gpsp_esp.h"

extern "C" {
extern uint32_t skip_next_frame;
extern uint8_t gamepak_backup[1024 * 128];
extern uint16_t io_registers[512];
}

enum { REG_DISPCNT = 0x00 };

static const char *TAG = "gbaemu";

static bool s_booted;
static bool s_inited;
static char s_title[13];
static char s_sav[200];
static uint8_t *s_save_snap;
static uint8_t *s_fb;
static int s_frameskip = 2;
static size_t s_save_len;

static void log_heap(const char *when)
{
    ESP_LOGI(TAG, "%s: SRAM %u free, PSRAM %u free, largest PSRAM block %u",
             when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

static void read_title_from_rom(const char *path)
{
    s_title[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        return;
    }
    if (fseek(f, 0xA0, SEEK_SET) == 0 && fread(s_title, 1, 12, f) == 12) {
        s_title[12] = 0;
        for (int i = 11; i >= 0 && s_title[i] == ' '; i--) {
            s_title[i] = 0;
        }
    }
    fclose(f);
}

extern "C" bool gba_core_boot(const char *rom_path, const char *sav_path)
{
    gba_core_halt();
    log_heap("GBA boot");

    s_frameskip = 2;
    skip_next_frame = 0;
    s_save_len = sizeof(gamepak_backup);

    if (!s_fb) {
        s_fb = (uint8_t *)heap_caps_aligned_alloc(
            64, GBA_WIDTH * (GBA_HEIGHT + 1) * sizeof(uint16_t),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_fb) {
            s_fb = (uint8_t *)heap_caps_aligned_alloc(
                64, GBA_WIDTH * (GBA_HEIGHT + 1) * sizeof(uint16_t),
                MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
    }
    if (!s_fb) {
        os_toast("Out of memory for GBA");
        return false;
    }
    memset(s_fb, 0, GBA_WIDTH * (GBA_HEIGHT + 1) * sizeof(uint16_t));
    gpsp_set_framebuffer((uint16_t *)s_fb);

    if (!s_inited) {
        if (!gpsp_init()) {
            /* init_gamepak_buffer may have taken PSRAM before a later step failed. */
            os_toast("GBA init failed");
            gpsp_deinit();
            heap_caps_free(s_fb);
            s_fb = NULL;
            gpsp_set_framebuffer(NULL);
            return false;
        }
        s_inited = true;
    }

    log_heap("before ROM load");
    if (gpsp_load_rom(rom_path) != 0) {
        os_toast("Can't load that ROM");
        gba_core_halt();
        return false;
    }

    read_title_from_rom(rom_path);
    strlcpy(s_sav, sav_path ? sav_path : "", sizeof(s_sav));

    if (!s_save_snap) {
        s_save_snap = (uint8_t *)heap_caps_malloc(s_save_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_save_snap) {
        os_toast("Out of memory for save");
        gba_core_halt();
        return false;
    }

    if (s_sav[0]) {
        (void)gpsp_load_save(s_sav);
    }
    memcpy(s_save_snap, gamepak_backup, s_save_len);

    s_booted = true;
    log_heap("GBA ready");
    ESP_LOGI(TAG, "%s: ROM loaded ok (gbsp/gpSP interpreter), skip %d",
             s_title[0] ? s_title : "GBA", s_frameskip);
    return true;
}

extern "C" void gba_core_halt(void)
{
    if (s_booted) {
        gba_core_save(s_sav, false);
    }
    s_booted = false;
    /* gpSP's init_gamepak_buffer() keeps every free 1 MiB PSRAM slab for the
     * cart. Without releasing them, SNES MemoryInit (~6 MiB) fails after any
     * GBA session (Memory/APU init failed). */
    if (s_inited) {
        gpsp_deinit();
        s_inited = false;
    }
    heap_caps_free(s_save_snap);
    s_save_snap = NULL;
    heap_caps_free(s_fb);
    s_fb = NULL;
    gpsp_set_framebuffer(NULL);
    s_title[0] = 0;
    s_sav[0] = 0;
}

extern "C" int gba_core_frame(uint32_t buttons, const uint16_t **fb)
{
    if (!s_booted) {
        return 0;
    }

    s_frameskip = 2;

    int n = 0;
    while (n < 12) {
        gpsp_set_buttons((uint16_t)((buttons | os_pad_injected()) & 0x3FF));
        bool draw = (skip_next_frame == 0);
        uint16_t *pix = gpsp_run_frame();
        n++;
        if (draw) {
            if (fb) {
                *fb = pix;
            }
            skip_next_frame = (uint32_t)s_frameskip;
            return n;
        }
        if (skip_next_frame > 0) {
            skip_next_frame--;
        }
    }
    return 0;
}

extern "C" bool gba_core_save_dirty(void)
{
    return s_booted && s_save_snap &&
           memcmp(s_save_snap, gamepak_backup, s_save_len) != 0;
}

extern "C" void gba_core_save(const char *sav_path, bool force)
{
    const char *path = sav_path && sav_path[0] ? sav_path : s_sav;
    if (!s_booted || !path[0]) {
        return;
    }
    if (!force && !gba_core_save_dirty()) {
        return;
    }
    if (gpsp_write_save(path) == 0) {
        memcpy(s_save_snap, gamepak_backup, s_save_len);
        ESP_LOGI(TAG, "saved %u B to %s", (unsigned)s_save_len, path);
        if (force) {
            os_toast("Saved");
        }
    } else {
        ESP_LOGW(TAG, "save to %s failed", path);
        if (force) {
            os_toast("Save failed");
        }
    }
}

extern "C" bool gba_core_state_save(const char *path)
{
    if (!s_booted || !path || !path[0]) {
        return false;
    }
    size_t need = gpsp_state_size();
    uint8_t *buf = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        buf = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_8BIT);
    }
    if (!buf) {
        ESP_LOGW(TAG, "state save OOM (%u)", (unsigned)need);
        return false;
    }
    gpsp_save_state_buf(buf);
    FILE *f = fopen(path, "wb");
    bool ok = f && fwrite(buf, 1, need, f) == need;
    if (f) {
        fclose(f);
    }
    heap_caps_free(buf);
    if (ok) {
        ESP_LOGI(TAG, "state saved %s (%u)", path, (unsigned)need);
    } else {
        remove(path);
        ESP_LOGW(TAG, "state save failed %s", path);
    }
    return ok;
}

extern "C" bool gba_core_state_load(const char *path)
{
    if (!s_booted || !path || !path[0]) {
        return false;
    }
    size_t need = gpsp_state_size();
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    uint8_t *buf = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        buf = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_8BIT);
    }
    bool ok = buf && fread(buf, 1, need, f) == need && gpsp_load_state_buf(buf);
    fclose(f);
    heap_caps_free(buf);
    if (ok) {
        if (s_save_snap && s_save_len) {
            memcpy(s_save_snap, gamepak_backup, s_save_len);
        }
        ESP_LOGI(TAG, "state loaded %s", path);
    } else {
        ESP_LOGW(TAG, "state load failed %s", path);
    }
    return ok;
}

extern "C" const char *gba_core_title(void)
{
    return s_title;
}

extern "C" uint32_t gba_core_rom_misses(void)
{
    return 0;
}

extern "C" int gba_core_frameskip(void)
{
    return s_frameskip;
}

extern "C" int gba_core_video_mode(void)
{
    return s_booted ? (int)(io_registers[REG_DISPCNT] & 7) : 0;
}

#endif // !SOLANA_OS_EMULATOR
