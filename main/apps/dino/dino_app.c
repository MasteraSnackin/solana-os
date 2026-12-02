// Dino: Chrome-offline-style desert runner for the BP26 badge (320×240).
// Full-bleed playfield matching chrome://dino night: charcoal bg, light-grey
// sprites with dark outlines, HI/score top-right, ground line + grit, moon /
// stars / clouds. UP/SELECT jump; DOWN duck / fast-fall; LEFT TOP5.
// Original procedural pixel art (no Chromium spritesheet).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_random.h"
#include "nvs.h"

#include "core/os.h"
#include "core/os_mem.h"
#include "core/theme_battle.h"
#include "core/ui.h"

#define NVS_NS          "dino"
#define NVS_BEST        "best"
#define HI_N            5

/* Full-bleed inside OS root (status bar still OS-owned). */
#define FIELD_W         OS_ROOT_W
#define FIELD_H         OS_ROOT_H
#define GROUND_Y        (FIELD_H - 28)
#define RUNNER_X        28

#define MAX_OBS         8
#define MAX_CLOUDS      5
#define MAX_STARS       18

/* Chrome-like pacing, scaled for OS_TICK_MS=100 via STEPS_PER_TICK≈60 Hz. */
#define STEPS_PER_TICK  6
#define SPEED_START     6.0f
#define SPEED_MAX       13.0f
#define SPEED_ACCEL     0.001f
#define JUMP_V0         (-10.0f)
#define GRAVITY         0.65f
#define SPEED_DROP_K    3.0f
#define PTERO_MIN_SPD   8.5f
#define NIGHT_EVERY     700

#define RUN_H           32
#define RUN_W           28
#define DUCK_H          16
#define DUCK_W          34

/*
 * Night matches reference screenshot (dino-chrome-reference.png):
 *   bg #212123, body #BEBEBE, outline #141214.
 * Day is the classic invert.
 */
#define DAY_BG          0xF7F7F7
#define DAY_FG          0x535353
#define DAY_OUT         0x2A2A2A
#define DAY_CLOUD       0xDADADA
#define NGT_BG          0x212123
#define NGT_FG          0xBEBEBE
#define NGT_OUT         0x141214
#define NGT_CLOUD       0x9A9A9A

#define UI_BOX_BG       T_CREAM
#define UI_BOX_INK      T_INK
#define UI_BOX_EDGE     T_NAVY

typedef enum {
    ST_IDLE = 0,
    ST_PLAY,
    ST_PAUSE,
    ST_OVER,
    ST_SCORES,
} state_t;

typedef enum {
    OBS_CACTUS = 0,
    OBS_PTERO,
} obs_kind_t;

typedef struct {
    bool alive;
    obs_kind_t kind;
    int x;
    int w, h;
    int y;
    int style;
} obs_t;

typedef struct {
    bool alive;
    float x;
    int y;
    int w;
} cloud_t;

typedef struct {
    int x, y;
} star_t;

static lv_obj_t *s_root, *s_hint, *s_canvas, *s_overlay;
static lv_image_dsc_t s_dsc;
static uint16_t *s_fb;
static state_t s_state;

static int s_score;
static int32_t s_best;
static int32_t s_hi[HI_N];
static float s_speed;
static float s_dist;
static int s_spawn_cd;
static int s_anim;
static int s_ground_scroll;
static bool s_night;

static float s_y;
static float s_vy;
static bool s_ducking;
static bool s_down_held;
static bool s_down_seen;
static bool s_on_ground;
static bool s_jumping;
static bool s_speed_drop;
static obs_t s_obs[MAX_OBS];
static cloud_t s_clouds[MAX_CLOUDS];
static star_t s_stars[MAX_STARS];

// ---- colour / blit --------------------------------------------------------

static uint32_t col_bg(void)   { return s_night ? NGT_BG : DAY_BG; }
static uint32_t col_fg(void)   { return s_night ? NGT_FG : DAY_FG; }
static uint32_t col_out(void)  { return s_night ? NGT_OUT : DAY_OUT; }
static uint32_t col_cloud(void){ return s_night ? NGT_CLOUD : DAY_CLOUD; }

static uint16_t color_u16(uint32_t rgb)
{
    return lv_color_to_u16(lv_color_hex(rgb));
}

static void put_px(int x, int y, uint16_t c)
{
    if (!s_fb || x < 0 || y < 0 || x >= FIELD_W || y >= FIELD_H) {
        return;
    }
    s_fb[y * FIELD_W + x] = c;
}

static void fill_rect(int x0, int y0, int w, int h, uint16_t c)
{
    if (!s_fb || w <= 0 || h <= 0) {
        return;
    }
    for (int y = y0; y < y0 + h; y++) {
        if (y < 0 || y >= FIELD_H) {
            continue;
        }
        uint16_t *row = &s_fb[y * FIELD_W];
        for (int x = x0; x < x0 + w; x++) {
            if (x >= 0 && x < FIELD_W) {
                row[x] = c;
            }
        }
    }
}

/* Body + 1px outline (reference: light fill, dark rim on night). */
static void fill_outlined(int x, int y, int w, int h, uint16_t body, uint16_t outline)
{
    fill_rect(x - 1, y - 1, w + 2, h + 2, outline);
    fill_rect(x, y, w, h, body);
}

static void sync_night(void)
{
    s_night = ((s_score / NIGHT_EVERY) % 2) == 1;
}

/* 5×7 block digits — Chrome distance-meter feel. */
static const char *const DIGITS[10] = {
    "011101000110001100011000101110",
    "001000110000100001000010001110",
    "011101000100001011101000001111",
    "011101000100001011100000111110",
    "100011000101111000010000100001",
    "111111000001110000011000101110",
    "011101000011100100011000101110",
    "111110000100010001000100001000",
    "011101000101110100011000101110",
    "011101000110001011110000101110",
};

static void draw_digit5(int x, int y, int d, uint16_t c)
{
    if (d < 0 || d > 9) {
        return;
    }
    const char *p = DIGITS[d];
    for (int row = 0; row < 7; row++) {
        for (int col = 0; col < 5; col++) {
            if (p[row * 5 + col] == '1') {
                put_px(x + col, y + row, c);
            }
        }
    }
}

static void draw_num5(int x, int y, int value, uint16_t c)
{
    if (value < 0) {
        value = 0;
    }
    if (value > 99999) {
        value = 99999;
    }
    int div = 10000;
    for (int i = 0; i < 5; i++) {
        draw_digit5(x + i * 6, y, (value / div) % 10, c);
        div /= 10;
    }
}

static void draw_hi_glyph(int x, int y, uint16_t c)
{
    /* H */
    fill_rect(x, y, 1, 7, c);
    fill_rect(x + 4, y, 1, 7, c);
    fill_rect(x, y + 3, 5, 1, c);
    /* I */
    fill_rect(x + 8, y, 1, 7, c);
}

static void draw_hi_score(void)
{
    uint16_t c = color_u16(col_fg());
    /* Top-right: HI 00000  00000  (reference spacing) */
    int score_w = 5 * 6;
    int hi_w = 12 + 4 + score_w;
    int gap = 10;
    int total = hi_w + gap + score_w;
    int x = FIELD_W - 8 - total;
    int y = 6;
    draw_hi_glyph(x, y, c);
    draw_num5(x + 14, y, (int)s_best, c);
    draw_num5(x + hi_w + gap, y, s_score, c);
}

// ---- scenery --------------------------------------------------------------

static void init_stars(void)
{
    for (int i = 0; i < MAX_STARS; i++) {
        s_stars[i].x = 12 + (int)(esp_random() % (FIELD_W - 24));
        s_stars[i].y = 10 + (int)(esp_random() % (GROUND_Y / 2));
    }
}

static void draw_cross_star(int x, int y, uint16_t c)
{
    put_px(x, y, c);
    put_px(x - 1, y, c);
    put_px(x + 1, y, c);
    put_px(x, y - 1, c);
    put_px(x, y + 1, c);
}

static void draw_crescent_moon(int cx, int cy, uint16_t body, uint16_t bg)
{
    /* Filled circle, then cut with offset circle for crescent. */
    for (int dy = -7; dy <= 7; dy++) {
        for (int dx = -7; dx <= 7; dx++) {
            if (dx * dx + dy * dy <= 49) {
                put_px(cx + dx, cy + dy, body);
            }
        }
    }
    for (int dy = -6; dy <= 6; dy++) {
        for (int dx = -6; dx <= 6; dx++) {
            if (dx * dx + dy * dy <= 36) {
                put_px(cx + dx + 3, cy + dy - 1, bg);
            }
        }
    }
}

static void draw_cloud_outline(int x, int y, int w, uint16_t c)
{
    /* Minimal Chrome cloud: flat base + two bumps, outline only. */
    fill_rect(x + 2, y + 4, w - 4, 1, c);
    fill_rect(x + 1, y + 3, w - 2, 1, c);
    fill_rect(x + 4, y + 1, w / 3, 1, c);
    fill_rect(x + 4, y + 2, w / 3 + 2, 1, c);
    fill_rect(x + w / 2, y, w / 3, 1, c);
    fill_rect(x + w / 2 - 1, y + 1, w / 3 + 2, 1, c);
    put_px(x, y + 3, c);
    put_px(x + w - 1, y + 3, c);
}

static void fill_sky(void)
{
    uint16_t bg = color_u16(col_bg());
    uint16_t fg = color_u16(col_fg());
    uint16_t out = color_u16(col_out());
    uint16_t cloud_c = color_u16(col_cloud());

    fill_rect(0, 0, FIELD_W, FIELD_H, bg);

    if (s_night) {
        for (int i = 0; i < MAX_STARS; i++) {
            int sx = (s_stars[i].x + s_ground_scroll / 20) % FIELD_W;
            draw_cross_star(sx, s_stars[i].y, fg);
        }
        draw_crescent_moon(48, 28, fg, bg);
    }

    for (int i = 0; i < MAX_CLOUDS; i++) {
        if (!s_clouds[i].alive) {
            continue;
        }
        draw_cloud_outline((int)s_clouds[i].x, s_clouds[i].y,
                           s_clouds[i].w, cloud_c);
    }

    /* Single ground line + grit dashes below (reference). */
    fill_rect(0, GROUND_Y, FIELD_W, 1, fg);

    int scroll = s_ground_scroll % 40;
    for (int x = -scroll; x < FIELD_W; x += 8) {
        int pat = ((x + scroll) / 8) & 7;
        int gy = GROUND_Y + 3 + (pat & 3);
        int len = 1 + (pat % 3);
        if ((pat & 1) == 0) {
            fill_rect(x + (pat & 2), gy, len, 1, fg);
        }
        if (pat == 3 || pat == 6) {
            put_px(x + 4, GROUND_Y + 7, out);
        }
    }
}

// ---- sprites --------------------------------------------------------------

static void draw_runner(int feet_x, int feet_y, bool duck, bool jumping, int frame)
{
    uint16_t body = color_u16(col_fg());
    uint16_t out = color_u16(col_out());
    uint16_t bg = color_u16(col_bg());
    int fx = feet_x;
    int fy = feet_y;

    if (duck && !jumping) {
        int top = fy - DUCK_H;
        fill_outlined(fx, top + 5, 24, 8, body, out);
        fill_outlined(fx + 22, top + 1, 12, 10, body, out);
        put_px(fx + 30, top + 3, bg); /* eye */
        fill_outlined(fx - 7, top + 7, 7, 3, body, out);
        if ((frame & 1) == 0) {
            fill_outlined(fx + 6, fy - 2, 4, 2, body, out);
            fill_outlined(fx + 16, fy - 2, 4, 2, body, out);
        } else {
            fill_outlined(fx + 8, fy - 2, 4, 2, body, out);
            fill_outlined(fx + 18, fy - 2, 4, 2, body, out);
        }
        return;
    }

    int top = fy - RUN_H;
    /* torso */
    fill_outlined(fx + 6, top + 12, 12, 12, body, out);
    /* head + snout */
    fill_outlined(fx + 12, top, 13, 11, body, out);
    fill_outlined(fx + 23, top + 3, 6, 4, body, out);
    put_px(fx + 20, top + 3, bg);
    /* small crest */
    fill_outlined(fx + 14, top - 3, 3, 3, body, out);
    fill_outlined(fx + 18, top - 2, 2, 2, body, out);
    /* arm */
    fill_outlined(fx + 3, top + 16, 4, 3, body, out);
    /* tail */
    fill_outlined(fx - 8, top + 16, 14, 3, body, out);
    fill_outlined(fx - 12, top + 13, 5, 4, body, out);

    if (jumping) {
        fill_outlined(fx + 8, fy - 10, 4, 7, body, out);
        fill_outlined(fx + 16, fy - 7, 4, 5, body, out);
    } else if ((frame / 2) & 1) {
        /* run A — front leg up */
        fill_outlined(fx + 8, fy - 12, 4, 10, body, out);
        fill_outlined(fx + 16, fy - 5, 4, 5, body, out);
        fill_outlined(fx + 20, fy - 2, 4, 2, body, out);
    } else {
        /* run B */
        fill_outlined(fx + 8, fy - 5, 4, 5, body, out);
        fill_outlined(fx + 4, fy - 2, 4, 2, body, out);
        fill_outlined(fx + 16, fy - 12, 4, 10, body, out);
    }
}

static void draw_cactus(const obs_t *o)
{
    uint16_t body = color_u16(col_fg());
    uint16_t out = color_u16(col_out());
    int x = o->x;
    int y = o->y;
    int h = o->h;

    /* Thin tall trunk */
    int tw = (o->style >= 2) ? 5 : 4;
    int tx = x + 4;
    fill_outlined(tx, y, tw, h, body, out);

    /* Left arm */
    if (h >= 26) {
        int ay = y + h / 3;
        fill_outlined(x, ay, tx - x + 1, 3, body, out);
        fill_outlined(x, ay - 10, 3, 10, body, out);
    }
    /* Right arm */
    if (h >= 22) {
        int ay = y + h / 2;
        fill_outlined(tx + tw - 1, ay, 8, 3, body, out);
        fill_outlined(tx + tw + 5, ay - 9, 3, 9, body, out);
    }
    /* Optional second thin trunk (cluster) */
    if (o->style >= 3) {
        fill_outlined(x + 14, y + 8, 3, h - 8, body, out);
    }
}

static void draw_ptero(const obs_t *o, int frame)
{
    uint16_t body = color_u16(col_fg());
    uint16_t out = color_u16(col_out());
    uint16_t bg = color_u16(col_bg());
    int x = o->x;
    int y = o->y;
    fill_outlined(x + 10, y + 7, 16, 5, body, out);
    fill_outlined(x + 24, y + 5, 7, 5, body, out);
    put_px(x + 28, y + 6, bg);
    fill_outlined(x + 30, y + 7, 5, 2, body, out);
    if ((frame / 3) & 1) {
        fill_outlined(x, y, 12, 3, body, out);
        fill_outlined(x + 18, y, 12, 3, body, out);
    } else {
        fill_outlined(x, y + 10, 12, 3, body, out);
        fill_outlined(x + 18, y + 10, 12, 3, body, out);
    }
}

static void draw_game_over_glyph(void)
{
    uint16_t c = color_u16(col_fg());
    uint16_t out = color_u16(col_out());
    static const char *msg = "GAME OVER";
    int start = (FIELD_W - (int)strlen(msg) * 8) / 2;
    int y = GROUND_Y / 2 - 24;
    for (int i = 0; msg[i]; i++) {
        if (msg[i] == ' ') {
            continue;
        }
        int x = start + i * 8;
        fill_outlined(x, y, 6, 9, c, out);
    }

    int cx = FIELD_W / 2;
    int cy = y + 30;
    int r = 11;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 >= (r - 1) * (r - 1) && d2 <= r * r) {
                put_px(cx + dx, cy + dy, c);
            }
        }
    }
    for (int row = 0; row < 8; row++) {
        int w = row < 4 ? row + 1 : 8 - row;
        fill_rect(cx - 2, cy - 4 + row, w + 1, 1, c);
    }
}

// ---- hitboxes -------------------------------------------------------------

static void runner_hitbox(int *x, int *y, int *w, int *h)
{
    *x = RUNNER_X;
    if (s_ducking && s_on_ground) {
        *y = (int)s_y - DUCK_H;
        *w = DUCK_W;
        *h = DUCK_H;
    } else {
        *y = (int)s_y - RUN_H;
        *w = RUN_W;
        *h = RUN_H;
    }
}

static bool rects_overlap(int ax, int ay, int aw, int ah,
                          int bx, int by, int bw, int bh)
{
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by;
}

static bool hit_test(void)
{
    int rx, ry, rw, rh;
    runner_hitbox(&rx, &ry, &rw, &rh);
    if (s_ducking && s_on_ground) {
        rx += 3;
        ry += 2;
        rw -= 6;
        rh -= 3;
    } else {
        rx += 3;
        ry += 3;
        rw -= 6;
        rh -= 4;
    }
    if (rw < 4 || rh < 4) {
        return false;
    }
    for (int i = 0; i < MAX_OBS; i++) {
        if (!s_obs[i].alive) {
            continue;
        }
        obs_t *o = &s_obs[i];
        int ox = o->x + 1;
        int oy = o->y + 1;
        int ow = o->w - 2;
        int oh = o->h - 2;
        if (ow < 2 || oh < 2) {
            continue;
        }
        if (rects_overlap(rx, ry, rw, rh, ox, oy, ow, oh)) {
            return true;
        }
    }
    return false;
}

// ---- NVS / high-score board -----------------------------------------------

static void hi_sort_desc(void)
{
    for (int i = 0; i < HI_N - 1; i++) {
        for (int j = i + 1; j < HI_N; j++) {
            if (s_hi[j] > s_hi[i]) {
                int32_t t = s_hi[i];
                s_hi[i] = s_hi[j];
                s_hi[j] = t;
            }
        }
    }
}

static int hi_insert(int32_t score)
{
    if (score <= 0) {
        return 0;
    }
    if (score <= s_hi[HI_N - 1] && s_hi[HI_N - 1] > 0) {
        return 0;
    }
    s_hi[HI_N - 1] = score;
    hi_sort_desc();
    for (int i = 0; i < HI_N; i++) {
        if (s_hi[i] == score) {
            return i + 1;
        }
    }
    return 0;
}

static void prefs_load(void)
{
    s_best = 0;
    memset(s_hi, 0, sizeof(s_hi));
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t v = 0;
    if (nvs_get_i32(h, NVS_BEST, &v) == ESP_OK && v > 0) {
        s_best = v;
    }
    for (int i = 0; i < HI_N; i++) {
        char key[8];
        snprintf(key, sizeof(key), "hs%d", i);
        v = 0;
        if (nvs_get_i32(h, key, &v) == ESP_OK && v > 0) {
            s_hi[i] = v;
        }
    }
    nvs_close(h);
    hi_sort_desc();
    if (s_best > 0 && s_hi[0] == 0) {
        s_hi[0] = s_best;
    }
    if (s_hi[0] > s_best) {
        s_best = s_hi[0];
    }
}

static void prefs_save(void)
{
    if (s_hi[0] > s_best) {
        s_best = s_hi[0];
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, NVS_BEST, s_best);
    for (int i = 0; i < HI_N; i++) {
        char key[8];
        snprintf(key, sizeof(key), "hs%d", i);
        nvs_set_i32(h, key, s_hi[i]);
    }
    nvs_commit(h);
    nvs_close(h);
}

static void best_only_save(void)
{
    if (s_score <= s_best) {
        return;
    }
    s_best = s_score;
    if (s_hi[0] < s_best) {
        hi_insert(s_best);
    }
    prefs_save();
}

// ---- HUD / overlay (menus only — play is canvas-only) ---------------------

static void set_chrome_visible(bool menus)
{
    if (s_hint) {
        lv_obj_set_hidden(s_hint, !menus);
    }
}

static void set_hint(const char *msg)
{
    if (s_hint) {
        battle_set_hint(s_hint, msg);
    }
}

static void overlay_show(bool on, const char *title, const char *sub)
{
    if (!s_overlay) {
        return;
    }
    if (!on) {
        lv_obj_set_hidden(s_overlay, true);
        return;
    }
    lv_obj_set_hidden(s_overlay, false);
    lv_obj_t *t = lv_obj_get_child(s_overlay, 0);
    lv_obj_t *s = lv_obj_get_child(s_overlay, 1);
    if (t) {
        lv_label_set_text(t, title ? title : "");
    }
    if (s) {
        lv_label_set_text(s, sub ? sub : "");
    }
}

static void scores_overlay(void)
{
    char body[96];
    size_t n = 0;
    body[0] = '\0';
    for (int i = 0; i < HI_N; i++) {
        if (s_hi[i] <= 0) {
            n += (size_t)snprintf(body + n, sizeof(body) - n,
                                  "%d.  --\n", i + 1);
        } else {
            n += (size_t)snprintf(body + n, sizeof(body) - n,
                                  "%d.  %ld\n", i + 1, (long)s_hi[i]);
        }
        if (n >= sizeof(body)) {
            break;
        }
    }
    if (n > 0 && body[n - 1] == '\n') {
        body[n - 1] = '\0';
    }
    overlay_show(true, "TOP 5", body);
    set_chrome_visible(true);
    set_hint("SELECT play  CANCEL title");
}

static void ensure_clouds(void)
{
    for (int i = 0; i < MAX_CLOUDS; i++) {
        if (s_clouds[i].alive) {
            continue;
        }
        s_clouds[i].alive = true;
        s_clouds[i].x = (float)(FIELD_W + (int)(esp_random() % 180) + i * 70);
        s_clouds[i].y = 14 + (int)(esp_random() % 40);
        s_clouds[i].w = 24 + (int)(esp_random() % 16);
    }
}

// ---- draw -----------------------------------------------------------------

static void redraw(void)
{
    if (!s_fb) {
        return;
    }

    sync_night();
    fill_sky();

    for (int i = 0; i < MAX_OBS; i++) {
        if (!s_obs[i].alive) {
            continue;
        }
        if (s_obs[i].kind == OBS_CACTUS) {
            draw_cactus(&s_obs[i]);
        } else {
            draw_ptero(&s_obs[i], s_anim);
        }
    }

    draw_runner(RUNNER_X, (int)s_y, s_ducking && s_on_ground, s_jumping, s_anim);
    draw_hi_score();

    if (s_state == ST_OVER) {
        draw_game_over_glyph();
    }

    if (s_canvas) {
        lv_obj_invalidate(s_canvas);
    }
    if (s_root) {
        lv_obj_set_style_bg_color(s_root, lv_color_hex(col_bg()), 0);
    }
}

// ---- game -----------------------------------------------------------------

static void clear_obs(void)
{
    memset(s_obs, 0, sizeof(s_obs));
}

static obs_t *alloc_obs(void)
{
    for (int i = 0; i < MAX_OBS; i++) {
        if (!s_obs[i].alive) {
            return &s_obs[i];
        }
    }
    return NULL;
}

static void spawn_obstacle(void)
{
    obs_t *o = alloc_obs();
    if (!o) {
        return;
    }
    memset(o, 0, sizeof(*o));
    o->alive = true;
    o->x = FIELD_W + 4;

    uint32_t r = esp_random();
    bool want_ptero = (s_speed >= PTERO_MIN_SPD) && ((r % 100) < 32);

    if (want_ptero) {
        o->kind = OBS_PTERO;
        o->w = 36;
        o->h = 18;
        int band = (int)((r >> 8) % 3);
        if (band == 0) {
            o->y = GROUND_Y - 44;
        } else if (band == 1) {
            o->y = GROUND_Y - 28;
        } else {
            o->y = GROUND_Y - 18;
        }
    } else {
        o->kind = OBS_CACTUS;
        int style = (int)(r % 4);
        o->style = style;
        /* Thin tall cacti like the reference */
        if (style == 0) {
            o->w = 14;
            o->h = 28;
        } else if (style == 1) {
            o->w = 16;
            o->h = 36;
        } else if (style == 2) {
            o->w = 18;
            o->h = 42;
        } else {
            o->w = 22;
            o->h = 34;
        }
        o->y = GROUND_Y - o->h;
    }
}

static void idle_overlay(void)
{
    overlay_show(true, "DINO", "SELECT start · LEFT scores");
    set_chrome_visible(true);
    set_hint("UP jump  DOWN duck  LEFT scores  CANCEL exit");
}

static void go_idle(void)
{
    s_state = ST_IDLE;
    s_score = 0;
    s_night = true;     /* title preview matches night reference look */
    s_speed = SPEED_START;
    s_y = (float)GROUND_Y;
    s_vy = 0;
    s_ducking = false;
    s_down_held = false;
    s_on_ground = true;
    s_jumping = false;
    s_speed_drop = false;
    s_anim = 0;
    clear_obs();
    ensure_clouds();
    obs_t *a = alloc_obs();
    if (a) {
        a->alive = true;
        a->kind = OBS_CACTUS;
        a->style = 2;
        a->w = 16;
        a->h = 36;
        a->x = 190;
        a->y = GROUND_Y - a->h;
    }
    obs_t *b = alloc_obs();
    if (b) {
        b->alive = true;
        b->kind = OBS_CACTUS;
        b->style = 1;
        b->w = 14;
        b->h = 42;
        b->x = 250;
        b->y = GROUND_Y - b->h;
    }
    idle_overlay();
    redraw();
}

static void go_scores(void)
{
    s_state = ST_SCORES;
    scores_overlay();
    redraw();
}

static void go_pause(void)
{
    s_state = ST_PAUSE;
    overlay_show(true, "PAUSED", "SELECT resume");
    set_chrome_visible(true);
    set_hint("SELECT resume  CANCEL title");
    redraw();
}

static void resume_play(void)
{
    s_state = ST_PLAY;
    overlay_show(false, NULL, NULL);
    set_chrome_visible(false);
    redraw();
}

static void game_over(void)
{
    s_state = ST_OVER;
    bool is_new = s_score > s_best;
    int rank = hi_insert((int32_t)s_score);
    if (s_score > s_best) {
        s_best = s_score;
    }
    prefs_save();
    overlay_show(false, NULL, NULL);
    set_chrome_visible(true);
    if (is_new) {
        set_hint("NEW HI — SELECT again  LEFT scores");
    } else if (rank > 0) {
        char hint[64];
        snprintf(hint, sizeof(hint),
                 "#%d board — SELECT again  LEFT scores", rank);
        set_hint(hint);
    } else {
        set_hint("SELECT again  LEFT scores  CANCEL exit");
    }
    os_toast("Game over — %d", s_score);
    redraw();
}

static void start_game(void)
{
    s_score = 0;
    s_night = false;
    s_dist = 0;
    s_speed = SPEED_START;
    s_spawn_cd = 40;
    s_anim = 0;
    s_ground_scroll = 0;
    s_y = (float)GROUND_Y;
    s_vy = 0;
    s_ducking = false;
    s_on_ground = true;
    s_jumping = false;
    s_speed_drop = false;
    clear_obs();
    memset(s_clouds, 0, sizeof(s_clouds));
    ensure_clouds();
    init_stars();
    s_state = ST_PLAY;
    overlay_show(false, NULL, NULL);
    set_chrome_visible(false);
    redraw();
}

static void do_jump(void)
{
    if (s_on_ground) {
        s_ducking = false;
        s_vy = JUMP_V0 - (s_speed / 10.0f);
        s_on_ground = false;
        s_jumping = true;
        s_speed_drop = false;
    }
}

static void update_score_from_dist(void)
{
    int next = (int)(s_dist * 0.025f);
    if (next > s_score) {
        s_score = next;
        if (s_score > 99999) {
            s_score = 99999;
        }
    }
}

static void physics_step(void)
{
    if (!s_down_seen) {
        s_down_held = false;
    }

    if (s_jumping && s_down_held) {
        s_speed_drop = true;
        if (s_vy < 1.0f) {
            s_vy = 1.0f;
        }
    }

    s_ducking = s_down_held && s_on_ground && !s_jumping;

    if (!s_on_ground) {
        float dy = s_vy;
        if (s_speed_drop) {
            dy *= SPEED_DROP_K;
        }
        s_y += dy;
        s_vy += GRAVITY;
        if (s_y >= (float)GROUND_Y) {
            s_y = (float)GROUND_Y;
            s_vy = 0;
            s_on_ground = true;
            s_jumping = false;
            s_speed_drop = false;
        }
    }

    if (s_speed < SPEED_MAX) {
        s_speed += SPEED_ACCEL;
        if (s_speed > SPEED_MAX) {
            s_speed = SPEED_MAX;
        }
    }

    int spd_i = (int)(s_speed + 0.5f);
    if (spd_i < 1) {
        spd_i = 1;
    }
    s_ground_scroll += spd_i;
    s_dist += s_speed;
    update_score_from_dist();
    sync_night();

    for (int i = 0; i < MAX_OBS; i++) {
        if (!s_obs[i].alive) {
            continue;
        }
        float ox = (float)s_obs[i].x - s_speed;
        if (s_obs[i].kind == OBS_PTERO) {
            ox -= 0.8f;
        }
        s_obs[i].x = (int)ox;
        if (s_obs[i].x + s_obs[i].w < -8) {
            s_obs[i].alive = false;
        }
    }

    for (int i = 0; i < MAX_CLOUDS; i++) {
        if (!s_clouds[i].alive) {
            continue;
        }
        s_clouds[i].x -= s_speed * 0.2f;
        if (s_clouds[i].x + s_clouds[i].w < -4) {
            s_clouds[i].alive = false;
        }
    }
    ensure_clouds();

    if (s_spawn_cd > 0) {
        s_spawn_cd--;
    } else {
        spawn_obstacle();
        int gap = 55 - (int)((s_speed - SPEED_START) * 3.0f);
        if (gap < 28) {
            gap = 28;
        }
        s_spawn_cd = gap + (int)(esp_random() % 20);
    }
}

static void step(void)
{
    for (int s = 0; s < STEPS_PER_TICK; s++) {
        physics_step();
        if (hit_test()) {
            s_down_seen = false;
            game_over();
            return;
        }
    }
    s_down_seen = false;
    s_anim++;
    redraw();
}

// ---- lifecycle ------------------------------------------------------------

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_state = ST_IDLE;
    s_score = 0;
    s_night = true;
    s_fb = NULL;
    s_canvas = NULL;
    s_overlay = NULL;
    s_down_held = false;
    memset(s_clouds, 0, sizeof(s_clouds));

    prefs_load();
    init_stars();

    /* Flat charcoal stage — no battle stripe / title during desert. */
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(NGT_BG), 0);

    size_t bytes = (size_t)FIELD_W * FIELD_H * 2;
    s_fb = heap_caps_malloc(bytes, os_mem_bulk_caps());
    if (!s_fb) {
        s_fb = malloc(bytes);
    }
    if (!s_fb) {
        battle_label(root, &sol_font_14, T_RED, "Not enough memory");
        s_hint = battle_hint(root, "CANCEL exit");
        return;
    }

    memset(&s_dsc, 0, sizeof(s_dsc));
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = FIELD_W;
    s_dsc.header.h = FIELD_H;
    s_dsc.header.stride = FIELD_W * 2;
    s_dsc.data_size = (uint32_t)bytes;
    s_dsc.data = (const uint8_t *)s_fb;

    s_canvas = lv_image_create(root);
    lv_image_set_src(s_canvas, &s_dsc);
    lv_obj_set_pos(s_canvas, 0, 0);

    s_overlay = lv_obj_create(root);
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, FIELD_W - 48, 96);
    lv_obj_set_pos(s_overlay, 24, (FIELD_H - 96) / 2);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(UI_BOX_BG), 0);
    lv_obj_set_style_border_width(s_overlay, 3, 0);
    lv_obj_set_style_border_color(s_overlay, lv_color_hex(UI_BOX_EDGE), 0);
    lv_obj_set_style_radius(s_overlay, 6, 0);
    lv_obj_set_scrollable(s_overlay, false);
    lv_obj_t *ot = battle_label(s_overlay, &sol_font_20, UI_BOX_INK, "");
    lv_obj_set_width(ot, FIELD_W - 48);
    lv_obj_set_style_text_align(ot, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ot, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_t *os = battle_label(s_overlay, &sol_mono_12, T_BLUE, "");
    lv_obj_set_width(os, FIELD_W - 48);
    lv_obj_set_style_text_align(os, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(os, LV_ALIGN_BOTTOM_MID, 0, -4);

    s_hint = battle_hint(root, "");
    go_idle();
}

static void leave(void)
{
    free(s_fb);
    s_fb = NULL;
    s_root = NULL;
    s_hint = NULL;
    s_canvas = NULL;
    s_overlay = NULL;
}

static void on_tick(void)
{
    if (s_state != ST_PLAY) {
        return;
    }
    step();
}

static bool on_key(os_key_t k, bool repeat)
{
    if (s_state == ST_PLAY && k == OS_KEY_DOWN) {
        s_down_held = true;
        s_down_seen = true;
        return true;
    }

    if (repeat) {
        return true;
    }

    if (s_state == ST_IDLE) {
        if (k == OS_KEY_SELECT || k == OS_KEY_UP) {
            start_game();
            if (k == OS_KEY_UP) {
                do_jump();
            }
            return true;
        }
        if (k == OS_KEY_LEFT) {
            go_scores();
            return true;
        }
        if (k == OS_KEY_BACK) {
            return false;
        }
        return true;
    }

    if (s_state == ST_SCORES) {
        if (k == OS_KEY_SELECT || k == OS_KEY_UP) {
            start_game();
            if (k == OS_KEY_UP) {
                do_jump();
            }
            return true;
        }
        if (k == OS_KEY_BACK || k == OS_KEY_LEFT) {
            go_idle();
            return true;
        }
        return true;
    }

    if (s_state == ST_OVER) {
        if (k == OS_KEY_SELECT || k == OS_KEY_UP) {
            start_game();
            if (k == OS_KEY_UP) {
                do_jump();
            }
            return true;
        }
        if (k == OS_KEY_LEFT) {
            go_scores();
            return true;
        }
        if (k == OS_KEY_BACK) {
            return false;
        }
        return true;
    }

    if (s_state == ST_PAUSE) {
        if (k == OS_KEY_SELECT) {
            resume_play();
            return true;
        }
        if (k == OS_KEY_BACK) {
            best_only_save();
            go_idle();
            return true;
        }
        return true;
    }

    if (s_state == ST_PLAY) {
        if (k == OS_KEY_BACK) {
            s_down_held = false;
            go_pause();
            return true;
        }
        if (k == OS_KEY_LEFT) {
            /* TOP5 without leaving run: pause into board */
            s_down_held = false;
            go_scores();
            return true;
        }
        if (k == OS_KEY_UP || k == OS_KEY_SELECT) {
            s_down_held = false;
            s_ducking = false;
            do_jump();
            return true;
        }
        return true;
    }

    return false;
}

const os_app_t app_dino = {
    .id = "dino",
    .name = "Dino",
    .symbol = LV_SYMBOL_PLAY,
    .accent = 0xBEBEBE,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = on_key,
    .on_tick = on_tick,
};
