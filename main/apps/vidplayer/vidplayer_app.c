// Silent MJPEG player: list .mjpeg/.mjpg (and JPEG-sequence folders) under
// /sdcard/videos, decode baseline JPEG frames with TJpgDec, blit to the
// ILI9341 via bsp_lcd_blit_rgb565. Playlist advances on EOF; NVS remembers
// the last clip + byte/frame offset for resume. No audio. Target ~8–12 fps.

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include "bsp.h"
#include "core/os.h"
#include "core/os_mem.h"
#include "core/ui.h"
#include "vidplayer_jpeg.h"

static const char *TAG = "vidplayer";

#define VIDEOS_DIR      BSP_SD_MOUNT "/videos"
#define MAX_CLIPS       48
#define PATH_MAX_LEN    200
#define FRAME_MAX       (48 * 1024)     // one JPEG frame
#define PANEL_W         BOARD_LCD_H_RES
#define PANEL_H         BOARD_LCD_V_RES
#define TARGET_FPS      10
#define FRAME_US        (1000000 / TARGET_FPS)
#define TASK_PRIO       3
#define TASK_STACK      (12 * 1024)
#define NVS_NS          "vidplayer"
#define SAVE_EVERY_N    30              // persist resume every N shown frames

typedef enum { CLIP_MJPEG = 0, CLIP_SEQ } clip_kind_t;

typedef struct {
    char path[PATH_MAX_LEN];
    clip_kind_t kind;
} clip_t;

static lv_obj_t *s_root, *s_hint, *s_msg;
static ui_list_t *s_list;
static clip_t s_clips[MAX_CLIPS];
static int s_nclips;

static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;
static volatile bool s_quit;
static volatile bool s_paused;
static volatile bool s_back_to_list;
static volatile int s_skip;             // -1 prev, +1 next, 0 none
static char s_play_path[PATH_MAX_LEN];
static clip_kind_t s_play_kind;
static int s_play_idx;
static int32_t s_play_pos;              // byte offset (MJPEG) or frame index (SEQ)
static int32_t s_resume_pos;            // seek target when starting a clip

static char s_saved_path[PATH_MAX_LEN];
static int32_t s_saved_pos;
static bool s_saved_ok;

static uint16_t *s_fb;
static uint8_t *s_jpg;

static void show_picker(void);
static void play_video(bool on);
static void save_resume(const char *path, int32_t pos);
static void load_resume(void);

// ---- helpers --------------------------------------------------------------

static bool ends_with(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n >= e && !strcasecmp(name + n - e, ext);
}

static bool is_mjpeg(const char *name)
{
    return ends_with(name, ".mjpeg") || ends_with(name, ".mjpg");
}

static bool is_jpeg(const char *name)
{
    return ends_with(name, ".jpg") || ends_with(name, ".jpeg");
}

static const char *clip_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static int cmp_clip(const void *a, const void *b)
{
    const clip_t *ca = a, *cb = b;
    return strcasecmp(clip_basename(ca->path), clip_basename(cb->path));
}

static int cmp_str(const void *a, const void *b)
{
    return strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

static bool dir_has_jpegs(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return false;
    }
    bool ok = false;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (is_jpeg(de->d_name)) {
            ok = true;
            break;
        }
    }
    closedir(d);
    return ok;
}

static void add_clip(const char *path, clip_kind_t kind)
{
    if (s_nclips >= MAX_CLIPS || strlen(path) >= PATH_MAX_LEN) {
        return;
    }
    strlcpy(s_clips[s_nclips].path, path, PATH_MAX_LEN);
    s_clips[s_nclips].kind = kind;
    s_nclips++;
}

static void scan_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) && s_nclips < MAX_CLIPS) {
        if (de->d_name[0] == '.') {
            continue;
        }
        size_t dl = strlen(dir), nl = strlen(de->d_name);
        if (dl + 1 + nl >= PATH_MAX_LEN) {
            continue;
        }
        char path[PATH_MAX_LEN];
        memcpy(path, dir, dl);
        path[dl] = '/';
        memcpy(path + dl + 1, de->d_name, nl + 1);

        struct stat st;
        if (stat(path, &st) != 0) {
            continue;
        }
        if (S_ISREG(st.st_mode) && is_mjpeg(de->d_name)) {
            add_clip(path, CLIP_MJPEG);
        } else if (S_ISDIR(st.st_mode) && dir_has_jpegs(path)) {
            add_clip(path, CLIP_SEQ);
        }
    }
    closedir(d);
    if (s_nclips > 1) {
        qsort(s_clips, (size_t)s_nclips, sizeof(s_clips[0]), cmp_clip);
    }
}

static int find_clip(const char *path)
{
    if (!path || !path[0]) {
        return -1;
    }
    for (int i = 0; i < s_nclips; i++) {
        if (!strcmp(s_clips[i].path, path)) {
            return i;
        }
    }
    return -1;
}

static void clip_row(int i, ui_row_t *row, void *ctx)
{
    (void)ctx;
    const char *name = clip_basename(s_clips[i].path);
    strlcpy(row->title, name, sizeof(row->title));
    bool resumable = s_saved_ok && s_saved_pos > 0 && !strcmp(s_saved_path, s_clips[i].path);
    if (s_clips[i].kind == CLIP_SEQ) {
        strlcpy(row->sub, resumable ? "JPEG sequence · resume" : "JPEG sequence folder",
                sizeof(row->sub));
        strlcpy(row->right, resumable ? "resume" : "seq", sizeof(row->right));
    } else {
        strlcpy(row->sub, resumable ? "MJPEG · resume" : "MJPEG (silent)", sizeof(row->sub));
        strlcpy(row->right, resumable ? "resume" : "mjpeg", sizeof(row->right));
    }
    row->right_color = resumable ? COL_AQUA : COL_DIM;
}

static void message(const char *text)
{
    if (s_msg) {
        lv_obj_delete(s_msg);
        s_msg = NULL;
    }
    s_msg = ui_label(s_root, &sol_font_14, COL_TEXT, text);
    lv_obj_set_width(s_msg, OS_ROOT_W - 32);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_align(s_msg, LV_ALIGN_CENTER, 0, -8);
}

static void clear_picker_ui(void)
{
    if (s_list) {
        ui_list_show(s_list, false);
        s_list = NULL;
    }
    if (s_msg) {
        lv_obj_delete(s_msg);
        s_msg = NULL;
    }
    if (s_hint) {
        lv_obj_delete(s_hint);
        s_hint = NULL;
    }
}

static void play_video(bool on)
{
    if (on) {
        bsp_display_pause_lvgl(true);
    } else {
        bsp_display_pause_lvgl(false);
        if (s_root) {
            lv_obj_set_hidden(s_root, false);
        }
    }
}

static int choose_scale(int w, int h)
{
    for (int s = 0; s <= 3; s++) {
        int div = 1 << s;
        if (w / div <= PANEL_W && h / div <= PANEL_H) {
            return s;
        }
    }
    return 3;
}

// ---- NVS resume -----------------------------------------------------------

static void save_resume(const char *path, int32_t pos)
{
    if (!path || !path[0]) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_str(h, "path", path);
    nvs_set_i32(h, "pos", pos < 0 ? 0 : pos);
    nvs_commit(h);
    nvs_close(h);
    strlcpy(s_saved_path, path, sizeof(s_saved_path));
    s_saved_pos = pos < 0 ? 0 : pos;
    s_saved_ok = true;
}

static void load_resume(void)
{
    s_saved_path[0] = 0;
    s_saved_pos = 0;
    s_saved_ok = false;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t n = sizeof(s_saved_path);
    if (nvs_get_str(h, "path", s_saved_path, &n) == ESP_OK && s_saved_path[0]) {
        int32_t v = 0;
        if (nvs_get_i32(h, "pos", &v) == ESP_OK && v >= 0) {
            s_saved_pos = v;
        }
        s_saved_ok = true;
    }
    nvs_close(h);
}

// Read next JPEG from an MJPEG FILE* into s_jpg; returns length or 0 at EOF/err.
static size_t read_mjpeg_frame(FILE *f)
{
    // Find SOI (FF D8)
    int b0 = -1;
    for (;;) {
        int b = fgetc(f);
        if (b == EOF) {
            return 0;
        }
        if (b0 == 0xFF && b == 0xD8) {
            break;
        }
        b0 = b;
    }
    size_t n = 0;
    s_jpg[n++] = 0xFF;
    s_jpg[n++] = 0xD8;
    int prev = 0xD8;
    while (n < FRAME_MAX) {
        int b = fgetc(f);
        if (b == EOF) {
            return 0;
        }
        s_jpg[n++] = (uint8_t)b;
        if (prev == 0xFF && b == 0xD9) {
            return n;
        }
        prev = b;
    }
    ESP_LOGW(TAG, "frame > %d bytes, skip", FRAME_MAX);
    // Resync: keep scanning for EOI then next SOI on next call
    return 0;
}

static int list_seq_jpgs(const char *dir, char ***out_names, int *out_n)
{
    DIR *d = opendir(dir);
    if (!d) {
        return -1;
    }
    char **names = NULL;
    int n = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!is_jpeg(de->d_name)) {
            continue;
        }
        if (n >= cap) {
            int ncap = cap ? cap * 2 : 16;
            char **nn = realloc(names, (size_t)ncap * sizeof(char *));
            if (!nn) {
                break;
            }
            names = nn;
            cap = ncap;
        }
        names[n] = strdup(de->d_name);
        if (!names[n]) {
            break;
        }
        n++;
    }
    closedir(d);
    if (n > 1) {
        qsort(names, (size_t)n, sizeof(char *), cmp_str);
    }
    *out_names = names;
    *out_n = n;
    return 0;
}

static void free_seq(char **names, int n)
{
    if (!names) {
        return;
    }
    for (int i = 0; i < n; i++) {
        free(names[i]);
    }
    free(names);
}

static bool decode_blit(const uint8_t *jpg, size_t len)
{
    vidplayer_jpeg_info_t info;
    if (!vidplayer_jpeg_info(jpg, len, 0, &info)) {
        return false;
    }
    int scale = choose_scale((int)info.width, (int)info.height);
    if (!vidplayer_jpeg_decode(jpg, len, scale, s_fb, PANEL_W, PANEL_H, PANEL_W, true, &info)) {
        return false;
    }
    return bsp_lcd_blit_rgb565(0, 0, PANEL_W, PANEL_H, s_fb, PANEL_W) == ESP_OK;
}

static void apply_clip_index(int idx)
{
    if (idx < 0 || idx >= s_nclips) {
        return;
    }
    s_play_idx = idx;
    strlcpy(s_play_path, s_clips[idx].path, sizeof(s_play_path));
    s_play_kind = s_clips[idx].kind;
}

static void back_to_list(void *arg)
{
    (void)arg;
    s_task = NULL;
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    play_video(false);
    if (s_root) {
        lv_obj_clean(s_root);
        show_picker();
    }
}

// Pace one frame; returns after delay/yield. Updates late counter.
static void pace_frame(int64_t *next, int *late)
{
    int64_t now = esp_timer_get_time();
    *next += FRAME_US;
    if (*next - now >= 5000) {
        vTaskDelay(pdMS_TO_TICKS((*next - now) / 1000));
    } else if (now - *next > 100000) {
        *next = now;
        (*late)++;
    } else {
        taskYIELD();
    }
}

static void wait_unpaused(int64_t *next)
{
    while (s_paused && !s_quit && s_skip == 0) {
        vTaskDelay(pdMS_TO_TICKS(50));
        *next = esp_timer_get_time();
    }
}

// Play one MJPEG file from s_resume_pos. Returns: 0 EOF, 1 skip, -1 quit/err.
static int play_mjpeg_once(int64_t *next, int *shown, int *late, int64_t *stat_t)
{
    FILE *f = fopen(s_play_path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "open %s", s_play_path);
        return -1;
    }
    bool from_resume = s_resume_pos > 0;
    if (from_resume) {
        if (fseek(f, (long)s_resume_pos, SEEK_SET) != 0) {
            fseek(f, 0, SEEK_SET);
            from_resume = false;
            s_resume_pos = 0;
        }
    }
    s_play_pos = s_resume_pos > 0 ? s_resume_pos : 0;
    s_resume_pos = 0;

    int rc = 0;
    int since_save = 0;
    bool first = true;
    while (!s_quit) {
        wait_unpaused(next);
        if (s_quit) {
            rc = -1;
            break;
        }
        if (s_skip != 0) {
            rc = 1;
            break;
        }
        long before = ftell(f);
        size_t n = read_mjpeg_frame(f);
        if (!n) {
            // Stale resume past EOF → restart once; else playlist next.
            if (first && from_resume) {
                clearerr(f);
                fseek(f, 0, SEEK_SET);
                s_play_pos = 0;
                from_resume = false;
                first = false;
                continue;
            }
            rc = 0;
            break;
        }
        first = false;
        long after = ftell(f);
        if (after >= 0) {
            s_play_pos = (int32_t)after;
        } else if (before >= 0) {
            s_play_pos = (int32_t)before;
        }
        if (decode_blit(s_jpg, n)) {
            (*shown)++;
            since_save++;
            if (since_save >= SAVE_EVERY_N) {
                save_resume(s_play_path, s_play_pos);
                since_save = 0;
            }
        }
        pace_frame(next, late);
        int64_t now = esp_timer_get_time();
        if (now - *stat_t >= 5000000) {
            double s = (now - *stat_t) / 1e6;
            ESP_LOGI(TAG, "%.1f fps shown, %d late", (*shown) / s, *late);
            *shown = *late = 0;
            *stat_t = now;
        }
    }
    save_resume(s_play_path, s_play_pos);
    fclose(f);
    return rc;
}

// Play one JPEG-sequence folder. Returns: 0 EOF, 1 skip, -1 quit/err.
static int play_seq_once(int64_t *next, int *shown, int *late, int64_t *stat_t)
{
    char **names = NULL;
    int nnames = 0;
    if (list_seq_jpgs(s_play_path, &names, &nnames) != 0 || nnames == 0) {
        ESP_LOGE(TAG, "no jpegs in %s", s_play_path);
        free_seq(names, nnames);
        return -1;
    }
    int i = (int)s_resume_pos;
    if (i < 0 || i >= nnames) {
        i = 0;
    }
    s_resume_pos = 0;
    s_play_pos = i;

    int rc = 0;
    int since_save = 0;
    while (!s_quit) {
        wait_unpaused(next);
        if (s_quit) {
            rc = -1;
            break;
        }
        if (s_skip != 0) {
            rc = 1;
            break;
        }
        char path[PATH_MAX_LEN];
        snprintf(path, sizeof(path), "%s/%s", s_play_path, names[i]);
        FILE *f = fopen(path, "rb");
        size_t n = 0;
        if (f) {
            n = fread(s_jpg, 1, FRAME_MAX, f);
            fclose(f);
        }
        s_play_pos = i;
        if (n >= 4 && decode_blit(s_jpg, n)) {
            (*shown)++;
            since_save++;
            if (since_save >= SAVE_EVERY_N) {
                save_resume(s_play_path, s_play_pos);
                since_save = 0;
            }
        }
        i++;
        if (i >= nnames) {
            rc = 0;     // finished sequence → playlist next
            s_play_pos = 0;
            break;
        }
        pace_frame(next, late);
        int64_t now = esp_timer_get_time();
        if (now - *stat_t >= 5000000) {
            double s = (now - *stat_t) / 1e6;
            ESP_LOGI(TAG, "%.1f fps shown, %d late", (*shown) / s, *late);
            *shown = *late = 0;
            *stat_t = now;
        }
    }
    save_resume(s_play_path, s_play_pos);
    free_seq(names, nnames);
    return rc;
}

static void play_task(void *arg)
{
    (void)arg;
    int64_t next = esp_timer_get_time();
    int shown = 0, late = 0;
    int64_t stat_t = next;

    while (!s_quit && s_nclips > 0) {
        int rc;
        if (s_play_kind == CLIP_MJPEG) {
            rc = play_mjpeg_once(&next, &shown, &late, &stat_t);
        } else {
            rc = play_seq_once(&next, &shown, &late, &stat_t);
        }
        if (s_quit || rc < 0) {
            break;
        }

        int delta = 1;
        if (rc == 1 && s_skip != 0) {
            delta = s_skip > 0 ? 1 : -1;
            s_skip = 0;
        } else {
            // Natural EOF: start next clip from the beginning.
            s_play_pos = 0;
        }
        if (s_nclips <= 0) {
            break;
        }
        int ni = s_play_idx + delta;
        while (ni < 0) {
            ni += s_nclips;
        }
        ni %= s_nclips;
        apply_clip_index(ni);
        s_resume_pos = 0;
        save_resume(s_play_path, 0);
        os_toast("%s", clip_basename(s_play_path));
        next = esp_timer_get_time();
    }

    if (s_done) {
        xSemaphoreGive(s_done);
    }
    if (s_back_to_list) {
        os_post(back_to_list, NULL);
    }
    vTaskDeleteWithCaps(NULL);
}

static bool alloc_bufs(void)
{
    if (!s_fb) {
        s_fb = heap_caps_malloc((size_t)PANEL_W * PANEL_H * sizeof(uint16_t), os_mem_bulk_caps());
    }
    if (!s_jpg) {
        s_jpg = heap_caps_malloc(FRAME_MAX, os_mem_bulk_caps());
    }
    return s_fb && s_jpg;
}

static void free_bufs(void)
{
    free(s_fb);
    s_fb = NULL;
    free(s_jpg);
    s_jpg = NULL;
}

static void start_clip(int idx)
{
#ifdef SOLANA_OS_EMULATOR
    (void)idx;
    os_toast("Video plays on the badge, not the web emulator");
    return;
#else
    if (idx < 0 || idx >= s_nclips) {
        return;
    }
    if (!alloc_bufs()) {
        os_toast("Out of memory");
        free_bufs();
        return;
    }
    clear_picker_ui();
    message("Loading…");
    lv_refr_now(NULL);

    apply_clip_index(idx);
    s_resume_pos = 0;
    if (s_saved_ok && s_saved_pos > 0 && !strcmp(s_saved_path, s_play_path)) {
        s_resume_pos = s_saved_pos;
        os_toast("Resuming…");
    } else {
        save_resume(s_play_path, 0);
    }
    s_play_pos = s_resume_pos;
    s_quit = false;
    s_paused = false;
    s_skip = 0;
    s_back_to_list = false;
    play_video(true);
    if (s_root) {
        lv_obj_set_hidden(s_root, true);
    }

    s_done = xSemaphoreCreateBinary();
    if (!s_done ||
        xTaskCreateWithCaps(play_task, "vidplayer", TASK_STACK, NULL, TASK_PRIO, &s_task,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        os_toast("Can't start player");
        if (s_done) {
            vSemaphoreDelete(s_done);
            s_done = NULL;
        }
        s_task = NULL;
        play_video(false);
        if (s_root) {
            lv_obj_clean(s_root);
            show_picker();
        }
        return;
    }
    os_toast("SELECT pause  LEFT/RIGHT skip  CANCEL list");
#endif
}

// From on_exit / HOME: wait for the worker. From CANCEL while playing: just
// signal — the worker posts back_to_list when it finishes (don't block OS).
static void stop_play(bool wait)
{
    if (!s_task) {
        return;
    }
    s_quit = true;
    s_paused = false;
    s_skip = 0;
    if (!wait) {
        s_back_to_list = true;
        return;
    }
    s_back_to_list = false;
    if (s_done && xSemaphoreTake(s_done, pdMS_TO_TICKS(3000)) != pdTRUE) {
        ESP_LOGW(TAG, "play task did not stop");
    }
    s_task = NULL;
    if (s_done) {
        vSemaphoreDelete(s_done);
        s_done = NULL;
    }
    play_video(false);
}

static void show_picker(void)
{
    s_list = NULL;
    s_msg = s_hint = NULL;
    s_nclips = 0;

    bsp_sd_info_t in;
    bsp_sd_get_info(&in);
    if (in.state != BSP_SD_MOUNTED) {
        message("No microSD card.\nInsert one with clips in /videos.");
        return;
    }
    load_resume();
    scan_dir(VIDEOS_DIR);
    ESP_LOGI(TAG, "picker %d clips in %s", s_nclips, VIDEOS_DIR);
    if (!s_nclips) {
        message("No clips found.\nPut .mjpeg/.mjpg (or a folder of .jpg) in /videos.");
        return;
    }
    s_list = ui_list_create(s_root, 0, OS_ROOT_H - UI_HINT_H, clip_row, NULL);
    ui_list_set_count(s_list, s_nclips);
    int sel = find_clip(s_saved_path);
    if (sel >= 0) {
        ui_list_select(s_list, sel);
    }
    s_hint = ui_hint(s_root, LV_SYMBOL_UP LV_SYMBOL_DOWN " choose   SELECT play   CANCEL exit");
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_task = NULL;
    s_done = NULL;
    s_quit = false;
    s_paused = false;
    s_skip = 0;
    s_back_to_list = false;
    s_play_idx = 0;
    s_play_pos = 0;
    s_resume_pos = 0;
    s_play_path[0] = 0;
    show_picker();
}

static void leave(void)
{
    s_back_to_list = false;
    stop_play(true);
    // Worker already saved on the way out; refresh cache if path known.
    if (s_play_path[0]) {
        save_resume(s_play_path, s_play_pos);
    }
    free_bufs();
    s_root = NULL;
}

static bool on_key(os_key_t key, bool repeat)
{
    if (s_task) {
        if (key == OS_KEY_SELECT && !repeat) {
            s_paused = !s_paused;
            if (s_paused) {
                save_resume(s_play_path, s_play_pos);
                os_toast("Paused");
            } else {
                os_toast("Playing");
            }
            return true;
        }
        if ((key == OS_KEY_LEFT || key == OS_KEY_RIGHT) && !repeat) {
            s_skip = (key == OS_KEY_RIGHT) ? 1 : -1;
            s_paused = false;
            return true;
        }
        if (key == OS_KEY_BACK && !repeat) {
            stop_play(false);   // worker returns to picker (saves resume)
            return true;
        }
        return true;    // swallow while playing (HOME still exits via OS)
    }
    if (s_list && key == OS_KEY_SELECT && !repeat) {
        int i = ui_list_selected(s_list);
        if (i >= 0) {
            start_clip(i);
        }
        return true;
    }
    if (s_list && ui_list_key(s_list, key, repeat)) {
        return true;
    }
    return false;       // CANCEL on picker → exit app
}

const os_app_t app_vidplayer = {
    .id = "vidplayer",
    .name = "Video",
    .symbol = LV_SYMBOL_PLAY,
    .accent = COL_AQUA,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = on_key,
};
