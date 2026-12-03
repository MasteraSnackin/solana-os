// Original platform climb inspired by Donkey Kong — no franchise art.
// Pocket-battle RGB565 field for the arcade host (ARCADE_FIELD_W×H).

#include "esp_attr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_random.h"
#include "nvs.h"

#include "arcade_games.h"
#include "core/theme_battle.h"

#define NVS_NS   "adkong"
#define NVS_BEST "best"

#define MAX_BAR  8
#define MAX_PLAT 5
#define MAX_LAD  8
#define PW       10
#define PH       12
#define BW       8
#define BH       8
#define GRAV     2
#define JUMP_V  (-11)

typedef enum { ST_IDLE = 0, ST_PLAY, ST_PAUSE, ST_OVER } state_t;

typedef struct {
    int x0, x1, y;   /* horizontal platform (y = top) */
    int slope;       /* pixels drop across width (positive = down to right) */
} plat_t;

typedef struct {
    int x, y0, y1;   /* vertical ladder */
} lad_t;

typedef struct {
    bool on;
    int x, y;
    int vx;
    int plat;
} bar_t;

static state_t s_st;
static int s_score, s_best, s_lives, s_level, s_tick, s_spawn_cd;
static int s_px, s_py, s_pvy;
static bool s_on_ground, s_on_ladder, s_jumping, s_facing;
static EXT_RAM_BSS_ATTR plat_t s_plat[MAX_PLAT];
static EXT_RAM_BSS_ATTR lad_t s_lad[MAX_LAD];
static int s_nplat, s_nlad;
static EXT_RAM_BSS_ATTR bar_t s_bar[MAX_BAR];
static char s_hud[40], s_hint[48];
static uint32_t s_rng;

static uint32_t rnd(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return s_rng;
}

static uint16_t color_u16(uint32_t rgb)
{
    return lv_color_to_u16(lv_color_hex(rgb));
}

static void fill_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    if (!fb || w <= 0 || h <= 0) {
        return;
    }
    for (int yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= ARCADE_FIELD_H) {
            continue;
        }
        uint16_t *row = &fb[yy * ARCADE_FIELD_W];
        for (int xx = x; xx < x + w; xx++) {
            if (xx >= 0 && xx < ARCADE_FIELD_W) {
                row[xx] = c;
            }
        }
    }
}

static void best_load(void)
{
    s_best = 0;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t v = 0;
    if (nvs_get_i32(h, NVS_BEST, &v) == ESP_OK && v > 0) {
        s_best = (int)v;
    }
    nvs_close(h);
}

static void best_save(void)
{
    if (s_score <= s_best) {
        return;
    }
    s_best = s_score;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, NVS_BEST, (int32_t)s_best);
    nvs_commit(h);
    nvs_close(h);
}

static int plat_y_at(const plat_t *p, int x)
{
    int w = p->x1 - p->x0;
    if (w <= 0) {
        return p->y;
    }
    return p->y + (p->slope * (x - p->x0)) / w;
}

static void build_level(void)
{
    /* 5 sloping girders + ladders. Alternating slope direction. */
    s_nplat = 5;
    s_plat[0] = (plat_t){16, 304, 150, 10};
    s_plat[1] = (plat_t){16, 304, 118, -10};
    s_plat[2] = (plat_t){16, 304, 86, 10};
    s_plat[3] = (plat_t){16, 304, 54, -10};
    s_plat[4] = (plat_t){80, 240, 22, 0}; /* top goal */

    s_nlad = 6;
    s_lad[0] = (lad_t){280, plat_y_at(&s_plat[1], 280), plat_y_at(&s_plat[0], 280)};
    s_lad[1] = (lad_t){40, plat_y_at(&s_plat[2], 40), plat_y_at(&s_plat[1], 40)};
    s_lad[2] = (lad_t){260, plat_y_at(&s_plat[3], 260), plat_y_at(&s_plat[2], 260)};
    s_lad[3] = (lad_t){60, plat_y_at(&s_plat[4], 60) + 8, plat_y_at(&s_plat[3], 60)};
    s_lad[4] = (lad_t){160, plat_y_at(&s_plat[2], 160), plat_y_at(&s_plat[1], 160)};
    s_lad[5] = (lad_t){200, plat_y_at(&s_plat[4], 200) + 4, plat_y_at(&s_plat[3], 200)};
}

static void clear_bars(void)
{
    memset(s_bar, 0, sizeof(s_bar));
}

static void spawn_player(void)
{
    s_px = 30;
    s_py = plat_y_at(&s_plat[0], s_px) - PH;
    s_pvy = 0;
    s_on_ground = true;
    s_on_ladder = false;
    s_jumping = false;
    s_facing = true;
}

static void start_play(void)
{
    s_score = 0;
    s_lives = 3;
    s_level = 1;
    s_tick = 0;
    s_spawn_cd = 15;
    build_level();
    clear_bars();
    spawn_player();
    s_st = ST_PLAY;
}

static void die_player(void)
{
    s_lives--;
    clear_bars();
    if (s_lives <= 0) {
        best_save();
        s_st = ST_OVER;
    } else {
        spawn_player();
        s_spawn_cd = 20;
    }
}

static bool on_ladder_at(int x, int y, int *li)
{
    int cx = x + PW / 2;
    int fy = y + PH;
    for (int i = 0; i < s_nlad; i++) {
        lad_t *l = &s_lad[i];
        if (cx >= l->x - 4 && cx <= l->x + 8 && fy >= l->y0 - 2 && y <= l->y1 + 2) {
            if (li) {
                *li = i;
            }
            return true;
        }
    }
    return false;
}

static bool stand_on_plat(int x, int feet_y, int *out_y, int *pi)
{
    for (int i = 0; i < s_nplat; i++) {
        plat_t *p = &s_plat[i];
        if (x + PW < p->x0 || x > p->x1) {
            continue;
        }
        int py = plat_y_at(p, x + PW / 2);
        if (feet_y >= py - 3 && feet_y <= py + 4) {
            if (out_y) {
                *out_y = py;
            }
            if (pi) {
                *pi = i;
            }
            return true;
        }
    }
    return false;
}

static void try_jump(void)
{
    if (s_on_ground && !s_on_ladder) {
        s_pvy = JUMP_V;
        s_on_ground = false;
        s_jumping = true;
    }
}

static void spawn_barrel(void)
{
    for (int i = 0; i < MAX_BAR; i++) {
        if (!s_bar[i].on) {
            s_bar[i].on = true;
            s_bar[i].plat = s_nplat - 2; /* near top girder */
            int pi = s_bar[i].plat;
            s_bar[i].x = (s_plat[pi].slope >= 0) ? s_plat[pi].x0 + 8 : s_plat[pi].x1 - BW - 8;
            s_bar[i].y = plat_y_at(&s_plat[pi], s_bar[i].x) - BH;
            s_bar[i].vx = (s_plat[pi].slope >= 0) ? 3 : -3;
            return;
        }
    }
}

static void tick_barrels(void)
{
    for (int i = 0; i < MAX_BAR; i++) {
        bar_t *b = &s_bar[i];
        if (!b->on) {
            continue;
        }
        b->x += b->vx;
        int pi = b->plat;
        if (pi < 0 || pi >= s_nplat) {
            b->on = false;
            continue;
        }
        plat_t *p = &s_plat[pi];
        /* Fall at ends. */
        if (b->x < p->x0 - 2 || b->x + BW > p->x1 + 2) {
            b->plat--;
            if (b->plat < 0) {
                b->on = false;
                continue;
            }
            p = &s_plat[b->plat];
            b->vx = (p->slope >= 0) ? 3 + s_level / 2 : -(3 + s_level / 2);
            if (b->x < p->x0) {
                b->x = p->x0;
            }
            if (b->x + BW > p->x1) {
                b->x = p->x1 - BW;
            }
        }
        b->y = plat_y_at(p, b->x + BW / 2) - BH;

        if (b->x + BW > s_px && b->x < s_px + PW && b->y + BH > s_py && b->y < s_py + PH) {
            die_player();
            return;
        }
    }
}

static void tick_play(void)
{
    s_tick++;
    if (s_spawn_cd > 0) {
        s_spawn_cd--;
    } else {
        spawn_barrel();
        s_spawn_cd = 22 - s_level * 2 + (int)(rnd() % 5u);
        if (s_spawn_cd < 10) {
            s_spawn_cd = 10;
        }
    }

    int li = -1;
    bool near_lad = on_ladder_at(s_px, s_py, &li);

    if (s_on_ladder) {
        if (!near_lad) {
            s_on_ladder = false;
        }
    }

    if (!s_on_ladder) {
        s_pvy += GRAV;
        if (s_pvy > 10) {
            s_pvy = 10;
        }
        s_py += s_pvy;
        int feet = s_py + PH;
        int gy = 0, pi = 0;
        if (s_pvy >= 0 && stand_on_plat(s_px, feet, &gy, &pi)) {
            s_py = gy - PH;
            s_pvy = 0;
            s_on_ground = true;
            s_jumping = false;
        } else {
            s_on_ground = false;
        }
        if (s_py > ARCADE_FIELD_H) {
            die_player();
            return;
        }
    }

    /* Goal: stand on top platform. */
    {
        int gy, pi;
        if (stand_on_plat(s_px, s_py + PH, &gy, &pi) && pi == s_nplat - 1) {
            s_score += 500 + s_level * 100;
            s_level++;
            clear_bars();
            spawn_player();
            s_spawn_cd = 18;
            if (s_level > 6) {
                /* Soft cap: keep climbing. */
            }
        }
    }

    tick_barrels();
}

static void move_x(int dx)
{
    if (s_on_ladder) {
        return;
    }
    s_px += dx;
    if (s_px < 0) {
        s_px = 0;
    }
    if (s_px > ARCADE_FIELD_W - PW) {
        s_px = ARCADE_FIELD_W - PW;
    }
    s_facing = dx > 0;
}

static void move_ladder(int dy)
{
    int li;
    if (!on_ladder_at(s_px, s_py, &li) && !s_on_ladder) {
        return;
    }
    if (!s_on_ladder) {
        s_on_ladder = true;
        s_on_ground = false;
        s_pvy = 0;
        s_px = s_lad[li].x - PW / 2 + 2;
    }
    s_py += dy;
    lad_t *l = &s_lad[li];
    if (s_py + PH < l->y0) {
        s_py = l->y0 - PH;
        s_on_ladder = false;
        s_on_ground = true;
    }
    if (s_py > l->y1 - 4) {
        s_py = l->y1 - 4;
        s_on_ladder = false;
    }
}

static void dkong_reset(uint32_t seed)
{
    s_rng = seed ? seed : (esp_random() | 1u);
    best_load();
    s_score = 0;
    s_lives = 3;
    s_level = 1;
    build_level();
    clear_bars();
    spawn_player();
    s_st = ST_IDLE;
}

static void dkong_tick(void)
{
    if (s_st == ST_PLAY) {
        tick_play();
    }
}

static void dkong_draw(uint16_t *fb)
{
    if (!fb) {
        return;
    }
    uint16_t bg = color_u16(T_NAVY);
    uint16_t cream = color_u16(T_CREAM);
    uint16_t red = color_u16(T_RED);
    uint16_t yel = color_u16(T_YELLOW);
    uint16_t teal = color_u16(T_TEAL);
    uint16_t orn = color_u16(T_ORANGE);
    uint16_t ink = color_u16(T_INK);

    fill_rect(fb, 0, 0, ARCADE_FIELD_W, ARCADE_FIELD_H, bg);

    /* Platforms as thick beams. */
    for (int i = 0; i < s_nplat; i++) {
        plat_t *p = &s_plat[i];
        for (int x = p->x0; x < p->x1; x += 4) {
            int y = plat_y_at(p, x);
            fill_rect(fb, x, y, 4, 3, red);
        }
    }

    /* Ladders. */
    for (int i = 0; i < s_nlad; i++) {
        lad_t *l = &s_lad[i];
        fill_rect(fb, l->x, l->y0, 2, l->y1 - l->y0, teal);
        fill_rect(fb, l->x + 6, l->y0, 2, l->y1 - l->y0, teal);
        for (int y = l->y0; y < l->y1; y += 6) {
            fill_rect(fb, l->x, y, 8, 2, teal);
        }
    }

    /* Boss blob at top. */
    {
        plat_t *top = &s_plat[s_nplat - 1];
        int bx = (top->x0 + top->x1) / 2 - 10;
        int by = top->y - 18;
        fill_rect(fb, bx, by, 20, 16, orn);
        fill_rect(fb, bx + 4, by + 4, 4, 4, ink);
        fill_rect(fb, bx + 12, by + 4, 4, 4, ink);
    }

    /* Player. */
    fill_rect(fb, s_px, s_py, PW, PH, cream);
    fill_rect(fb, s_facing ? s_px + 6 : s_px, s_py + 2, 3, 3, ink);

    for (int i = 0; i < MAX_BAR; i++) {
        if (s_bar[i].on) {
            fill_rect(fb, s_bar[i].x, s_bar[i].y, BW, BH, yel);
            fill_rect(fb, s_bar[i].x + 2, s_bar[i].y + 2, BW - 4, BH - 4, orn);
        }
    }

    for (int i = 0; i < s_lives; i++) {
        fill_rect(fb, 6 + i * 12, 3, 8, 8, cream);
    }

    if (s_st == ST_IDLE || s_st == ST_PAUSE || s_st == ST_OVER) {
        int bw = 170, bh = 36;
        int bx = (ARCADE_FIELD_W - bw) / 2, by = (ARCADE_FIELD_H - bh) / 2;
        fill_rect(fb, bx - 2, by - 2, bw + 4, bh + 4, color_u16(T_NAVY));
        fill_rect(fb, bx, by, bw, bh, cream);
        fill_rect(fb, bx, by, bw, 6, orn);
    }
}

static bool dkong_on_key(os_key_t key, bool repeat)
{
    if (s_st == ST_IDLE) {
        if (key == OS_KEY_SELECT && !repeat) {
            start_play();
            return true;
        }
        if (key == OS_KEY_BACK && !repeat) {
            return false;
        }
        return true;
    }
    if (s_st == ST_OVER) {
        if (key == OS_KEY_SELECT && !repeat) {
            start_play();
            return true;
        }
        if (key == OS_KEY_BACK && !repeat) {
            return false;
        }
        return true;
    }
    if (s_st == ST_PAUSE) {
        if (key == OS_KEY_SELECT && !repeat) {
            s_st = ST_PLAY;
            return true;
        }
        if (key == OS_KEY_BACK && !repeat) {
            return false;
        }
        return true;
    }
    if (key == OS_KEY_BACK && !repeat) {
        s_st = ST_PAUSE;
        return true;
    }
    if (key == OS_KEY_LEFT) {
        move_x(-6);
        return true;
    }
    if (key == OS_KEY_RIGHT) {
        move_x(6);
        return true;
    }
    if (key == OS_KEY_UP) {
        move_ladder(-5);
        return true;
    }
    if (key == OS_KEY_DOWN) {
        move_ladder(5);
        return true;
    }
    if (key == OS_KEY_SELECT && !repeat) {
        try_jump();
        return true;
    }
    (void)repeat;
    return true;
}

static const char *dkong_hud(void)
{
    snprintf(s_hud, sizeof(s_hud), "SCORE %d  BEST %d", s_score, s_best);
    return s_hud;
}

static const char *dkong_hint(void)
{
    switch (s_st) {
    case ST_IDLE:
        snprintf(s_hint, sizeof(s_hint), "SELECT start  BACK exit");
        break;
    case ST_PLAY:
        snprintf(s_hint, sizeof(s_hint), "L/R walk  U/D ladder  SELECT jump");
        break;
    case ST_PAUSE:
        snprintf(s_hint, sizeof(s_hint), "PAUSED  SELECT resume  BACK exit");
        break;
    default:
        snprintf(s_hint, sizeof(s_hint), "GAME OVER  SELECT retry  BACK exit");
        break;
    }
    return s_hint;
}

const arcade_game_ops_t *arcade_dkong_ops(void)
{
    static const arcade_game_ops_t ops = {
        .id = "dkong",
        .title = "Donkey Kong",
        .subtitle = "Platform climb",
        .rom_hint = "SD: arcade/dkong.pak or arcade/dkong/",
        .reset = dkong_reset,
        .tick = dkong_tick,
        .draw = dkong_draw,
        .on_key = dkong_on_key,
        .hud = dkong_hud,
        .hint = dkong_hint,
    };
    return &ops;
}
