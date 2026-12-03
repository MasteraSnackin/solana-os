// Original maze chase inspired by Pac-Man — no franchise art.
// Pocket-battle RGB565 field for the arcade host (ARCADE_FIELD_W×H).

#include "esp_attr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_random.h"
#include "nvs.h"

#include "arcade_games.h"
#include "core/theme_battle.h"

#define NVS_NS   "apacman"
#define NVS_BEST "best"

#define MW 20
#define MH 11
#define TW 16
#define TH 14
#define OX ((ARCADE_FIELD_W - MW * TW) / 2)
#define OY ((ARCADE_FIELD_H - MH * TH) / 2)

#define GHOST_N 4
#define POWER_TICKS 50

typedef enum { ST_IDLE = 0, ST_PLAY, ST_PAUSE, ST_OVER } state_t;
typedef enum { D_NONE = 0, D_UP, D_DOWN, D_LEFT, D_RIGHT } dir_t;

typedef struct {
    int tx, ty;     /* tile */
    int px, py;     /* pixel offset inside tile 0..TW/TH */
    dir_t dir, want;
    bool alive;
    bool eaten;
} actor_t;

static state_t s_st;
static int s_score, s_best, s_lives, s_dots, s_power, s_tick, s_scatter;
static actor_t s_pl;
static EXT_RAM_BSS_ATTR actor_t s_gh[GHOST_N];
static EXT_RAM_BSS_ATTR uint8_t s_map[MH][MW]; /* 0 empty, 1 wall, 2 dot, 3 power */
static char s_hud[40], s_hint[48];
static uint32_t s_rng;

/* Compact 20×11 maze: # wall . dot o power   space empty. */
static const char *const MAZE[MH] = {
    "####################",
    "#o.......##.......o#",
    "#.##.###.##.###.##.#",
    "#..................#",
    "#.##.#.######.#.##.#",
    "#....#...##...#....#",
    "####.###.##.###.####",
    "#........  ........#",
    "#.##.###.##.###.##.#",
    "#o.......##.......o#",
    "####################",
};

static const int G_HOME[GHOST_N][2] = {{1, 1}, {18, 1}, {1, 9}, {18, 9}};
static const int G_CORNER[GHOST_N][2] = {{1, 1}, {18, 1}, {1, 9}, {18, 9}};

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

static bool wall_at(int tx, int ty)
{
    if (tx < 0 || ty < 0 || tx >= MW || ty >= MH) {
        return true;
    }
    return s_map[ty][tx] == 1;
}

static void load_maze(void)
{
    s_dots = 0;
    for (int y = 0; y < MH; y++) {
        for (int x = 0; x < MW; x++) {
            char ch = MAZE[y][x];
            if (ch == '#') {
                s_map[y][x] = 1;
            } else if (ch == '.') {
                s_map[y][x] = 2;
                s_dots++;
            } else if (ch == 'o') {
                s_map[y][x] = 3;
                s_dots++;
            } else {
                s_map[y][x] = 0;
            }
        }
    }
}

static void place_actor(actor_t *a, int tx, int ty)
{
    a->tx = tx;
    a->ty = ty;
    a->px = a->py = 0;
    a->dir = a->want = D_NONE;
    a->alive = true;
    a->eaten = false;
}

static void reset_actors(void)
{
    place_actor(&s_pl, 9, 7);
    s_pl.dir = D_LEFT;
    for (int i = 0; i < GHOST_N; i++) {
        place_actor(&s_gh[i], G_HOME[i][0], G_HOME[i][1]);
    }
    s_power = 0;
}

static void start_play(void)
{
    s_score = 0;
    s_lives = 3;
    s_tick = 0;
    s_scatter = 0;
    load_maze();
    reset_actors();
    s_st = ST_PLAY;
}

static void die_player(void)
{
    s_lives--;
    if (s_lives <= 0) {
        best_save();
        s_st = ST_OVER;
    } else {
        reset_actors();
    }
}

static void dir_delta(dir_t d, int *dx, int *dy)
{
    *dx = *dy = 0;
    if (d == D_LEFT) {
        *dx = -1;
    } else if (d == D_RIGHT) {
        *dx = 1;
    } else if (d == D_UP) {
        *dy = -1;
    } else if (d == D_DOWN) {
        *dy = 1;
    }
}

static dir_t opposite(dir_t d)
{
    if (d == D_LEFT) {
        return D_RIGHT;
    }
    if (d == D_RIGHT) {
        return D_LEFT;
    }
    if (d == D_UP) {
        return D_DOWN;
    }
    if (d == D_DOWN) {
        return D_UP;
    }
    return D_NONE;
}

static void step_actor(actor_t *a, int speed)
{
    if (a->want != D_NONE && a->px == 0 && a->py == 0) {
        int dx, dy;
        dir_delta(a->want, &dx, &dy);
        if (!wall_at(a->tx + dx, a->ty + dy)) {
            a->dir = a->want;
        }
    }
    if (a->dir == D_NONE) {
        return;
    }
    int dx, dy;
    dir_delta(a->dir, &dx, &dy);
    if (a->px == 0 && a->py == 0) {
        if (wall_at(a->tx + dx, a->ty + dy)) {
            a->dir = D_NONE;
            return;
        }
    }
    a->px += dx * speed;
    a->py += dy * speed;
    if (a->px >= TW) {
        a->px = 0;
        a->tx++;
    } else if (a->px <= -TW) {
        a->px = 0;
        a->tx--;
    }
    if (a->py >= TH) {
        a->py = 0;
        a->ty++;
    } else if (a->py <= -TH) {
        a->py = 0;
        a->ty--;
    }
    /* Wrap tunnels on empty mid rows. */
    if (a->tx < 0) {
        a->tx = MW - 1;
    }
    if (a->tx >= MW) {
        a->tx = 0;
    }
}

static int dist2(int ax, int ay, int bx, int by)
{
    int dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy;
}

static void ghost_ai(actor_t *g, int gi)
{
    if (g->px || g->py) {
        return;
    }
    bool scatter = ((s_scatter / 40) & 1) == 0;
    int tx = scatter ? G_CORNER[gi][0] : s_pl.tx;
    int ty = scatter ? G_CORNER[gi][1] : s_pl.ty;
    if (s_power > 0 && !g->eaten) {
        tx = G_CORNER[gi][0];
        ty = G_CORNER[gi][1];
    }
    if (g->eaten) {
        tx = G_HOME[gi][0];
        ty = G_HOME[gi][1];
    }

    dir_t best = D_NONE;
    int best_d = 999999;
    static const dir_t opts[4] = {D_UP, D_LEFT, D_DOWN, D_RIGHT};
    for (int i = 0; i < 4; i++) {
        dir_t d = opts[i];
        if (d == opposite(g->dir) && g->dir != D_NONE) {
            continue;
        }
        int dx, dy;
        dir_delta(d, &dx, &dy);
        int nx = g->tx + dx, ny = g->ty + dy;
        if (wall_at(nx, ny)) {
            continue;
        }
        int dd = dist2(nx, ny, tx, ty);
        if (dd < best_d || (dd == best_d && (rnd() & 1u))) {
            best_d = dd;
            best = d;
        }
    }
    if (best != D_NONE) {
        g->dir = best;
        g->want = best;
    }
}

static void eat_tile(void)
{
    if (s_pl.px || s_pl.py) {
        return;
    }
    uint8_t t = s_map[s_pl.ty][s_pl.tx];
    if (t == 2) {
        s_map[s_pl.ty][s_pl.tx] = 0;
        s_score += 10;
        s_dots--;
    } else if (t == 3) {
        s_map[s_pl.ty][s_pl.tx] = 0;
        s_score += 50;
        s_dots--;
        s_power = POWER_TICKS;
        for (int i = 0; i < GHOST_N; i++) {
            s_gh[i].eaten = false;
        }
    }
    if (s_dots <= 0) {
        s_score += 500;
        load_maze();
        reset_actors();
    }
}

static void tick_play(void)
{
    s_tick++;
    s_scatter++;
    if (s_power > 0) {
        s_power--;
    }

    step_actor(&s_pl, 4);
    eat_tile();

    for (int i = 0; i < GHOST_N; i++) {
        ghost_ai(&s_gh[i], i);
        int spd = (s_power > 0 && !s_gh[i].eaten) ? 2 : 3;
        if (s_gh[i].eaten) {
            spd = 5;
        }
        step_actor(&s_gh[i], spd);

        if (s_gh[i].eaten && s_gh[i].tx == G_HOME[i][0] && s_gh[i].ty == G_HOME[i][1]
            && s_gh[i].px == 0 && s_gh[i].py == 0) {
            s_gh[i].eaten = false;
        }

        int pcx = OX + s_pl.tx * TW + s_pl.px + TW / 2;
        int pcy = OY + s_pl.ty * TH + s_pl.py + TH / 2;
        int gcx = OX + s_gh[i].tx * TW + s_gh[i].px + TW / 2;
        int gcy = OY + s_gh[i].ty * TH + s_gh[i].py + TH / 2;
        if (dist2(pcx, pcy, gcx, gcy) < 64) {
            if (s_power > 0 && !s_gh[i].eaten) {
                s_gh[i].eaten = true;
                s_score += 200;
            } else if (!s_gh[i].eaten) {
                die_player();
                return;
            }
        }
    }
}

static void pacman_reset(uint32_t seed)
{
    s_rng = seed ? seed : (esp_random() | 1u);
    best_load();
    s_score = 0;
    s_lives = 3;
    load_maze();
    reset_actors();
    s_st = ST_IDLE;
}

static void pacman_tick(void)
{
    if (s_st == ST_PLAY) {
        tick_play();
    }
}

static void draw_actor(uint16_t *fb, actor_t *a, uint16_t c, int r)
{
    int cx = OX + a->tx * TW + a->px + TW / 2;
    int cy = OY + a->ty * TH + a->py + TH / 2;
    fill_rect(fb, cx - r, cy - r, r * 2, r * 2, c);
}

static void pacman_draw(uint16_t *fb)
{
    if (!fb) {
        return;
    }
    uint16_t bg = color_u16(T_NAVY);
    uint16_t wall = color_u16(T_BLUE);
    uint16_t cream = color_u16(T_CREAM);
    uint16_t yel = color_u16(T_YELLOW);
    uint16_t red = color_u16(T_RED);
    uint16_t teal = color_u16(T_TEAL);
    uint16_t orn = color_u16(T_ORANGE);
    uint16_t soft = color_u16(T_SOFT);
    uint16_t ghcol[GHOST_N] = {red, teal, orn, soft};

    fill_rect(fb, 0, 0, ARCADE_FIELD_W, ARCADE_FIELD_H, bg);

    for (int y = 0; y < MH; y++) {
        for (int x = 0; x < MW; x++) {
            int px = OX + x * TW, py = OY + y * TH;
            uint8_t t = s_map[y][x];
            if (t == 1) {
                fill_rect(fb, px + 1, py + 1, TW - 2, TH - 2, wall);
            } else if (t == 2) {
                fill_rect(fb, px + TW / 2 - 1, py + TH / 2 - 1, 2, 2, cream);
            } else if (t == 3) {
                fill_rect(fb, px + TW / 2 - 3, py + TH / 2 - 3, 6, 6, cream);
            }
        }
    }

    draw_actor(fb, &s_pl, yel, 5);
    /* Mouth notch. */
    {
        int cx = OX + s_pl.tx * TW + s_pl.px + TW / 2;
        int cy = OY + s_pl.ty * TH + s_pl.py + TH / 2;
        if (s_pl.dir == D_RIGHT) {
            fill_rect(fb, cx, cy - 2, 5, 4, bg);
        } else if (s_pl.dir == D_LEFT) {
            fill_rect(fb, cx - 5, cy - 2, 5, 4, bg);
        } else if (s_pl.dir == D_UP) {
            fill_rect(fb, cx - 2, cy - 5, 4, 5, bg);
        } else if (s_pl.dir == D_DOWN) {
            fill_rect(fb, cx - 2, cy, 4, 5, bg);
        }
    }

    for (int i = 0; i < GHOST_N; i++) {
        uint16_t c = ghcol[i];
        if (s_gh[i].eaten) {
            c = cream;
        } else if (s_power > 0) {
            c = (s_power < 10 && (s_tick & 1)) ? cream : color_u16(T_BLUE);
        }
        draw_actor(fb, &s_gh[i], c, 5);
        int cx = OX + s_gh[i].tx * TW + s_gh[i].px + TW / 2;
        int cy = OY + s_gh[i].ty * TH + s_gh[i].py + TH / 2;
        fill_rect(fb, cx - 2, cy - 2, 2, 2, bg);
        fill_rect(fb, cx + 1, cy - 2, 2, 2, bg);
    }

    for (int i = 0; i < s_lives; i++) {
        fill_rect(fb, 6 + i * 12, 3, 8, 8, yel);
    }

    if (s_st == ST_IDLE || s_st == ST_PAUSE || s_st == ST_OVER) {
        int bw = 160, bh = 36;
        int bx = (ARCADE_FIELD_W - bw) / 2, by = (ARCADE_FIELD_H - bh) / 2;
        fill_rect(fb, bx - 2, by - 2, bw + 4, bh + 4, color_u16(T_NAVY));
        fill_rect(fb, bx, by, bw, bh, cream);
        fill_rect(fb, bx, by, bw, 6, yel);
    }
}

static bool pacman_on_key(os_key_t key, bool repeat)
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
        s_pl.want = D_LEFT;
        return true;
    }
    if (key == OS_KEY_RIGHT) {
        s_pl.want = D_RIGHT;
        return true;
    }
    if (key == OS_KEY_UP) {
        s_pl.want = D_UP;
        return true;
    }
    if (key == OS_KEY_DOWN) {
        s_pl.want = D_DOWN;
        return true;
    }
    (void)repeat;
    return true;
}

static const char *pacman_hud(void)
{
    snprintf(s_hud, sizeof(s_hud), "SCORE %d  BEST %d", s_score, s_best);
    return s_hud;
}

static const char *pacman_hint(void)
{
    switch (s_st) {
    case ST_IDLE:
        snprintf(s_hint, sizeof(s_hint), "SELECT start  BACK exit");
        break;
    case ST_PLAY:
        snprintf(s_hint, sizeof(s_hint), "D-pad move  BACK pause");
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

const arcade_game_ops_t *arcade_pacman_ops(void)
{
    static const arcade_game_ops_t ops = {
        .id = "pacman",
        .title = "Pac-Man",
        .subtitle = "Maze chase",
        .rom_hint = "SD: arcade/pacman.pak or arcade/pacman/",
        .reset = pacman_reset,
        .tick = pacman_tick,
        .draw = pacman_draw,
        .on_key = pacman_on_key,
        .hud = pacman_hud,
        .hint = pacman_hint,
    };
    return &ops;
}
