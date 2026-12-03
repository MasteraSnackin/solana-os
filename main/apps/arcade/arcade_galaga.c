// Original formation shooter inspired by Galaga — no franchise art.
// Pocket-battle RGB565 field for the arcade host (ARCADE_FIELD_W×H).

#include "esp_attr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_random.h"
#include "nvs.h"

#include "arcade_games.h"
#include "core/theme_battle.h"

#define NVS_NS   "agalaga"
#define NVS_BEST "best"

#define COLS 5
#define ROWS 4
#define MAX_ALIENS (COLS * ROWS)
#define MAX_PBUL   3
#define MAX_ABUL   6

#define SHIP_W 12
#define SHIP_H 8
#define AL_W   12
#define AL_H   10
#define BUL_W  2
#define BUL_H  6

typedef enum { ST_IDLE = 0, ST_PLAY, ST_PAUSE, ST_OVER } state_t;

typedef struct {
    bool alive;
    int x, y;
    bool diving;
    int dx, dy;
    int home_x, home_y;
} alien_t;

typedef struct { bool on; int x, y; } bullet_t;

static state_t s_st;
static int s_score, s_best, s_lives, s_level;
static int s_ship_x, s_ship_y;
static int s_form_dx, s_form_step, s_tick, s_fire_cd, s_dive_cd;
static EXT_RAM_BSS_ATTR alien_t s_al[MAX_ALIENS];
static EXT_RAM_BSS_ATTR bullet_t s_pb[MAX_PBUL], s_ab[MAX_ABUL];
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

static void spawn_wave(void)
{
    int ox = 40, oy = 18, gap_x = 36, gap_y = 18;
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            alien_t *a = &s_al[r * COLS + c];
            a->alive = true;
            a->diving = false;
            a->home_x = a->x = ox + c * gap_x;
            a->home_y = a->y = oy + r * gap_y;
            a->dx = a->dy = 0;
        }
    }
    s_form_dx = 2;
    s_form_step = 0;
    s_dive_cd = 25 + (int)(rnd() % 20);
}

static void clear_bullets(void)
{
    memset(s_pb, 0, sizeof(s_pb));
    memset(s_ab, 0, sizeof(s_ab));
}

static void start_play(void)
{
    s_score = 0;
    s_lives = 3;
    s_level = 1;
    s_ship_x = (ARCADE_FIELD_W - SHIP_W) / 2;
    s_ship_y = ARCADE_FIELD_H - SHIP_H - 4;
    s_fire_cd = 0;
    s_tick = 0;
    clear_bullets();
    spawn_wave();
    s_st = ST_PLAY;
}

static void die_player(void)
{
    s_lives--;
    clear_bullets();
    s_ship_x = (ARCADE_FIELD_W - SHIP_W) / 2;
    if (s_lives <= 0) {
        best_save();
        s_st = ST_OVER;
    }
}

static bool hit(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh)
{
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by;
}

static void fire_player(void)
{
    if (s_fire_cd > 0) {
        return;
    }
    for (int i = 0; i < MAX_PBUL; i++) {
        if (!s_pb[i].on) {
            s_pb[i].on = true;
            s_pb[i].x = s_ship_x + SHIP_W / 2 - BUL_W / 2;
            s_pb[i].y = s_ship_y - BUL_H;
            s_fire_cd = 4;
            return;
        }
    }
}

static void fire_alien(alien_t *a)
{
    for (int i = 0; i < MAX_ABUL; i++) {
        if (!s_ab[i].on) {
            s_ab[i].on = true;
            s_ab[i].x = a->x + AL_W / 2 - BUL_W / 2;
            s_ab[i].y = a->y + AL_H;
            return;
        }
    }
}

static void tick_play(void)
{
    s_tick++;
    if (s_fire_cd > 0) {
        s_fire_cd--;
    }

    /* Formation step every 3 ticks. */
    if ((s_tick % 3) == 0) {
        int min_x = 999, max_x = 0, alive = 0;
        for (int i = 0; i < MAX_ALIENS; i++) {
            alien_t *a = &s_al[i];
            if (!a->alive || a->diving) {
                continue;
            }
            alive++;
            a->home_x += s_form_dx;
            a->x = a->home_x;
            a->y = a->home_y;
            if (a->x < min_x) {
                min_x = a->x;
            }
            if (a->x + AL_W > max_x) {
                max_x = a->x + AL_W;
            }
        }
        if (alive && (min_x < 4 || max_x > ARCADE_FIELD_W - 4)) {
            s_form_dx = -s_form_dx;
            for (int i = 0; i < MAX_ALIENS; i++) {
                if (s_al[i].alive && !s_al[i].diving) {
                    s_al[i].home_y += 6;
                    s_al[i].y = s_al[i].home_y;
                    s_al[i].home_x += s_form_dx;
                    s_al[i].x = s_al[i].home_x;
                }
            }
        }
        if (!alive) {
            s_level++;
            s_score += 200;
            spawn_wave();
        }
    }

    /* Dive. */
    if (s_dive_cd > 0) {
        s_dive_cd--;
    } else {
        int cand[MAX_ALIENS], n = 0;
        for (int i = 0; i < MAX_ALIENS; i++) {
            if (s_al[i].alive && !s_al[i].diving) {
                cand[n++] = i;
            }
        }
        if (n > 0) {
            alien_t *a = &s_al[cand[rnd() % (uint32_t)n]];
            a->diving = true;
            a->dx = (s_ship_x > a->x) ? 3 : -3;
            a->dy = 3 + (int)(s_level / 2);
            if (a->dy > 6) {
                a->dy = 6;
            }
        }
        s_dive_cd = 20 + (int)(rnd() % 25) - s_level;
        if (s_dive_cd < 10) {
            s_dive_cd = 10;
        }
    }

    for (int i = 0; i < MAX_ALIENS; i++) {
        alien_t *a = &s_al[i];
        if (!a->alive || !a->diving) {
            continue;
        }
        a->x += a->dx;
        a->y += a->dy;
        if (a->y > ARCADE_FIELD_H + 4) {
            a->diving = false;
            a->x = a->home_x;
            a->y = a->home_y;
        } else if ((rnd() % 18u) == 0) {
            fire_alien(a);
        }
        if (hit(a->x, a->y, AL_W, AL_H, s_ship_x, s_ship_y, SHIP_W, SHIP_H)) {
            a->alive = false;
            die_player();
            return;
        }
    }

    /* Occasional formation shot. */
    if ((s_tick % 12) == 0) {
        int cand[MAX_ALIENS], n = 0;
        for (int i = 0; i < MAX_ALIENS; i++) {
            if (s_al[i].alive) {
                cand[n++] = i;
            }
        }
        if (n > 0) {
            fire_alien(&s_al[cand[rnd() % (uint32_t)n]]);
        }
    }

    for (int i = 0; i < MAX_PBUL; i++) {
        if (!s_pb[i].on) {
            continue;
        }
        s_pb[i].y -= 8;
        if (s_pb[i].y < -BUL_H) {
            s_pb[i].on = false;
            continue;
        }
        for (int j = 0; j < MAX_ALIENS; j++) {
            alien_t *a = &s_al[j];
            if (!a->alive) {
                continue;
            }
            if (hit(s_pb[i].x, s_pb[i].y, BUL_W, BUL_H, a->x, a->y, AL_W, AL_H)) {
                a->alive = false;
                s_pb[i].on = false;
                s_score += a->diving ? 150 : 100;
                break;
            }
        }
    }

    for (int i = 0; i < MAX_ABUL; i++) {
        if (!s_ab[i].on) {
            continue;
        }
        s_ab[i].y += 5 + s_level / 2;
        if (s_ab[i].y > ARCADE_FIELD_H) {
            s_ab[i].on = false;
            continue;
        }
        if (hit(s_ab[i].x, s_ab[i].y, BUL_W, BUL_H, s_ship_x, s_ship_y, SHIP_W, SHIP_H)) {
            s_ab[i].on = false;
            die_player();
            return;
        }
    }

    for (int i = 0; i < MAX_ALIENS; i++) {
        if (s_al[i].alive && !s_al[i].diving && s_al[i].y + AL_H >= s_ship_y) {
            die_player();
            spawn_wave();
            return;
        }
    }
}

static void galaga_reset(uint32_t seed)
{
    s_rng = seed ? seed : (esp_random() | 1u);
    best_load();
    s_score = 0;
    s_lives = 3;
    s_level = 1;
    s_ship_x = (ARCADE_FIELD_W - SHIP_W) / 2;
    s_ship_y = ARCADE_FIELD_H - SHIP_H - 4;
    clear_bullets();
    spawn_wave();
    s_st = ST_IDLE;
}

static void galaga_tick(void)
{
    if (s_st == ST_PLAY) {
        tick_play();
    }
}

static void galaga_draw(uint16_t *fb)
{
    if (!fb) {
        return;
    }
    uint16_t bg = color_u16(T_NAVY);
    uint16_t cream = color_u16(T_CREAM);
    uint16_t teal = color_u16(T_TEAL);
    uint16_t red = color_u16(T_RED);
    uint16_t yel = color_u16(T_YELLOW);
    uint16_t orn = color_u16(T_ORANGE);
    uint16_t sky = color_u16(T_SKY);

    fill_rect(fb, 0, 0, ARCADE_FIELD_W, ARCADE_FIELD_H, bg);

    /* Stars. */
    for (int i = 0; i < 40; i++) {
        int sx = (i * 73 + s_tick * 2) % ARCADE_FIELD_W;
        int sy = (i * 47 + 11) % ARCADE_FIELD_H;
        fill_rect(fb, sx, sy, 1, 1, sky);
    }

    for (int i = 0; i < MAX_ALIENS; i++) {
        alien_t *a = &s_al[i];
        if (!a->alive) {
            continue;
        }
        uint16_t c = a->diving ? orn : ((i / COLS) & 1 ? red : teal);
        fill_rect(fb, a->x, a->y, AL_W, AL_H, c);
        fill_rect(fb, a->x + 2, a->y + 2, 3, 3, cream);
        fill_rect(fb, a->x + AL_W - 5, a->y + 2, 3, 3, cream);
    }

    fill_rect(fb, s_ship_x, s_ship_y + 2, SHIP_W, SHIP_H - 2, cream);
    fill_rect(fb, s_ship_x + 4, s_ship_y, 4, 4, yel);

    for (int i = 0; i < MAX_PBUL; i++) {
        if (s_pb[i].on) {
            fill_rect(fb, s_pb[i].x, s_pb[i].y, BUL_W, BUL_H, yel);
        }
    }
    for (int i = 0; i < MAX_ABUL; i++) {
        if (s_ab[i].on) {
            fill_rect(fb, s_ab[i].x, s_ab[i].y, BUL_W, BUL_H, red);
        }
    }

    for (int i = 0; i < s_lives; i++) {
        fill_rect(fb, 6 + i * 14, 4, 10, 6, cream);
    }

    if (s_st == ST_IDLE || s_st == ST_PAUSE || s_st == ST_OVER) {
        uint16_t box = color_u16(T_CREAM);
        uint16_t ink = color_u16(T_INK);
        int bw = 160, bh = 36;
        int bx = (ARCADE_FIELD_W - bw) / 2, by = (ARCADE_FIELD_H - bh) / 2;
        fill_rect(fb, bx - 2, by - 2, bw + 4, bh + 4, color_u16(T_NAVY));
        fill_rect(fb, bx, by, bw, bh, box);
        /* Title bar stripe. */
        fill_rect(fb, bx, by, bw, 6, color_u16(T_RED));
        (void)ink;
    }
}

static bool galaga_on_key(os_key_t key, bool repeat)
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
    /* PLAY */
    if (key == OS_KEY_BACK && !repeat) {
        s_st = ST_PAUSE;
        return true;
    }
    if (key == OS_KEY_LEFT) {
        s_ship_x -= 8;
        if (s_ship_x < 0) {
            s_ship_x = 0;
        }
        return true;
    }
    if (key == OS_KEY_RIGHT) {
        s_ship_x += 8;
        if (s_ship_x > ARCADE_FIELD_W - SHIP_W) {
            s_ship_x = ARCADE_FIELD_W - SHIP_W;
        }
        return true;
    }
    if (key == OS_KEY_SELECT && !repeat) {
        fire_player();
        return true;
    }
    return true;
}

static const char *galaga_hud(void)
{
    snprintf(s_hud, sizeof(s_hud), "SCORE %d  BEST %d", s_score, s_best);
    return s_hud;
}

static const char *galaga_hint(void)
{
    switch (s_st) {
    case ST_IDLE:
        snprintf(s_hint, sizeof(s_hint), "SELECT start  BACK exit");
        break;
    case ST_PLAY:
        snprintf(s_hint, sizeof(s_hint), "L/R move  SELECT fire  BACK pause");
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

const arcade_game_ops_t *arcade_galaga_ops(void)
{
    static const arcade_game_ops_t ops = {
        .id = "galaga",
        .title = "Galaga",
        .subtitle = "Formation shooter",
        .rom_hint = "SD: arcade/galaga.pak or arcade/galaga/",
        .reset = galaga_reset,
        .tick = galaga_tick,
        .draw = galaga_draw,
        .on_key = galaga_on_key,
        .hud = galaga_hud,
        .hint = galaga_hint,
    };
    return &ops;
}
