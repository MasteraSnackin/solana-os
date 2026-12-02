// Dino: Chrome-offline-style desert runner for the BP26 badge (320×240).
// Auto-run; UP/SELECT jump; DOWN duck (hold) / fast-fall in air; CANCEL pause.
// Grey desert playfield, pixel T-Rex / cactus / pterodactyl, HI top-right,
// ground line + dots + clouds, score-driven speed, night invert @ 700.
// TOP-5 board in NVS. Original procedural pixel art (no Chromium spritesheet).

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

#define HUD_H           20
#define FIELD_W         320
#define FIELD_H         168
#define GROUND_Y        (FIELD_H - 18)
#define RUNNER_X        36

#define MAX_OBS         8
#define MAX_CLOUDS      4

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

#define RUN_H           28
#define RUN_W           24
#define DUCK_H          14
#define DUCK_W          30

/* Chrome offline grey desert (day) / inverted (night). */
#define DAY_BG          0xF7F7F7
#define DAY_FG          0x535353
#define DAY_CLOUD       0xDADADA
#define NGT_BG          0x1A1A1A
#define NGT_FG          0xACACAC
#define NGT_CLOUD       0x3A3A3A

#define UI_TITLE        T_ORANGE
#define UI_SCORE        T_RED
#define UI_BEST         T_BLUE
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
    int style;          /* cactus size / cluster hint */
} obs_t;

typedef struct {
    bool alive;
    float x;
    int y;
    int w;
} cloud_t;

static lv_obj_t *s_root, *s_title, *s_score_lab, *s_best_lab, *s_hint;
static lv_obj_t *s_canvas, *s_overlay;
static lv_image_dsc_t s_dsc;
static uint16_t *s_fb;
static state_t s_state;

static int s_score;
static int32_t s_best;
static int32_t s_hi[HI_N];
static float s_speed;
static float s_dist;            /* Chrome-style distance accumulator */
static int s_spawn_cd;          /* substeps until next obstacle */
static int s_anim;
static int s_ground_scroll;
static bool s_night;

static float s_y;               /* runner feet Y */
static float s_vy;
static bool s_ducking;
static bool s_down_held;
static bool s_down_seen;
static bool s_on_ground;
static bool s_jumping;
static bool s_speed_drop;       /* DOWN mid-air → fast fall */
static obs_t s_obs[MAX_OBS];
static cloud_t s_clouds[MAX_CLOUDS];

// ---- colour / blit --------------------------------------------------------

static uint32_t ink(void)
{
    return s_night ? NGT_FG : DAY_FG;
}

static uint32_t paper(void)
{
    return s_night ? NGT_BG : DAY_BG;
}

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

static void sync_night(void)
{
    s_night = ((s_score / NIGHT_EVERY) % 2) == 1;
}

/* Tiny 3×5 digits for Chrome-like HI / score on the playfield. */
static const char *const DIGITS[10] = {
    "111101101101111",
    "010010010010010",
    "111001111100111",
    "111001111001111",
    "101101111001001",
    "111100111001111",
    "111100111101111",
    "111001001001001",
    "111101111101111",
    "111101111001111",
};

static void draw_digit(int x, int y, int d, uint16_t c)
{
    if (d < 0 || d > 9) {
        return;
    }
    const char *p = DIGITS[d];
    for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 3; col++) {
            if (p[row * 3 + col] == '1') {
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
        draw_digit(x + i * 4, y, (value / div) % 10, c);
        div /= 10;
    }
}

static void draw_hi_score(void)
{
    uint16_t c = color_u16(ink());
    /* "HI" glyph + best, then current — top-right like Chrome */
    int x = FIELD_W - 4 - (5 * 4) - 4 - (2 * 4) - 8 - (5 * 4);
    /* H */
    fill_rect(x, 4, 1, 5, c);
    fill_rect(x + 2, 4, 1, 5, c);
    fill_rect(x, 6, 3, 1, c);
    x += 5;
    /* I */
    fill_rect(x, 4, 1, 5, c);
    x += 6;
    draw_num5(x, 4, (int)s_best, c);
    x += 5 * 4 + 8;
    draw_num5(x, 4, s_score, c);
}

// ---- scenery --------------------------------------------------------------

static void fill_sky(void)
{
    uint16_t bg = color_u16(paper());
    uint16_t fg = color_u16(ink());
    uint16_t cloud_c = color_u16(s_night ? NGT_CLOUD : DAY_CLOUD);

    fill_rect(0, 0, FIELD_W, FIELD_H, bg);

    /* Clouds — cheap rounded blobs */
    for (int i = 0; i < MAX_CLOUDS; i++) {
        if (!s_clouds[i].alive) {
            continue;
        }
        int cx = (int)s_clouds[i].x;
        int cy = s_clouds[i].y;
        int cw = s_clouds[i].w;
        fill_rect(cx, cy + 2, cw, 4, cloud_c);
        fill_rect(cx + 4, cy, cw - 8, 3, cloud_c);
        fill_rect(cx + 2, cy + 5, cw - 4, 2, cloud_c);
    }

    /* Ground strip + horizon line */
    fill_rect(0, GROUND_Y, FIELD_W, FIELD_H - GROUND_Y, bg);
    fill_rect(0, GROUND_Y, FIELD_W, 1, fg);

    /* Scrolling ground dots / bumps (Chrome horizon texture feel) */
    int scroll = s_ground_scroll % 48;
    for (int x = -scroll; x < FIELD_W; x += 12) {
        int pattern = ((x + scroll) / 12) & 3;
        if (pattern == 0) {
            put_px(x + 2, GROUND_Y + 4, fg);
            put_px(x + 5, GROUND_Y + 7, fg);
        } else if (pattern == 1) {
            fill_rect(x + 1, GROUND_Y + 1, 2, 1, fg);
            put_px(x + 6, GROUND_Y + 5, fg);
        } else if (pattern == 2) {
            put_px(x + 3, GROUND_Y + 3, fg);
            put_px(x + 8, GROUND_Y + 6, fg);
            put_px(x + 4, GROUND_Y + 9, fg);
        } else {
            fill_rect(x, GROUND_Y + 2, 3, 1, fg);
            put_px(x + 7, GROUND_Y + 8, fg);
        }
    }
}

// ---- sprites (procedural; genre silhouette, not Chromium sheet) -----------

static void draw_runner(int feet_x, int feet_y, bool duck, bool jumping, int frame)
{
    uint16_t c = color_u16(ink());
    int fx = feet_x;
    int fy = feet_y;

    if (duck && !jumping) {
        int top = fy - DUCK_H;
        /* long body + forward head */
        fill_rect(fx, top + 4, 22, 8, c);
        fill_rect(fx + 20, top + 1, 10, 9, c);
        put_px(fx + 27, top + 3, color_u16(paper())); /* eye cutout */
        /* stub legs */
        if ((frame & 1) == 0) {
            fill_rect(fx + 4, fy - 2, 4, 2, c);
            fill_rect(fx + 14, fy - 2, 4, 2, c);
        } else {
            fill_rect(fx + 6, fy - 2, 4, 2, c);
            fill_rect(fx + 16, fy - 2, 4, 2, c);
        }
        /* short tail */
        fill_rect(fx - 6, top + 6, 6, 3, c);
        return;
    }

    int top = fy - RUN_H;
    /* torso */
    fill_rect(fx + 4, top + 10, 12, 12, c);
    /* head + snout */
    fill_rect(fx + 10, top, 12, 10, c);
    fill_rect(fx + 20, top + 3, 5, 4, c);
    put_px(fx + 18, top + 3, color_u16(paper()));
    /* crest */
    fill_rect(fx + 12, top - 2, 3, 2, c);
    fill_rect(fx + 16, top - 1, 2, 1, c);
    /* arm */
    fill_rect(fx + 2, top + 14, 4, 3, c);
    /* tail */
    fill_rect(fx - 8, top + 14, 12, 3, c);
    fill_rect(fx - 12, top + 12, 5, 3, c);

    if (jumping) {
        /* tucked mid-air legs */
        fill_rect(fx + 6, fy - 8, 4, 6, c);
        fill_rect(fx + 14, fy - 6, 4, 4, c);
    } else if ((frame / 2) & 1) {
        fill_rect(fx + 6, fy - 8, 4, 8, c);
        fill_rect(fx + 14, fy - 4, 4, 4, c);
        fill_rect(fx + 18, fy - 2, 3, 2, c);
    } else {
        fill_rect(fx + 6, fy - 4, 4, 4, c);
        fill_rect(fx + 2, fy - 2, 4, 2, c);
        fill_rect(fx + 14, fy - 8, 4, 8, c);
    }
}

static void draw_cactus(const obs_t *o)
{
    uint16_t c = color_u16(ink());
    int x = o->x;
    int y = o->y;
    int w = o->w;
    int h = o->h;

    /* trunk */
    int tw = (w >= 18) ? 6 : 4;
    int tx = x + (w - tw) / 2;
    fill_rect(tx, y, tw, h, c);

    if (h >= 24) {
        /* left arm */
        fill_rect(x, y + h / 3, tx - x + 1, 3, c);
        fill_rect(x, y + h / 3 - 8, 3, 8, c);
    }
    if (h >= 30 || w >= 16) {
        /* right arm */
        fill_rect(tx + tw - 1, y + h / 2, x + w - (tx + tw) + 1, 3, c);
        fill_rect(x + w - 3, y + h / 2 - 7, 3, 7, c);
    }
    /* cluster second trunk */
    if (o->style >= 2) {
        int tx2 = x + w - tw;
        fill_rect(tx2, y + 6, tw - 1, h - 6, c);
    }
}

static void draw_ptero(const obs_t *o, int frame)
{
    uint16_t c = color_u16(ink());
    int x = o->x;
    int y = o->y;
    /* body + head */
    fill_rect(x + 10, y + 6, 16, 5, c);
    fill_rect(x + 24, y + 5, 6, 4, c);
    put_px(x + 28, y + 6, color_u16(paper()));
    /* beak */
    fill_rect(x + 30, y + 7, 4, 2, c);
    /* wings */
    if ((frame / 3) & 1) {
        fill_rect(x, y + 1, 12, 3, c);
        fill_rect(x + 2, y - 1, 8, 2, c);
        fill_rect(x + 18, y + 1, 12, 3, c);
        fill_rect(x + 20, y - 1, 8, 2, c);
    } else {
        fill_rect(x, y + 8, 12, 3, c);
        fill_rect(x + 2, y + 11, 8, 2, c);
        fill_rect(x + 18, y + 8, 12, 3, c);
        fill_rect(x + 20, y + 11, 8, 2, c);
    }
}

static void draw_game_over_glyph(void)
{
    uint16_t c = color_u16(ink());
    /* "G A M E  O V E R" — spaced caps via 3×5 where easy; block letters */
    static const char *msg = "GAME OVER";
    int start = (FIELD_W - (int)strlen(msg) * 8) / 2;
    int y = GROUND_Y / 2 - 20;
    for (int i = 0; msg[i]; i++) {
        char ch = msg[i];
        int x = start + i * 8;
        if (ch == ' ') {
            continue;
        }
        /* crude filled letter boxes with cutouts for readability */
        fill_rect(x, y, 6, 9, c);
        /* eye-holes for a stencil feel */
        if (ch == 'A' || ch == 'O' || ch == 'R' || ch == 'P' || ch == 'D' ||
            ch == 'B' || ch == 'Q') {
            fill_rect(x + 2, y + 2, 2, 2, color_u16(paper()));
        }
        if (ch == 'E' || ch == 'F') {
            fill_rect(x + 3, y + 2, 2, 1, color_u16(paper()));
            fill_rect(x + 3, y + 4, 2, 1, color_u16(paper()));
            fill_rect(x + 3, y + 6, 2, 1, color_u16(paper()));
        }
        if (ch == 'G') {
            fill_rect(x + 3, y + 2, 2, 2, color_u16(paper()));
            fill_rect(x + 3, y + 5, 1, 2, c);
        }
        if (ch == 'M' || ch == 'V' || ch == 'W' || ch == 'N') {
            fill_rect(x + 2, y + 3, 2, 4, color_u16(paper()));
        }
    }

    /* Restart glyph — circle + play triangle (Chrome restart icon feel) */
    int cx = FIELD_W / 2;
    int cy = y + 28;
    int r = 10;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 >= (r - 1) * (r - 1) && d2 <= r * r) {
                put_px(cx + dx, cy + dy, c);
            }
        }
    }
    /* triangle pointing right */
    for (int row = 0; row < 8; row++) {
        int w = row < 4 ? row + 1 : 8 - row;
        fill_rect(cx - 2, cy - 4 + row, w + 1, 1, c);
    }
}

// ---- hitboxes -------------------------------------------------------------

/*
 * Standing ~24×28; duck ~30×14 from feet. Fairness shrink applied in hit_test.
 * High ptero sits in standing head-zone only so a crouch clears it.
 */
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

// ---- HUD / overlay --------------------------------------------------------

static void refresh_hud(void)
{
    /* Canvas draws HI/score Chrome-style; labels mirror for accessibility */
    if (s_score_lab) {
        lv_label_set_text_fmt(s_score_lab, "%05d", s_score);
    }
    if (s_best_lab) {
        lv_label_set_text_fmt(s_best_lab, "HI %05ld", (long)s_best);
    }
}

static void set_hint(const char *msg)
{
    battle_set_hint(s_hint, msg);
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
    set_hint("SELECT play  CANCEL title");
}

static void ensure_clouds(void)
{
    for (int i = 0; i < MAX_CLOUDS; i++) {
        if (s_clouds[i].alive) {
            continue;
        }
        s_clouds[i].alive = true;
        s_clouds[i].x = (float)(FIELD_W + (int)(esp_random() % 200) + i * 80);
        s_clouds[i].y = 10 + (int)(esp_random() % 36);
        s_clouds[i].w = 22 + (int)(esp_random() % 18);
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
        lv_obj_set_style_bg_color(s_root, lv_color_hex(paper()), 0);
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
        o->w = 34;
        o->h = 18;
        /*
         * Bands vs hitboxes (after shrink):
         *   stand ≈ [GROUND_Y-25, GROUND_Y), duck ≈ [GROUND_Y-12, GROUND_Y).
         * High: duck clears / stand hits. Mid+low: jump.
         */
        int band = (int)((r >> 8) % 3);
        if (band == 0) {
            o->y = GROUND_Y - 40;       /* high — duck */
        } else if (band == 1) {
            o->y = GROUND_Y - 26;       /* mid — jump */
        } else {
            o->y = GROUND_Y - 18;       /* low — jump */
        }
    } else {
        o->kind = OBS_CACTUS;
        int style = (int)(r % 4);
        o->style = style;
        if (style == 0) {
            o->w = 10;
            o->h = 20;
        } else if (style == 1) {
            o->w = 14;
            o->h = 28;
        } else if (style == 2) {
            o->w = 22;
            o->h = 26;                 /* cluster-ish */
        } else {
            o->w = 16;
            o->h = 34;
        }
        o->y = GROUND_Y - o->h;
    }
}

static void idle_overlay(void)
{
    overlay_show(true, "DINO", "SELECT start · LEFT scores");
    set_hint("UP jump  DOWN duck  LEFT scores  CANCEL exit");
}

static void go_idle(void)
{
    s_state = ST_IDLE;
    s_score = 0;
    s_night = false;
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
        a->style = 1;
        a->w = 14;
        a->h = 28;
        a->x = 200;
        a->y = GROUND_Y - a->h;
    }
    obs_t *b = alloc_obs();
    if (b) {
        b->alive = true;
        b->kind = OBS_PTERO;
        b->w = 34;
        b->h = 18;
        b->x = 260;
        b->y = GROUND_Y - 40;
    }
    refresh_hud();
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
    set_hint("SELECT resume  CANCEL title");
    redraw();
}

static void resume_play(void)
{
    s_state = ST_PLAY;
    overlay_show(false, NULL, NULL);
    set_hint("UP jump  DOWN duck  CANCEL pause");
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
    refresh_hud();
    /* Canvas draws GAME OVER + restart glyph (Chrome-style); no cream box. */
    overlay_show(false, NULL, NULL);
    if (is_new) {
        set_hint("NEW HI — SELECT again  LEFT scores  CANCEL exit");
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
    s_state = ST_PLAY;
    refresh_hud();
    overlay_show(false, NULL, NULL);
    set_hint("UP jump  DOWN duck  CANCEL pause");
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
    /* Chrome DistanceMeter-ish: ~0.025 score per distance pixel */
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
        /* Cancel ascent and slam down (Chrome speed-drop). */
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
        /* pterodactyls drift a hair faster */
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
    refresh_hud();
    redraw();
}

// ---- lifecycle ------------------------------------------------------------

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_state = ST_IDLE;
    s_score = 0;
    s_night = false;
    s_fb = NULL;
    s_canvas = NULL;
    s_overlay = NULL;
    s_down_held = false;
    memset(s_clouds, 0, sizeof(s_clouds));

    prefs_load();

    battle_paint_stage(root);

    s_title = battle_label(root, &sol_font_20, UI_TITLE, "Dino");
    lv_obj_set_pos(s_title, 8, 1);

    s_score_lab = battle_label(root, &sol_mono_12, UI_SCORE, "");
    lv_obj_set_pos(s_score_lab, 130, 5);

    s_best_lab = battle_label(root, &sol_mono_12, UI_BEST, "");
    lv_obj_set_pos(s_best_lab, 210, 5);
    refresh_hud();

    {
        const int sy = HUD_H - 3;
        lv_obj_t *a = lv_obj_create(root);
        lv_obj_remove_style_all(a);
        lv_obj_set_size(a, 100, 3);
        lv_obj_set_pos(a, 8, sy);
        lv_obj_set_style_bg_opa(a, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(a, lv_color_hex(UI_TITLE), 0);
        lv_obj_t *b = lv_obj_create(root);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 100, 3);
        lv_obj_set_pos(b, 110, sy);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(UI_SCORE), 0);
        lv_obj_t *c = lv_obj_create(root);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, 100, 3);
        lv_obj_set_pos(c, 212, sy);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(UI_BEST), 0);
    }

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

    int gy = HUD_H;

    s_canvas = lv_image_create(root);
    lv_image_set_src(s_canvas, &s_dsc);
    lv_obj_set_pos(s_canvas, 0, gy);

    s_overlay = lv_obj_create(root);
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, FIELD_W - 48, 96);
    lv_obj_set_pos(s_overlay, 24, gy + (FIELD_H - 96) / 2);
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
    lv_obj_t *os = battle_label(s_overlay, &sol_mono_12, UI_BEST, "");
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
    s_title = NULL;
    s_score_lab = NULL;
    s_best_lab = NULL;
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
    .accent = T_ORANGE,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = on_key,
    .on_tick = on_tick,
};
