// Pokémon Card (pkcard): random weighted cards from microSD on the BP26 LCD.
// Kit shake → SELECT (next). LEFT/RIGHT step. BACK exits.
// Cards live under /sdcard/pkcard/ — never in firmware.

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"

#include "bsp.h"
#include "card_picker.h"
#include "core/os.h"
#include "core/os_mem.h"
#include "core/ui.h"
#include "lua/lua_png.h"
#include "pkcard_hist.h"

static const char *TAG = "pkcard";

#define PK_DIR          "/sdcard/pkcard"
#define PK_INDEX        PK_DIR "/index.bin"
#define PK_CARD_W       320
#define PK_CARD_H       240
#define PK_FRAME_BYTES  ((size_t)PK_CARD_W * (size_t)PK_CARD_H * 2u)
#define FALLBACK_MAX    64
#define PATH_MAX_LEN    160

enum {
    MODE_NONE = 0,
    MODE_INDEX,     /* PKIX + c/HH/LL.rgb565 */
    MODE_LIST,      /* scanned .rgb565 / .png under pkcard/ */
};

static lv_obj_t *s_root, *s_img, *s_status, *s_hint;
static lv_image_dsc_t s_dsc;
static uint16_t *s_pixels;
static uint8_t *s_index_buf;
static size_t s_index_len;
static pkcard_picker_t s_picker;
static int s_mode;
static int32_t s_cur = -1;
static pkcard_hist_t s_hist;
static uint64_t s_rng;
/* Keep-all tip is DRAM-tight: path table (~10 KiB) must not sit in internal BSS. */
static EXT_RAM_BSS_ATTR char s_paths[FALLBACK_MAX][PATH_MAX_LEN];
static int s_path_n;
static char s_msg[64];
static bool s_card_live;                /* panel owned by the RGB565 blit */
static esp_timer_handle_t s_hold;       /* re-blit: status_update calls lv_refr_now while paused */

static uint32_t rng_fn(void *ctx)
{
    uint64_t *st = ctx;
    uint64_t z = (*st += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return (uint32_t)((z ^ (z >> 31)) >> 32);
}

static void seed_rng(void)
{
    s_rng = ((uint64_t)esp_random() << 32) ^ esp_random() ^
            (uint64_t)esp_timer_get_time();
}

static void set_status(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_msg, sizeof(s_msg), fmt, ap);
    va_end(ap);
    if (s_status) {
        lv_label_set_text(s_status, s_msg);
    }
}

static bool blit_card(void)
{
    if (!s_pixels) {
        return false;
    }
    esp_err_t err = bsp_lcd_blit_rgb565(0, 0, PK_CARD_W, PK_CARD_H, s_pixels, PK_CARD_W);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "blit failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

/* shot dumps the card buffer. LVGL is paused, so the usual capture would
 * redraw the black app root over the blit. */
static bool pk_direct_shot(void)
{
    if (!s_card_live || !s_pixels) {
        return false;
    }
    esp_log_level_set("*", ESP_LOG_NONE);
    printf("\nSHOT-BEGIN %d %d\n", PK_CARD_W, PK_CARD_H);
    static uint16_t row[PK_CARD_W];
    static unsigned char b64[PK_CARD_W * 2 * 4 / 3 + 8];
    for (int y = 0; y < PK_CARD_H; y++) {
        memcpy(row, s_pixels + y * PK_CARD_W, PK_CARD_W * sizeof(uint16_t));
        size_t n = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &n, (const unsigned char *)row, sizeof(row));
        b64[n] = 0;
        printf("SHOT %d %d %d %s\n", 0, y, PK_CARD_W, b64);
    }
    printf("SHOT-END\n");
    fflush(stdout);
    esp_log_level_set("*", ESP_LOG_INFO);
    return true;
}

static void hold_stop(void)
{
    s_card_live = false;
    os_set_direct_shot(NULL);
    if (s_hold) {
        esp_timer_stop(s_hold);
    }
}

static void hold_cb(void *arg)
{
    (void)arg;
    if (s_card_live && s_pixels) {
        (void)blit_card();
    }
}

static void hold_start(void)
{
    s_card_live = true;
    os_set_direct_shot(pk_direct_shot);
    if (!s_hold) {
        const esp_timer_create_args_t args = { .callback = hold_cb, .name = "pkcard" };
        if (esp_timer_create(&args, &s_hold) != ESP_OK) {
            s_hold = NULL;
            return;
        }
    }
    esp_timer_stop(s_hold);
    /* OS status_update() forces lv_refr_now() every second while LVGL is
     * paused, which paints the black root over a one-shot blit. */
    esp_timer_start_periodic(s_hold, 40 * 1000);
}

/* Full-bleed blit pauses LVGL; restore chrome so errors stay readable. */
static void show_error_chrome(void)
{
    hold_stop();
    bsp_display_pause_lvgl(false);
    if (s_img) {
        lv_obj_set_hidden(s_img, true);
    }
}

static bool show_pixels(int w, int h)
{
    if (!s_pixels || w < 1 || h < 1) {
        return false;
    }
    /* Full-bleed landscape on the physical 320×240 panel (covers status bar). */
    if (w == PK_CARD_W && h == PK_CARD_H) {
        bsp_display_pause_lvgl(true);
        if (!blit_card()) {
            show_error_chrome();
            set_status("blit failed");
            return false;
        }
        hold_start();
        return true;
    }
    /* Non-native size: fall back to LVGL centered in the app root. */
    if (!s_img) {
        return false;
    }
    memset(&s_dsc, 0, sizeof(s_dsc));
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = (uint32_t)w;
    s_dsc.header.h = (uint32_t)h;
    s_dsc.header.stride = (uint32_t)w * 2u;
    s_dsc.data_size = (uint32_t)((size_t)w * (size_t)h * 2u);
    s_dsc.data = (const uint8_t *)s_pixels;
    hold_stop();
    bsp_display_pause_lvgl(false);
    lv_obj_set_size(s_img, OS_ROOT_W, OS_ROOT_H);
    lv_image_set_inner_align(s_img, LV_IMAGE_ALIGN_CENTER);
    lv_image_set_src(s_img, &s_dsc);
    lv_obj_set_hidden(s_img, false);
    return true;
}

static bool load_rgb565_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long sz = ftell(f);
    if (sz < 4 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }

    size_t need = PK_FRAME_BYTES;
    int w = PK_CARD_W, h = PK_CARD_H;
    long data_off = 0;

    /* Optional PNT1 header (paint) or raw LE RGB565. */
    uint8_t hdr[8];
    if (sz >= 8 && fread(hdr, 1, 8, f) == 8 && memcmp(hdr, "PNT1", 4) == 0) {
        w = hdr[4] | (hdr[5] << 8);
        h = hdr[6] | (hdr[7] << 8);
        if (w < 8 || h < 8 || w > 640 || h > 480) {
            fclose(f);
            return false;
        }
        need = (size_t)w * (size_t)h * 2u;
        data_off = 8;
        if ((long)need + 8 != sz && (long)need + 8 > sz) {
            fclose(f);
            return false;
        }
    } else if ((size_t)sz == PK_FRAME_BYTES) {
        rewind(f);
    } else if (sz > 0 && (sz % 2) == 0) {
        /* Guess dimensions: prefer 320×N. */
        rewind(f);
        size_t pix = (size_t)sz / 2u;
        if (pix % PK_CARD_W == 0) {
            w = PK_CARD_W;
            h = (int)(pix / (size_t)PK_CARD_W);
            need = (size_t)sz;
        } else {
            fclose(f);
            return false;
        }
    } else {
        fclose(f);
        return false;
    }

    if (!s_pixels) {
        s_pixels = heap_caps_malloc(PK_FRAME_BYTES > need ? PK_FRAME_BYTES : need,
                                    os_mem_bulk_caps());
        if (!s_pixels) {
            fclose(f);
            return false;
        }
    }
    if (data_off) {
        fseek(f, data_off, SEEK_SET);
    }
    size_t got = fread(s_pixels, 1, need, f);
    fclose(f);
    if (got != need) {
        return false;
    }
    return show_pixels(w, h);
}

typedef struct {
    FILE *f;
} png_file_t;

static size_t png_read(void *ud, uint8_t *buf, size_t n)
{
    png_file_t *pf = ud;
    if (!pf || !pf->f || !n) {
        return 0;
    }
    return fread(buf, 1, n, pf->f);
}

static bool load_png_file(const char *path)
{
    png_file_t pf = { .f = fopen(path, "rb") };
    if (!pf.f) {
        return false;
    }
    lh_png_info_t info;
    const char *err = lh_png_info(png_read, &pf, &info);
    if (err || info.w < 1 || info.h < 1 || info.w > 640 || info.h > 640) {
        ESP_LOGW(TAG, "png reject %s: %s", path, err ? err : "size");
        fclose(pf.f);
        return false;
    }
    size_t raw_sz = lh_png_raw_size(&info);
    size_t pix_sz = (size_t)info.w * (size_t)info.h * sizeof(uint16_t);
    uint8_t *raw = heap_caps_malloc(raw_sz, os_mem_bulk_caps());
    uint16_t *pix = heap_caps_malloc(pix_sz, os_mem_bulk_caps());
    lh_png_work_t *work = heap_caps_malloc(sizeof(*work), os_mem_bulk_caps());
    if (!raw || !pix || !work) {
        heap_caps_free(raw);
        heap_caps_free(pix);
        heap_caps_free(work);
        fclose(pf.f);
        return false;
    }
    memset(work, 0, sizeof(*work));
    err = lh_png_decode(png_read, &pf, &info, work, raw, pix);
    fclose(pf.f);
    heap_caps_free(raw);
    heap_caps_free(work);
    if (err) {
        ESP_LOGW(TAG, "png decode %s: %s", path, err);
        heap_caps_free(pix);
        return false;
    }

    /* Portrait → rotate 90° CCW into landscape, then crop-fill 320×240. */
    int sw = (int)info.w, sh = (int)info.h;
    uint16_t *src = pix;
    uint16_t *rot = NULL;
    if (sh > sw) {
        rot = heap_caps_malloc((size_t)sw * (size_t)sh * sizeof(uint16_t), os_mem_bulk_caps());
        if (!rot) {
            heap_caps_free(pix);
            return false;
        }
        /* 90° CCW: new size (sh × sw); dest(nx,ny) = src(ny, sh-1-nx). */
        for (int ny = 0; ny < sw; ny++) {
            for (int nx = 0; nx < sh; nx++) {
                rot[ny * sh + nx] = pix[(sh - 1 - nx) * sw + ny];
            }
        }
        heap_caps_free(pix);
        pix = NULL;
        src = rot;
        sw = (int)info.h;
        sh = (int)info.w;
    }

    int dw = PK_CARD_W, dh = PK_CARD_H;
    /* Crop-fill (cover). */
    int fw, fh;
    if ((int64_t)sw * dh > (int64_t)sh * dw) {
        fh = dh;
        fw = (int)(((int64_t)sw * dh) / sh);
    } else {
        fw = dw;
        fh = (int)(((int64_t)sh * dw) / sw);
    }
    if (fw < 1) {
        fw = 1;
    }
    if (fh < 1) {
        fh = 1;
    }
    int ox = (fw - dw) / 2;
    int oy = (fh - dh) / 2;

    if (!s_pixels) {
        s_pixels = heap_caps_malloc(PK_FRAME_BYTES, os_mem_bulk_caps());
        if (!s_pixels) {
            heap_caps_free(rot);
            heap_caps_free(pix);
            return false;
        }
    }
    for (int y = 0; y < dh; y++) {
        int sy = ((oy + y) * sh) / fh;
        if (sy >= sh) {
            sy = sh - 1;
        }
        for (int x = 0; x < dw; x++) {
            int sx = ((ox + x) * sw) / fw;
            if (sx >= sw) {
                sx = sw - 1;
            }
            s_pixels[y * dw + x] = src[sy * sw + sx];
        }
    }
    heap_caps_free(rot);
    heap_caps_free(pix);
    return show_pixels(dw, dh);
}

static bool path_is_png(const char *path)
{
    size_t n = strlen(path);
    return n > 4 && (!strcasecmp(path + n - 4, ".png"));
}

static bool path_is_rgb(const char *path)
{
    size_t n = strlen(path);
    return n > 7 && (!strcasecmp(path + n - 7, ".rgb565") ||
                     !strcasecmp(path + n - 4, ".rgb"));
}

static bool show_slot(int32_t slot)
{
    char path[PATH_MAX_LEN];
    if (s_mode == MODE_INDEX) {
        snprintf(path, sizeof(path), PK_DIR "/c/%02x/%02x.rgb565",
                 (unsigned)((uint32_t)slot >> 8), (unsigned)((uint32_t)slot & 255));
        if (load_rgb565_file(path)) {
            s_cur = slot;
            set_status("%ld / %lu  SELECT next", (long)(slot + 1),
                       (unsigned long)s_picker.count);
            return true;
        }
        /* Kit-style .bin renamed? try .rgb */
        snprintf(path, sizeof(path), PK_DIR "/c/%02x/%02x.rgb",
                 (unsigned)((uint32_t)slot >> 8), (unsigned)((uint32_t)slot & 255));
        if (load_rgb565_file(path)) {
            s_cur = slot;
            set_status("%ld / %lu  SELECT next", (long)(slot + 1),
                       (unsigned long)s_picker.count);
            return true;
        }
        show_error_chrome();
        set_status("missing card %ld", (long)slot);
        return false;
    }
    if (s_mode == MODE_LIST && slot >= 0 && slot < s_path_n) {
        const char *p = s_paths[slot];
        bool ok = path_is_png(p) ? load_png_file(p) : load_rgb565_file(p);
        if (ok) {
            s_cur = slot;
            set_status("%ld / %d  SELECT next", (long)(slot + 1), s_path_n);
            return true;
        }
        show_error_chrome();
        set_status("load failed");
        return false;
    }
    return false;
}

static int32_t count_cards(void)
{
    if (s_mode == MODE_INDEX) {
        return (int32_t)s_picker.count;
    }
    if (s_mode == MODE_LIST) {
        return s_path_n;
    }
    return 0;
}

static void pick_next(void)
{
    int32_t n = count_cards();
    if (n <= 0) {
        return;
    }
    int32_t slot;
    if (s_mode == MODE_INDEX) {
        slot = pkcard_picker_pick(&s_picker, rng_fn, &s_rng, s_hist.recent, s_hist.recent_n);
    } else {
        /* Uniform among list, avoid recent. */
        slot = 0;
        for (int attempt = 0; attempt < 32; attempt++) {
            slot = (int32_t)(rng_fn(&s_rng) % (uint32_t)n);
            if (!pkcard_hist_recent_contains(&s_hist, slot)) {
                break;
            }
        }
    }
    if (slot < 0) {
        return;
    }
    if (show_slot(slot)) {
        pkcard_hist_remember(&s_hist, slot);
        pkcard_hist_push(&s_hist, slot);
    }
}

static void step_hist(int delta)
{
    bool need_pick = false;
    if (pkcard_hist_step(&s_hist, delta, &need_pick)) {
        (void)show_slot(s_hist.hist[s_hist.hist_i]);
        return;
    }
    if (need_pick) {
        pick_next();
    }
}

static bool load_index(void)
{
    FILE *f = fopen(PK_INDEX, "rb");
    if (!f) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long sz = ftell(f);
    if (sz < PKCARD_PICKER_HEADER_BYTES || sz > 256 * 1024) {
        fclose(f);
        return false;
    }
    rewind(f);
    s_index_buf = heap_caps_malloc((size_t)sz, os_mem_bulk_caps());
    if (!s_index_buf) {
        fclose(f);
        return false;
    }
    s_index_len = fread(s_index_buf, 1, (size_t)sz, f);
    fclose(f);
    if (s_index_len != (size_t)sz || !pkcard_picker_load(&s_picker, s_index_buf, s_index_len)) {
        heap_caps_free(s_index_buf);
        s_index_buf = NULL;
        s_index_len = 0;
        return false;
    }
    if (s_picker.slot_bytes != 0 && s_picker.slot_bytes != PK_FRAME_BYTES) {
        ESP_LOGW(TAG, "index slotBytes %lu (expected %u) — still trying",
                 (unsigned long)s_picker.slot_bytes, (unsigned)PK_FRAME_BYTES);
    }
    s_mode = MODE_INDEX;
    ESP_LOGI(TAG, "PKIX %lu cards slot=%lu", (unsigned long)s_picker.count,
             (unsigned long)s_picker.slot_bytes);
    return true;
}

static void scan_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s_path_n < FALLBACK_MAX) {
        if (e->d_name[0] == '.') {
            continue;
        }
        char path[PATH_MAX_LEN];
        size_t dlen = strlen(dir);
        size_t nlen = strlen(e->d_name);
        if (dlen + 1 + nlen + 1 > sizeof(path)) {
            continue;
        }
        memcpy(path, dir, dlen);
        path[dlen] = '/';
        memcpy(path + dlen + 1, e->d_name, nlen + 1);
        struct stat st;
        if (stat(path, &st) != 0) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            /* One level: cards/ or c/ leaves — skip deep c/HH tree here. */
            if (strcmp(e->d_name, "c") != 0) {
                scan_dir(path);
            }
            continue;
        }
        if (!S_ISREG(st.st_mode)) {
            continue;
        }
        if (path_is_png(path) || path_is_rgb(path)) {
            strlcpy(s_paths[s_path_n], path, PATH_MAX_LEN);
            s_path_n++;
        }
    }
    closedir(d);
}

static int path_cmp(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static bool load_fallback_list(void)
{
    s_path_n = 0;
    scan_dir(PK_DIR);
    if (s_path_n == 0) {
        return false;
    }
    qsort(s_paths, (size_t)s_path_n, PATH_MAX_LEN, path_cmp);
    s_mode = MODE_LIST;
    ESP_LOGI(TAG, "fallback list %d files", s_path_n);
    return true;
}

static void free_all(void)
{
    hold_stop();
    if (s_hold) {
        esp_timer_delete(s_hold);
        s_hold = NULL;
    }
    /* Drain a hold-timer blit that already started before the flag dropped. */
    bsp_display_frame_wait();
    bsp_display_pause_lvgl(false);
    heap_caps_free(s_pixels);
    s_pixels = NULL;
    heap_caps_free(s_index_buf);
    s_index_buf = NULL;
    s_index_len = 0;
    memset(&s_picker, 0, sizeof(s_picker));
    s_mode = MODE_NONE;
    s_path_n = 0;
    s_cur = -1;
    pkcard_hist_init(&s_hist);
    s_img = s_status = s_hint = NULL;
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_img = s_status = s_hint = NULL;
    s_pixels = NULL;
    s_index_buf = NULL;
    s_mode = MODE_NONE;
    s_path_n = 0;
    s_cur = -1;
    pkcard_hist_init(&s_hist);
    seed_rng();

    lv_obj_set_style_bg_color(root, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);

    /* Full-bleed cards use bsp_lcd_blit (pauses LVGL). Error chrome stays LVGL. */
    s_img = lv_image_create(root);
    lv_obj_set_pos(s_img, 0, 0);
    lv_obj_set_size(s_img, OS_ROOT_W, OS_ROOT_H);
    lv_obj_set_style_bg_color(s_img, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_img, LV_OPA_COVER, 0);
    lv_obj_set_hidden(s_img, true);

    s_status = ui_label(root, &sol_font_14, COL_TEXT, "");
    lv_obj_set_pos(s_status, 6, 4);
    lv_obj_set_style_bg_color(s_status, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_status, LV_OPA_70, 0);
    s_hint = NULL; /* no hint bar — full landscape panel */

    bsp_sd_info_t sd;
    bsp_sd_get_info(&sd);
    if (sd.state != BSP_SD_MOUNTED) {
        set_status("No SD card");
        return;
    }

    if (!load_index() && !load_fallback_list()) {
        set_status("No cards in /sdcard/pkcard");
        return;
    }

    pick_next();
}

static void leave(void)
{
    free_all();
    s_root = NULL;
}

static bool on_key(os_key_t k, bool repeat)
{
    if (repeat) {
        return true;
    }
    if (k == OS_KEY_BACK) {
        return false;
    }
    if (count_cards() <= 0) {
        return true;
    }
    if (k == OS_KEY_SELECT) {
        pick_next();
        return true;
    }
    if (k == OS_KEY_LEFT) {
        step_hist(-1);
        return true;
    }
    if (k == OS_KEY_RIGHT) {
        step_hist(1);
        return true;
    }
    return true;
}

const os_app_t app_pkcard = {
    .id = "pkcard",
    .name = "PK Card",
    .symbol = LV_SYMBOL_IMAGE,
    .accent = 0xFFCB05, /* TCG gold-ish */
    .on_enter = enter,
    .on_exit = leave,
    .on_key = on_key,
    .on_tick = NULL,
};
