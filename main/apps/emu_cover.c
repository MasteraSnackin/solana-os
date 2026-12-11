// Cover-art preview for emulator ROM pickers (Retro-Go romart-inspired).

#include "emu_cover.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

#include "core/os_mem.h"
#include "lua/lua_png.h"

static const char *TAG = "emucover";

typedef struct {
    FILE *f;
} cover_file_t;

static size_t cover_read(void *ud, uint8_t *buf, size_t n)
{
    cover_file_t *cf = ud;
    if (!cf || !cf->f || !n) {
        return 0;
    }
    return fread(buf, 1, n, cf->f);
}

void emu_cover_init(emu_cover_t *c)
{
    if (!c) {
        return;
    }
    memset(c, 0, sizeof(*c));
}

void emu_cover_clear(emu_cover_t *c)
{
    if (!c) {
        return;
    }
    if (c->img) {
        lv_obj_delete(c->img);
        c->img = NULL;
    }
    heap_caps_free(c->pixels);
    c->pixels = NULL;
    c->path[0] = 0;
    c->w = c->h = 0;
    memset(&c->dsc, 0, sizeof(c->dsc));
}

void emu_cover_attach(emu_cover_t *c, lv_obj_t *parent, int x, int y, int w, int h)
{
    if (!c || !parent) {
        return;
    }
    if (c->img) {
        lv_obj_delete(c->img);
        c->img = NULL;
    }
    c->img = lv_image_create(parent);
    lv_obj_set_pos(c->img, x, y);
    lv_obj_set_size(c->img, w, h);
    lv_obj_set_style_bg_color(c->img, lv_color_hex(0x101418), 0);
    lv_obj_set_style_bg_opa(c->img, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c->img, 4, 0);
    lv_obj_set_style_clip_corner(c->img, true, 0);
    lv_obj_add_flag(c->img, LV_OBJ_FLAG_HIDDEN);
}

void emu_cover_hide(emu_cover_t *c)
{
    if (!c) {
        return;
    }
    c->path[0] = 0;
    heap_caps_free(c->pixels);
    c->pixels = NULL;
    c->w = c->h = 0;
    memset(&c->dsc, 0, sizeof(c->dsc));
    if (c->img) {
        lv_obj_add_flag(c->img, LV_OBJ_FLAG_HIDDEN);
    }
}

bool emu_cover_show(emu_cover_t *c, const char *png_path)
{
    if (!c || !c->img) {
        return false;
    }
    if (!png_path || !png_path[0]) {
        emu_cover_hide(c);
        return false;
    }
    if (!strcmp(c->path, png_path) && c->pixels) {
        lv_obj_remove_flag(c->img, LV_OBJ_FLAG_HIDDEN);
        return true;
    }

    struct stat st;
    if (stat(png_path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 33) {
        emu_cover_hide(c);
        return false;
    }

    cover_file_t cf = { .f = fopen(png_path, "rb") };
    if (!cf.f) {
        emu_cover_hide(c);
        return false;
    }

    lh_png_info_t info;
    const char *err = lh_png_info(cover_read, &cf, &info);
    if (err || info.w < 1 || info.h < 1 ||
            info.w > EMU_COVER_MAX_W * 4 || info.h > EMU_COVER_MAX_H * 4) {
        ESP_LOGW(TAG, "cover reject %s: %s (%ux%u)", png_path,
                 err ? err : "too big", (unsigned)info.w, (unsigned)info.h);
        fclose(cf.f);
        emu_cover_hide(c);
        return false;
    }

    size_t raw_sz = lh_png_raw_size(&info);
    size_t pix_sz = (size_t)info.w * (size_t)info.h * sizeof(uint16_t);
    uint8_t *raw = heap_caps_malloc(raw_sz, os_mem_bulk_caps());
    uint16_t *pix = heap_caps_malloc(pix_sz, os_mem_bulk_caps());
    lh_png_work_t *work = heap_caps_malloc(sizeof(*work), os_mem_bulk_caps());
    if (!raw || !pix || !work) {
        ESP_LOGW(TAG, "cover OOM %s", png_path);
        heap_caps_free(raw);
        heap_caps_free(pix);
        heap_caps_free(work);
        fclose(cf.f);
        emu_cover_hide(c);
        return false;
    }

    memset(work, 0, sizeof(*work));
    err = lh_png_decode(cover_read, &cf, &info, work, raw, pix);
    fclose(cf.f);
    heap_caps_free(raw);
    heap_caps_free(work);
    if (err) {
        ESP_LOGW(TAG, "cover decode %s: %s", png_path, err);
        heap_caps_free(pix);
        emu_cover_hide(c);
        return false;
    }

    /* Nearest-neighbour shrink into the widget box when the art is larger. */
    int max_w = (int)lv_obj_get_width(c->img);
    int max_h = (int)lv_obj_get_height(c->img);
    if (max_w < 8) {
        max_w = EMU_COVER_MAX_W;
    }
    if (max_h < 8) {
        max_h = EMU_COVER_MAX_H;
    }
    int dw = info.w, dh = info.h;
    if (dw > max_w || dh > max_h) {
        int scale = (dw * max_h > dh * max_w) ? (dw + max_w - 1) / max_w
                                              : (dh + max_h - 1) / max_h;
        if (scale < 1) {
            scale = 1;
        }
        int nw = info.w / scale;
        int nh = info.h / scale;
        if (nw < 1) {
            nw = 1;
        }
        if (nh < 1) {
            nh = 1;
        }
        uint16_t *scaled = heap_caps_malloc((size_t)nw * (size_t)nh * sizeof(uint16_t),
                                            os_mem_bulk_caps());
        if (!scaled) {
            heap_caps_free(pix);
            emu_cover_hide(c);
            return false;
        }
        for (int y = 0; y < nh; y++) {
            for (int x = 0; x < nw; x++) {
                scaled[y * nw + x] = pix[(y * scale) * info.w + (x * scale)];
            }
        }
        heap_caps_free(pix);
        pix = scaled;
        dw = nw;
        dh = nh;
    }

    heap_caps_free(c->pixels);
    c->pixels = pix;
    c->w = dw;
    c->h = dh;
    strlcpy(c->path, png_path, sizeof(c->path));

    memset(&c->dsc, 0, sizeof(c->dsc));
    c->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    c->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    c->dsc.header.w = (uint32_t)dw;
    c->dsc.header.h = (uint32_t)dh;
    c->dsc.header.stride = (uint32_t)dw * 2u;
    c->dsc.data_size = (uint32_t)((size_t)dw * (size_t)dh * 2u);
    c->dsc.data = (const uint8_t *)c->pixels;

    lv_image_set_src(c->img, &c->dsc);
    lv_obj_set_size(c->img, dw, dh);
    lv_obj_remove_flag(c->img, LV_OBJ_FLAG_HIDDEN);
    ESP_LOGI(TAG, "cover %s %dx%d", png_path, dw, dh);
    return true;
}
