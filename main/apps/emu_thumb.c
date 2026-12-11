// Save-state thumbnails: capture / show a small RGB565 preview per slot.

#include "emu_thumb.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "bsp.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "apps/emu_state.h"
#include "core/os_mem.h"

static const char *TAG = "emuthumb";

void emu_thumb_path(char *out, size_t n, const char *rom_path, int slot)
{
    char ext[8];
    slot = emu_state_clamp_slot(slot);
    snprintf(ext, sizeof(ext), ".th%d", slot);
    strlcpy(out, rom_path ? rom_path : "", n);
    char *slash = strrchr(out, '/');
    char *dot = strrchr(slash ? slash + 1 : out, '.');
    if (dot) {
        strlcpy(dot, ext, n - (size_t)(dot - out));
    } else if (out[0]) {
        strlcat(out, ext, n);
    }
}

bool emu_thumb_exists(const char *rom_path, int slot)
{
    char path[256];
    struct stat st;
    emu_thumb_path(path, sizeof(path), rom_path, slot);
    return path[0] && stat(path, &st) == 0 && st.st_size > 16;
}

void emu_thumb_remove(const char *rom_path, int slot)
{
    char path[256];
    emu_thumb_path(path, sizeof(path), rom_path, slot);
    if (path[0]) {
        remove(path);
    }
}

bool emu_thumb_save(const char *rom_path, int slot,
                    const uint16_t *src, int src_w, int src_h, int src_stride)
{
    if (!rom_path || !rom_path[0] || !src || src_w < 8 || src_h < 8) {
        return false;
    }
    if (src_stride < src_w) {
        src_stride = src_w;
    }

    const int dw = EMU_THUMB_W;
    const int dh = EMU_THUMB_H;
    size_t pix_bytes = (size_t)dw * (size_t)dh * sizeof(uint16_t);
    uint16_t *dst = heap_caps_malloc(pix_bytes, os_mem_bulk_caps());
    if (!dst) {
        ESP_LOGW(TAG, "thumb OOM");
        return false;
    }

    for (int y = 0; y < dh; y++) {
        int sy = (y * src_h) / dh;
        if (sy >= src_h) {
            sy = src_h - 1;
        }
        for (int x = 0; x < dw; x++) {
            int sx = (x * src_w) / dw;
            if (sx >= src_w) {
                sx = src_w - 1;
            }
            dst[y * dw + x] = src[sy * src_stride + sx];
        }
    }

    char path[256];
    emu_thumb_path(path, sizeof(path), rom_path, slot);
    FILE *f = fopen(path, "wb");
    if (!f) {
        heap_caps_free(dst);
        return false;
    }
    uint32_t ver = EMU_THUMB_VERSION;
    uint16_t wh[2] = { (uint16_t)dw, (uint16_t)dh };
    bool ok = fwrite(EMU_THUMB_MAGIC, 1, 4, f) == 4 &&
              fwrite(&ver, 1, 4, f) == 4 &&
              fwrite(wh, 1, 4, f) == 4 &&
              fwrite(dst, 1, pix_bytes, f) == pix_bytes;
    fclose(f);
    heap_caps_free(dst);
    if (!ok) {
        remove(path);
        ESP_LOGW(TAG, "thumb write failed %s", path);
        return false;
    }
    ESP_LOGI(TAG, "thumb saved %s (%dx%d from %dx%d)", path, dw, dh, src_w, src_h);
    return true;
}

bool emu_thumb_load(const char *rom_path, int slot,
                    uint16_t *out, int *out_w, int *out_h)
{
    if (!rom_path || !out) {
        return false;
    }
    char path[256];
    emu_thumb_path(path, sizeof(path), rom_path, slot);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    char magic[4];
    uint32_t ver = 0;
    uint16_t wh[2] = { 0, 0 };
    bool ok = fread(magic, 1, 4, f) == 4 &&
              memcmp(magic, EMU_THUMB_MAGIC, 4) == 0 &&
              fread(&ver, 1, 4, f) == 4 && ver == EMU_THUMB_VERSION &&
              fread(wh, 1, 4, f) == 4 &&
              wh[0] > 0 && wh[0] <= EMU_THUMB_W &&
              wh[1] > 0 && wh[1] <= EMU_THUMB_H;
    if (!ok) {
        fclose(f);
        return false;
    }
    size_t need = (size_t)wh[0] * (size_t)wh[1] * sizeof(uint16_t);
    ok = fread(out, 1, need, f) == need;
    fclose(f);
    if (!ok) {
        return false;
    }
    if (out_w) {
        *out_w = wh[0];
    }
    if (out_h) {
        *out_h = wh[1];
    }
    return true;
}

bool emu_thumb_show_lcd(const char *rom_path, int slot)
{
    if (!emu_thumb_exists(rom_path, slot)) {
        return false;
    }
    size_t bytes = (size_t)EMU_THUMB_W * (size_t)EMU_THUMB_H * sizeof(uint16_t);
    /* Align for bsp_lcd_blit_rgb565 when possible. */
    uint16_t *buf = heap_caps_aligned_alloc(64, bytes, os_mem_bulk_caps());
    if (!buf) {
        buf = heap_caps_malloc(bytes, os_mem_bulk_caps());
    }
    if (!buf) {
        return false;
    }
    int w = 0, h = 0;
    bool ok = emu_thumb_load(rom_path, slot, buf, &w, &h);
    if (ok && w > 0 && h > 0) {
        int x = BOARD_LCD_H_RES - w - 4;
        int y = 4;
        if (x < 0) {
            x = 0;
        }
        (void)bsp_lcd_blit_rgb565(x, y, w, h, buf, w);
    }
    heap_caps_free(buf);
    return ok;
}
