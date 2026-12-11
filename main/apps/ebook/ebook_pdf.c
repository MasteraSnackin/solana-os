// PDF page rasters for Ebook — see ebook_pdf.h.

#include "ebook_pdf.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

#include "core/os_mem.h"
#include "core/ui.h"
#include "ebook_zip.h"
#include "apps/vidplayer/vidplayer_jpeg.h"

static const char *TAG = "ebook_pdf";

#define PAGE_NAME_MAX   16
#define PATH_MAX_LEN    220
#define JPG_MAX         (96 * 1024)

struct ebook_pdf {
    char pdf_path[PATH_MAX_LEN];
    char zip_path[PATH_MAX_LEN];
    char dir_path[PATH_MAX_LEN];
    bool use_zip;
    int pages;
    int page;
    int view_w;
    int view_h;
    uint16_t *fb;
    uint8_t *jpg;
    lv_obj_t *img;
    lv_obj_t *title;
    lv_image_dsc_t dsc;
};

static bool ends_with(const char *s, const char *ext)
{
    size_t n = strlen(s), e = strlen(ext);
    return n >= e && !strcasecmp(s + n - e, ext);
}

static bool is_jpeg_name(const char *name)
{
    return ends_with(name, ".jpg") || ends_with(name, ".jpeg");
}

static void companion_paths(const char *pdf, char *zip_out, size_t zip_n,
                            char *dir_out, size_t dir_n)
{
    zip_out[0] = dir_out[0] = 0;
    size_t n = strlen(pdf);
    if (n < 5 || strcasecmp(pdf + n - 4, ".pdf") != 0) {
        return;
    }
    // foo.pdf → foo.pages.zip / foo.pages/
    if (n - 4 + sizeof(".pages.zip") > zip_n || n - 4 + sizeof(".pages") > dir_n) {
        return;
    }
    memcpy(zip_out, pdf, n - 4);
    memcpy(zip_out + n - 4, ".pages.zip", sizeof(".pages.zip"));
    memcpy(dir_out, pdf, n - 4);
    memcpy(dir_out + n - 4, ".pages", sizeof(".pages"));
}

static int count_dir_pages(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return 0;
    }
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (is_jpeg_name(de->d_name)) {
            n++;
        }
    }
    closedir(d);
    return n;
}

typedef struct {
    int count;
} zip_count_t;

static void zip_count_cb(const char *name, uint32_t local_off, uint16_t method,
                         uint32_t comp, uint32_t uncomp, void *ctx)
{
    (void)local_off;
    (void)method;
    (void)comp;
    (void)uncomp;
    zip_count_t *c = ctx;
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    if (is_jpeg_name(base)) {
        c->count++;
    }
}

static int count_zip_pages(const char *zip)
{
    FILE *f = fopen(zip, "rb");
    if (!f) {
        return 0;
    }
    zip_count_t c = {0};
    ebook_zip_walk(f, zip_count_cb, &c);
    fclose(f);
    return c.count;
}

int ebook_pdf_page_count(const char *pdf_path)
{
    if (!pdf_path || !ends_with(pdf_path, ".pdf")) {
        return 0;
    }
    char zip[PATH_MAX_LEN], dir[PATH_MAX_LEN];
    companion_paths(pdf_path, zip, sizeof(zip), dir, sizeof(dir));
    if (zip[0] && access(zip, R_OK) == 0) {
        int n = count_zip_pages(zip);
        if (n > 0) {
            return n;
        }
    }
    if (dir[0]) {
        return count_dir_pages(dir);
    }
    return 0;
}

static void page_name(int page1, char *out, size_t n)
{
    // 1-based zero-padded names: 001.jpg
    snprintf(out, n, "%03d.jpg", page1);
}

static bool load_page_bytes(ebook_pdf_t *pdf, int page0, uint8_t **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    char name[PAGE_NAME_MAX];
    page_name(page0 + 1, name, sizeof(name));

    if (pdf->use_zip) {
        FILE *f = fopen(pdf->zip_path, "rb");
        if (!f) {
            return false;
        }
        uint8_t *buf = NULL;
        size_t n = ebook_zip_extract(f, name, &buf);
        fclose(f);
        if (!n || !buf) {
            free(buf);
            return false;
        }
        if (n > JPG_MAX) {
            ESP_LOGW(TAG, "page %s too big (%u)", name, (unsigned)n);
            free(buf);
            return false;
        }
        *out = buf;
        *out_len = n;
        return true;
    }

    char path[PATH_MAX_LEN];
    if (snprintf(path, sizeof(path), "%s/%s", pdf->dir_path, name) >= (int)sizeof(path)) {
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long sz = ftell(f);
    if (sz <= 0 || sz > JPG_MAX) {
        fclose(f);
        return false;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    uint8_t *buf = heap_caps_malloc((size_t)sz, os_mem_bulk_caps());
    if (!buf) {
        buf = malloc((size_t)sz);
    }
    if (!buf) {
        fclose(f);
        return false;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);
    *out = buf;
    *out_len = (size_t)sz;
    return true;
}

static int choose_scale(int w, int h, int view_w, int view_h)
{
    // Prefer largest scale that fits; TJpgDec scale is 0..3 (1, 1/2, 1/4, 1/8).
    for (int s = 0; s <= 3; s++) {
        int dw = w >> s, dh = h >> s;
        if (dw <= view_w && dh <= view_h) {
            return s;
        }
    }
    return 3;
}

static bool decode_to_fb(ebook_pdf_t *pdf, const uint8_t *jpg, size_t len)
{
    vidplayer_jpeg_info_t info;
    if (!vidplayer_jpeg_info(jpg, len, 0, &info)) {
        return false;
    }
    int scale = choose_scale((int)info.width, (int)info.height, pdf->view_w, pdf->view_h);
    return vidplayer_jpeg_decode(jpg, len, scale, pdf->fb, pdf->view_w, pdf->view_h,
                                 pdf->view_w, true, &info);
}

static void refresh_title(ebook_pdf_t *pdf)
{
    if (!pdf->title) {
        return;
    }
    char buf[48];
    snprintf(buf, sizeof(buf), "PDF  %d / %d", pdf->page + 1, pdf->pages);
    lv_label_set_text(pdf->title, buf);
}

ebook_pdf_t *ebook_pdf_open(lv_obj_t *parent, const char *pdf_path, int page,
                            int view_w, int view_h)
{
    if (!parent || !pdf_path || view_w <= 0 || view_h <= 0) {
        return NULL;
    }
    char zip[PATH_MAX_LEN], dir[PATH_MAX_LEN];
    companion_paths(pdf_path, zip, sizeof(zip), dir, sizeof(dir));
    bool use_zip = false;
    int pages = 0;
    if (zip[0] && access(zip, R_OK) == 0) {
        pages = count_zip_pages(zip);
        use_zip = pages > 0;
    }
    if (!use_zip && dir[0]) {
        pages = count_dir_pages(dir);
    }
    if (pages <= 0) {
        ESP_LOGW(TAG, "no page rasters for %s", pdf_path);
        return NULL;
    }

    ebook_pdf_t *pdf = calloc(1, sizeof(*pdf));
    if (!pdf) {
        return NULL;
    }
    strlcpy(pdf->pdf_path, pdf_path, sizeof(pdf->pdf_path));
    strlcpy(pdf->zip_path, zip, sizeof(pdf->zip_path));
    strlcpy(pdf->dir_path, dir, sizeof(pdf->dir_path));
    pdf->use_zip = use_zip;
    pdf->pages = pages;
    pdf->view_w = view_w;
    pdf->view_h = view_h;
    if (page < 0) {
        page = 0;
    }
    if (page >= pages) {
        page = pages - 1;
    }
    pdf->page = page;

    size_t fb_bytes = (size_t)view_w * (size_t)view_h * 2u;
    pdf->fb = heap_caps_malloc(fb_bytes, OS_MEM_PSRAM);
    if (!pdf->fb) {
        pdf->fb = malloc(fb_bytes);
    }
    pdf->jpg = heap_caps_malloc(JPG_MAX, OS_MEM_PSRAM);
    if (!pdf->jpg) {
        pdf->jpg = malloc(JPG_MAX);
    }
    if (!pdf->fb || !pdf->jpg) {
        ebook_pdf_close(pdf);
        return NULL;
    }
    memset(pdf->fb, 0, fb_bytes);

    // Page index lives in the Ebook hint bar; keep the panel full-bleed.
    pdf->title = NULL;

    memset(&pdf->dsc, 0, sizeof(pdf->dsc));
    pdf->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    pdf->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    pdf->dsc.header.w = (uint32_t)view_w;
    pdf->dsc.header.h = (uint32_t)view_h;
    pdf->dsc.header.stride = (uint32_t)view_w * 2u;
    pdf->dsc.data_size = (uint32_t)fb_bytes;
    pdf->dsc.data = (const uint8_t *)pdf->fb;

    pdf->img = lv_image_create(parent);
    lv_image_set_src(pdf->img, &pdf->dsc);
    lv_obj_set_pos(pdf->img, 0, 0);

    if (!ebook_pdf_goto(pdf, page)) {
        ebook_pdf_close(pdf);
        return NULL;
    }
    ESP_LOGI(TAG, "open %s pages=%d via %s", pdf_path, pages, use_zip ? "zip" : "dir");
    return pdf;
}

void ebook_pdf_close(ebook_pdf_t *pdf)
{
    if (!pdf) {
        return;
    }
    if (pdf->img) {
        lv_obj_delete(pdf->img);
    }
    if (pdf->title) {
        lv_obj_delete(pdf->title);
    }
    free(pdf->fb);
    free(pdf->jpg);
    free(pdf);
}

int ebook_pdf_page(const ebook_pdf_t *pdf)
{
    return pdf ? pdf->page : 0;
}

int ebook_pdf_pages(const ebook_pdf_t *pdf)
{
    return pdf ? pdf->pages : 0;
}

bool ebook_pdf_goto(ebook_pdf_t *pdf, int page)
{
    if (!pdf || page < 0 || page >= pdf->pages) {
        return false;
    }
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (!load_page_bytes(pdf, page, &bytes, &len) || !bytes) {
        return false;
    }
    const uint8_t *src = bytes;
    if (len <= JPG_MAX && pdf->jpg) {
        memcpy(pdf->jpg, bytes, len);
        src = pdf->jpg;
        free(bytes);
        bytes = NULL;
    }
    bool ok = decode_to_fb(pdf, src, len);
    free(bytes);  // no-op if already moved into pdf->jpg
    if (!ok) {
        return false;
    }
    pdf->page = page;
    refresh_title(pdf);
    if (pdf->img) {
        lv_obj_invalidate(pdf->img);
    }
    return true;
}
