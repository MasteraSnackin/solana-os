/*
 * Build the packed OutRun data image in PSRAM from a MAME 'outrun' Rev B
 * romset on the microSD card (stdio / FatFs mount at /sdcard).
 */

#include "outrun_data.h"
#include "outrun_data_priv.h"
#include "outrun_pack.h"
#include "outrun_alloc.hpp"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "cannonball";

#define OUTRUN_SD_MARGIN (512u * 1024u)
#define OUTRUN_SD_STEPS (OUTRUN_PACK_FILE_COUNT + 4)

static outrun_data_error_t s_err;
static int s_detail;
static const char *s_bad[OUTRUN_DATA_MAX_BAD_FILES];
static int s_bad_count;
static char s_romdir[96];
static uint8_t *s_image_owned;

static void fail(outrun_data_error_t err, int detail)
{
    s_err = err;
    s_detail = detail;
}

outrun_data_error_t outrun_data_error(void) { return s_err; }
int outrun_data_error_detail(void) { return s_detail; }
int outrun_data_bad_file_count(void) { return s_bad_count; }

const char *outrun_data_bad_file(int idx)
{
    if (idx < 0 || idx >= s_bad_count || idx >= OUTRUN_DATA_MAX_BAD_FILES) {
        return NULL;
    }
    return s_bad[idx];
}

const char *outrun_data_romdir(void) { return s_romdir; }

namespace
{
struct LoadCtx {
    const char *dir;
    outrun_data_progress_fn progress;
    int files_done;
    int phases_done;
    uint32_t mark_us;
    uint32_t read_us;
};

static void *io_open(void *ctx, const char *name)
{
    auto *c = (LoadCtx *)ctx;
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", c->dir, name);
    FILE *f = fopen(path, "rb");
    return f;
}

static long io_read(void * /*ctx*/, void *handle, void *buf, uint32_t len)
{
    if (!handle) {
        return -1;
    }
    size_t n = fread(buf, 1, len, (FILE *)handle);
    if (n == 0 && ferror((FILE *)handle)) {
        return -1;
    }
    return (long)n;
}

static void io_close(void * /*ctx*/, void *handle)
{
    if (handle) {
        fclose((FILE *)handle);
    }
}

static void io_on_file(void *ctx, int done, int total, const char *name, uint32_t got,
                       uint32_t want_crc, uint32_t got_crc, outrun_file_state_t state)
{
    auto *c = (LoadCtx *)ctx;
    c->files_done = done;
    if (state != OUTRUN_FILE_OK) {
        ESP_LOGW(TAG, "rom %s state=%d got=%lu crc want=%08lx got=%08lx", name, (int)state,
                 (unsigned long)got, (unsigned long)want_crc, (unsigned long)got_crc);
        if (s_bad_count < OUTRUN_DATA_MAX_BAD_FILES) {
            s_bad[s_bad_count++] = name;
        }
    }
    if (c->progress) {
        c->progress(done + c->phases_done, OUTRUN_SD_STEPS, name);
    }
}

static void io_on_phase(void *ctx, const char *phase)
{
    auto *c = (LoadCtx *)ctx;
    uint32_t now = (uint32_t)esp_timer_get_time();
    uint32_t elapsed = now - c->mark_us;
    c->mark_us = now;
    if (strcmp(phase, "read") == 0) {
        c->read_us += elapsed;
        return;
    }
    ESP_LOGI(TAG, "pack phase %s in %lu ms", phase, (unsigned long)(elapsed / 1000u));
    c->phases_done++;
    if (c->progress) {
        c->progress(c->files_done + c->phases_done, OUTRUN_SD_STEPS, phase);
    }
}

static const int probe_idx[] = {0, 8, 16, 24, 25};

static int count_probe_hits(const char *dir)
{
    int hits = 0;
    for (unsigned i = 0; i < sizeof(probe_idx) / sizeof(probe_idx[0]); i++) {
        char path[160];
        snprintf(path, sizeof(path), "%s/%s", dir, outrun_pack_filename(probe_idx[i]));
        struct stat st;
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            hits++;
        }
    }
    return hits;
}

static bool choose_romdir(const char *romdir)
{
    char nested[96];
    snprintf(nested, sizeof(nested), "%s/outrun", romdir);
    int hits_flat = count_probe_hits(romdir);
    int hits_nested = count_probe_hits(nested);
    ESP_LOGI(TAG, "probe %s (%d) and %s (%d)", romdir, hits_flat, nested, hits_nested);
    if (hits_flat == 0 && hits_nested == 0) {
        snprintf(s_romdir, sizeof(s_romdir), "%s", romdir);
        return false;
    }
    snprintf(s_romdir, sizeof(s_romdir), "%s", hits_nested > hits_flat ? nested : romdir);
    return true;
}

} // namespace

static bool build_from_sd(outrun_data_progress_fn progress)
{
    const uint32_t image_size = outrun_pack_image_size();
    const uint32_t need = image_size + OUTRUN_PACK_OVERHEAD + OUTRUN_SD_MARGIN;
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

    ESP_LOGI(TAG, "pack need ~%lu KB, PSRAM free %u KB",
             (unsigned long)(need / 1024u), (unsigned)(free_psram / 1024u));

    if (free_psram < need) {
        fail(OUTRUN_DATA_ERR_NO_MEMORY, (int)((need - (uint32_t)free_psram) / 1024u));
        return false;
    }

    uint8_t *image = (uint8_t *)outrun_psram_alloc(image_size);
    uint8_t *scratch = (uint8_t *)outrun_psram_alloc(OUTRUN_PACK_CHUNK);
    uint8_t *src = (uint8_t *)outrun_psram_alloc(OUTRUN_PACK_SRC_SIZE);
    if (!image || !scratch || !src) {
        outrun_psram_free(image);
        outrun_psram_free(scratch);
        outrun_psram_free(src);
        fail(OUTRUN_DATA_ERR_NO_MEMORY, 0);
        return false;
    }
    if (((uintptr_t)image & 3u) != 0) {
        ESP_LOGE(TAG, "image not 4-byte aligned");
        outrun_psram_free(image);
        outrun_psram_free(scratch);
        outrun_psram_free(src);
        fail(OUTRUN_DATA_ERR_BAD_IMAGE, 0);
        return false;
    }

    LoadCtx c;
    memset(&c, 0, sizeof(c));
    c.dir = s_romdir;
    c.progress = progress;
    c.mark_us = (uint32_t)esp_timer_get_time();
    uint32_t start_us = c.mark_us;

    outrun_pack_io_t io;
    memset(&io, 0, sizeof(io));
    io.open = io_open;
    io.read = io_read;
    io.close = io_close;
    io.on_file = io_on_file;
    io.on_phase = io_on_phase;
    io.ctx = &c;

    outrun_pack_status_t st;
    outrun_pack_result_t rc = outrun_pack_build(&io, image, image_size, scratch,
                                                OUTRUN_PACK_CHUNK, src, OUTRUN_PACK_SRC_SIZE, &st);

    outrun_psram_free(scratch);
    outrun_psram_free(src);

    if (rc != OUTRUN_PACK_OK) {
        ESP_LOGE(TAG, "pack failed missing=%d short=%d badcrc=%d", st.missing, st.short_read,
                 st.bad_crc);
        outrun_psram_free(image);
        switch (rc) {
        case OUTRUN_PACK_ERR_MISSING:
            fail(OUTRUN_DATA_ERR_MISSING, st.missing);
            break;
        case OUTRUN_PACK_ERR_SHORT:
            fail(OUTRUN_DATA_ERR_READ, st.short_read);
            break;
        case OUTRUN_PACK_ERR_BAD_CRC:
            fail(OUTRUN_DATA_ERR_BAD_CRC, st.bad_crc);
            break;
        default:
            fail(OUTRUN_DATA_ERR_BAD_IMAGE, (int)rc);
            break;
        }
        return false;
    }

    ESP_LOGI(TAG, "packed %lu bytes in %lu ms", (unsigned long)st.image_size,
             (unsigned long)(((uint32_t)esp_timer_get_time() - start_us) / 1000u));

    if (!outrun_data_adopt_psram(image, image_size)) {
        outrun_psram_free(image);
        fail(OUTRUN_DATA_ERR_BAD_IMAGE, 0);
        return false;
    }
    s_image_owned = image;
    return true;
}

bool outrun_data_init(const char *romdir, bool sd_mounted, outrun_data_progress_fn progress)
{
    s_err = OUTRUN_DATA_ERR_NONE;
    s_detail = 0;
    s_bad_count = 0;
    s_romdir[0] = 0;

    if (outrun_data_try_flash()) {
        return true;
    }

    if (!sd_mounted) {
        fail(OUTRUN_DATA_ERR_NO_SD, 0);
        return false;
    }
    if (!romdir || !romdir[0]) {
        fail(OUTRUN_DATA_ERR_NO_ROMS, 0);
        return false;
    }
    if (!choose_romdir(romdir)) {
        fail(OUTRUN_DATA_ERR_NO_ROMS, 0);
        return false;
    }
    return build_from_sd(progress);
}

void outrun_data_shutdown(void)
{
    outrun_data_reset();
    if (s_image_owned) {
        outrun_psram_free(s_image_owned);
        s_image_owned = NULL;
    }
    s_err = OUTRUN_DATA_ERR_NONE;
    s_detail = 0;
    s_bad_count = 0;
}
