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

/* Aspect-fit src into max box (entire image visible; letterbox if needed). */
static void cover_fit_size(int src_w, int src_h, int max_w, int max_h,
                           int *out_w, int *out_h)
{
    if (src_w < 1) {
        src_w = 1;
    }
    if (src_h < 1) {
        src_h = 1;
    }
    if (max_w < 1) {
        max_w = 1;
    }
    if (max_h < 1) {
        max_h = 1;
    }
    if (src_w <= max_w && src_h <= max_h) {
        *out_w = src_w;
        *out_h = src_h;
        return;
    }
    /* scale = min(max_w/src_w, max_h/src_h) without floats */
    if ((int64_t)src_w * max_h > (int64_t)src_h * max_w) {
        *out_w = max_w;
        *out_h = (int)(((int64_t)src_h * max_w) / src_w);
    } else {
        *out_h = max_h;
        *out_w = (int)(((int64_t)src_w * max_h) / src_h);
    }
    if (*out_w < 1) {
        *out_w = 1;
    }
    if (*out_h < 1) {
        *out_h = 1;
    }
    if (*out_w > max_w) {
        *out_w = max_w;
    }
    if (*out_h > max_h) {
        *out_h = max_h;
    }
}

static void cover_apply_box(emu_cover_t *c)
{
    if (!c || !c->img) {
        return;
    }
    int bw = c->box_w > 0 ? c->box_w : EMU_COVER_MAX_W;
    int bh = c->box_h > 0 ? c->box_h : EMU_COVER_MAX_H;
    lv_obj_set_pos(c->img, c->box_x, c->box_y);
    lv_obj_set_size(c->img, bw, bh);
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
    c->box_x = c->box_y = c->box_w = c->box_h = 0;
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
    if (w < 8) {
        w = EMU_COVER_MAX_W;
    }
    if (h < 8) {
        h = EMU_COVER_MAX_H;
    }
    c->box_x = x;
    c->box_y = y;
    c->box_w = w;
    c->box_h = h;
    c->img = lv_image_create(parent);
    lv_obj_set_pos(c->img, x, y);
    lv_obj_set_size(c->img, w, h);
    lv_obj_set_style_bg_color(c->img, lv_color_hex(0x101418), 0);
    lv_obj_set_style_bg_opa(c->img, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c->img, 4, 0);
    lv_obj_set_style_clip_corner(c->img, true, 0);
    lv_image_set_inner_align(c->img, LV_IMAGE_ALIGN_CENTER);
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
        cover_apply_box(c);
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
        cover_apply_box(c);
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

    /* Remembered attach slot — never grow past it or fall back to 120 when
     * the ROM picker only reserved ~110 px on the right of a 320-wide screen. */
    int max_w = c->box_w > 0 ? c->box_w : EMU_COVER_MAX_W;
    int max_h = c->box_h > 0 ? c->box_h : EMU_COVER_MAX_H;

    int dw = 0, dh = 0;
    cover_fit_size((int)info.w, (int)info.h, max_w, max_h, &dw, &dh);

    if (dw != (int)info.w || dh != (int)info.h) {
        uint16_t *scaled = heap_caps_malloc((size_t)dw * (size_t)dh * sizeof(uint16_t),
                                            os_mem_bulk_caps());
        if (!scaled) {
            heap_caps_free(pix);
            emu_cover_hide(c);
            return false;
        }
        /* Nearest-neighbour sample into the fitted size (full image, no crop). */
        for (int y = 0; y < dh; y++) {
            int sy = (y * (int)info.h) / dh;
            if (sy >= (int)info.h) {
                sy = (int)info.h - 1;
            }
            for (int x = 0; x < dw; x++) {
                int sx = (x * (int)info.w) / dw;
                if (sx >= (int)info.w) {
                    sx = (int)info.w - 1;
                }
                scaled[y * dw + x] = pix[sy * (int)info.w + sx];
            }
        }
        heap_caps_free(pix);
        pix = scaled;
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

    /* Keep the widget at the attach box; center the fitted bitmap inside. */
    cover_apply_box(c);
    lv_image_set_inner_align(c->img, LV_IMAGE_ALIGN_CENTER);
    lv_image_set_src(c->img, &c->dsc);
    lv_obj_remove_flag(c->img, LV_OBJ_FLAG_HIDDEN);
    ESP_LOGI(TAG, "cover %s %dx%d -> %dx%d in %dx%d", png_path,
             (int)info.w, (int)info.h, dw, dh, max_w, max_h);
    return true;
}
