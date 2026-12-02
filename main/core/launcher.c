// App browser: paged 3×2 grid (or list) of every registered app (but those
// whose visible() says no, e.g. Beacon on a badge that isn't one).
//
// Modes: All / Favorites / Recent, with optional name search. Short CANCEL
// stars the focused app; hold CANCEL opens the last-4 quick switcher (also
// from other apps via os.c). Chrome bar cycles modes, SELECT opens search,
// layout chip toggles grid/list, Wi-Fi chip toggles the radio. Skin
// (Pocket / Scott / Night) and default view come from Settings.

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "bsp.h"
#include "launcher_prefs.h"
#include "os.h"
#include "os_settings.h"
#include "os_wifi.h"
#include "ui.h"

#define COLS        3
#define ROWS        2
#define PER_PAGE    (COLS * ROWS)
#define TILE_W      96
#define GAP         6
#define STRIPE_H    5
#define BAR_H       20
#define LIST_MAX    64
#define SEARCH_MAX  24
#define SPEED_N     5
#define BOUNCE_PX   5
#define BOUNCE_TICKS 4
#define VS_TICKS    6
#define LED_TICKS   5
#define FOCUS_GROW  6           // bigger-focus size bump (px total)

enum { MODE_ALL, MODE_FAV, MODE_RECENT, MODE_COUNT };
enum { FOCUS_GRID, FOCUS_MODES, FOCUS_LAYOUT, FOCUS_WIFI };

/* ---- Pocket-battle palette ---- */
#define P_SKY           0x5EC8F0
#define P_NAVY          0x1A2A6C
#define P_CREAM         0xFFF8E0
#define P_FACE          0xFFFDF5
#define P_INK           0x1A1A2E
#define P_RED           0xE63946
#define P_YELLOW        0xFFD60A
#define P_BLUE          0x3A86FF
#define P_TEAL          0x2EC4B6
#define P_ORANGE        0xFF9F1C

/* ---- Scott vs World palette ---- */
#define S_INK           0x0B0B0B
#define S_PAPER         0xF3EBDD
#define S_CREAM         0xFFF8E8
#define S_FACE          0xFFFDF6
#define S_TEAL          0x00D4C8
#define S_PINK          0xFF2D6A
#define S_INK_SOFT      0x2A2A2A

/* ---- Night / dark palette ---- */
#define N_VOID          0x0B1020
#define N_PANEL         0x151C2E
#define N_FACE          0x1A2338
#define N_INK           0xE8EEF8
#define N_DIM           0x8A94A8
#define N_CYAN          0x3DDCFF
#define N_AMBER         0xF0A020
#define N_TEAL          0x2A9B9B
#define N_EDGE          0x2A3550

static const uint32_t s_pocket_accent[PER_PAGE] = {
    P_RED, P_YELLOW, P_BLUE, P_TEAL, P_ORANGE, P_BLUE
};
static const uint32_t s_scott_accent[PER_PAGE] = {
    S_PINK, S_TEAL, S_PINK, S_TEAL, S_PINK, S_TEAL
};
static const uint32_t s_night_accent[PER_PAGE] = {
    N_CYAN, N_AMBER, N_TEAL, N_CYAN, N_AMBER, N_TEAL
};
static const char *const s_mode_names[MODE_COUNT] = { "All", "Fav", "Recent" };

static lv_obj_t *s_root, *s_tiles[PER_PAGE], *s_stripes[PER_PAGE];
static lv_obj_t *s_icons[PER_PAGE], *s_names[PER_PAGE], *s_stars[PER_PAGE];
static lv_obj_t *s_dots, *s_hint_bar, *s_hint;
static lv_obj_t *s_bar, *s_mode_lbl[MODE_COUNT], *s_wifi_chip, *s_layout_chip, *s_search_lbl;
static lv_obj_t *s_empty, *s_vs, *s_subtitle, *s_speed[SPEED_N];
static ui_kb_t *s_kb;
static ui_list_t *s_vlist;
static int s_tile_base_x[PER_PAGE], s_tile_base_y[PER_PAGE];
static int s_sel, s_page = -1, s_mode, s_focus, s_skin, s_layout, s_tile_h;
static int s_prev_sel = -1;                     // dirty-rect: last focused index
static const os_app_t *s_slot_app[PER_PAGE];     // tile cache: app wired into each slot
static bool s_icon_label[PER_PAGE];              // true if slot icon is a symbol label
static const os_app_t *s_list[LIST_MAX];
static int s_count;
static char s_query[SEARCH_MAX];

/* Scott motion (idle when pocket/night skin). */
static int s_bounce_left, s_vs_left, s_led_left, s_pulse_phase, s_focus_slot = -1;

/* Hold-CANCEL quick switcher overlay (independent of launcher enter/exit). */
static lv_obj_t *s_qs_root;
static lv_obj_t *s_qs_row[LAUNCHER_QUICK_MAX];
static lv_obj_t *s_qs_lbl[LAUNCHER_QUICK_MAX];
static const os_app_t *s_qs_apps[LAUNCHER_QUICK_MAX];
static int s_qs_n, s_qs_sel;
static bool s_qs_open;

static bool is_scott(void)
{
    return s_skin == OS_LAUNCHER_SKIN_SCOTT;
}

static bool is_night(void)
{
    return s_skin == OS_LAUNCHER_SKIN_NIGHT;
}

static bool is_list(void)
{
    return s_layout == OS_LAUNCHER_LAYOUT_LIST;
}

static int grid_y0(void)
{
    return BAR_H + 4;
}

static uint32_t stage_color(void)
{
    if (is_scott()) {
        return S_PAPER;
    }
    if (is_night()) {
        return N_VOID;
    }
    return P_SKY;
}

static bool listed(const os_app_t *app)
{
    return !app->visible || app->visible();
}

static bool name_match(const os_app_t *app)
{
    if (!s_query[0]) {
        return true;
    }
    char q[SEARCH_MAX], n[40];
    strlcpy(q, s_query, sizeof(q));
    strlcpy(n, app->name, sizeof(n));
    for (char *p = q; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    for (char *p = n; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    return strstr(n, q) != NULL;
}

static const os_app_t *find_id(const char *id)
{
    if (!id) {
        return NULL;
    }
    for (int i = 0; i < os_app_count; i++) {
        if (!strcmp(os_apps[i]->id, id) && listed(os_apps[i])) {
            return os_apps[i];
        }
    }
    return NULL;
}

// Rebuilds the list; true if membership changed. Selection stays on its app.
static bool collect(void)
{
    const os_app_t *sel = s_count ? s_list[s_sel < s_count ? s_sel : 0] : NULL;
    const os_app_t *next[LIST_MAX];
    int n = 0;

    if (s_mode == MODE_FAV) {
        for (int i = 0; i < launcher_fav_count() && n < LIST_MAX; i++) {
            const os_app_t *a = find_id(launcher_fav_at(i));
            if (a && name_match(a)) {
                next[n++] = a;
            }
        }
    } else if (s_mode == MODE_RECENT) {
        for (int i = 0; i < launcher_recent_count() && n < LIST_MAX; i++) {
            const os_app_t *a = find_id(launcher_recent_at(i));
            if (a && name_match(a)) {
                next[n++] = a;
            }
        }
    } else {
        for (int i = 0; i < os_app_count && n < LIST_MAX; i++) {
            if (listed(os_apps[i]) && name_match(os_apps[i])) {
                next[n++] = os_apps[i];
            }
        }
    }

    if (n == s_count && !memcmp(next, s_list, n * sizeof(next[0]))) {
        return false;
    }
    memcpy(s_list, next, n * sizeof(next[0]));
    s_count = n;
    s_sel = 0;
    for (int i = 0; i < n; i++) {
        if (s_list[i] == sel) {
            s_sel = i;
        }
    }
    return true;
}

static void leds_off(void)
{
    bsp_rgb_fill(0, 0, 0);
    bsp_rgb_show();
}

static void leds_pulse(uint32_t col)
{
    uint8_t r = ((col >> 16) & 0xFF) * OS_LED_MAX / 255;
    uint8_t g = ((col >> 8) & 0xFF) * OS_LED_MAX / 255;
    uint8_t b = (col & 0xFF) * OS_LED_MAX / 255;
    bsp_rgb_fill(r, g, b);
    bsp_rgb_show();
}

static void kick_focus_fx(void)
{
    if (!is_scott()) {
        return;
    }
    s_bounce_left = BOUNCE_TICKS;
    s_vs_left = VS_TICKS;
    s_led_left = LED_TICKS;
    s_pulse_phase = 0;
    if (s_vs) {
        lv_obj_set_hidden(s_vs, false);
        lv_obj_set_style_text_opa(s_vs, LV_OPA_COVER, 0);
    }
    if (s_subtitle && s_sel < s_count) {
        lv_label_set_text(s_subtitle, s_list[s_sel]->name);
        lv_obj_set_hidden(s_subtitle, false);
    }
    leds_pulse(S_PINK);
}

static void style_chrome(void)
{
    bool scott = is_scott();
    bool night = is_night();
    uint32_t bar_bg = scott ? S_INK : (night ? N_PANEL : P_NAVY);
    uint32_t on = scott ? S_TEAL : (night ? N_CYAN : P_YELLOW);
    uint32_t off = scott ? S_INK_SOFT : (night ? N_DIM : 0x4A5A9C);
    uint32_t wifi_bg = scott ? S_PINK : (night ? N_TEAL : P_TEAL);
    uint32_t chip_fg = scott ? S_CREAM : (night ? N_INK : P_INK);
    uint32_t border = scott ? S_TEAL : (night ? N_CYAN : P_CREAM);

    if (s_bar) {
        lv_obj_set_style_bg_color(s_bar, lv_color_hex(bar_bg), 0);
        lv_obj_set_style_border_color(s_bar, lv_color_hex(border), 0);
    }
    for (int i = 0; i < MODE_COUNT; i++) {
        if (!s_mode_lbl[i]) {
            continue;
        }
        bool hi = (i == s_mode);
        lv_obj_set_style_text_color(s_mode_lbl[i],
                                    lv_color_hex(hi ? on : off), 0);
        lv_obj_set_style_border_width(s_mode_lbl[i],
                                      (s_focus == FOCUS_MODES && hi) ? 2 : 0, 0);
        lv_obj_set_style_border_color(s_mode_lbl[i], lv_color_hex(on), 0);
    }
    if (s_layout_chip) {
        bool hi = s_focus == FOCUS_LAYOUT;
        lv_label_set_text(s_layout_chip, is_list() ? LV_SYMBOL_LIST " List"
                                                   : LV_SYMBOL_DIRECTORY " Grid");
        lv_obj_set_style_bg_color(s_layout_chip, lv_color_hex(hi ? on : off), 0);
        lv_obj_set_style_border_width(s_layout_chip, hi ? 2 : 1, 0);
        lv_obj_set_style_border_color(s_layout_chip, lv_color_hex(on), 0);
        lv_obj_set_style_text_color(s_layout_chip, lv_color_hex(chip_fg), 0);
    }
    if (s_wifi_chip) {
        bool on_radio = os_wifi_enabled();
        bool hi = s_focus == FOCUS_WIFI;
        lv_obj_set_style_bg_color(s_wifi_chip,
                                  lv_color_hex(on_radio ? wifi_bg : off), 0);
        lv_obj_set_style_border_width(s_wifi_chip, hi ? 2 : 1, 0);
        lv_obj_set_style_border_color(s_wifi_chip,
                                      lv_color_hex(hi ? on : (scott ? S_CREAM
                                                              : night ? N_INK : P_CREAM)), 0);
        lv_label_set_text(s_wifi_chip,
                          on_radio ? LV_SYMBOL_WIFI " On" : LV_SYMBOL_WIFI " Off");
        lv_obj_set_style_text_color(s_wifi_chip, lv_color_hex(chip_fg), 0);
    }
    if (s_search_lbl) {
        if (s_query[0]) {
            char buf[36];
            snprintf(buf, sizeof(buf), LV_SYMBOL_EDIT " %s", s_query);
            lv_label_set_text(s_search_lbl, buf);
            lv_obj_set_hidden(s_search_lbl, false);
        } else {
            lv_obj_set_hidden(s_search_lbl, true);
        }
    }
}

static void set_hint(void)
{
    if (!s_hint) {
        return;
    }
    if (s_focus == FOCUS_WIFI) {
        lv_label_set_text(s_hint, "SELECT radio  " LV_SYMBOL_LEFT " view  "
                                   LV_SYMBOL_DOWN " apps");
    } else if (s_focus == FOCUS_LAYOUT) {
        lv_label_set_text(s_hint, "SELECT grid/list  "
                                   LV_SYMBOL_LEFT " modes  " LV_SYMBOL_RIGHT " Wi-Fi");
    } else if (s_focus == FOCUS_MODES) {
        lv_label_set_text(s_hint, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT
                                   " mode  SELECT search  "
                                   LV_SYMBOL_DOWN " apps");
    } else if (is_list()) {
        lv_label_set_text(s_hint,
                          LV_SYMBOL_UP LV_SYMBOL_DOWN
                          " move  SELECT open  CANCEL star  hold CANCEL switch");
    } else {
        lv_label_set_text(s_hint,
                          LV_SYMBOL_UP LV_SYMBOL_DOWN LV_SYMBOL_LEFT LV_SYMBOL_RIGHT
                          " move  SELECT open  CANCEL star");
    }
}

static void place_tile(int slot, bool focused)
{
    int bw = focused ? FOCUS_GROW : 0;
    int tw = TILE_W + bw;
    int th = s_tile_h + bw;
    int x = s_tile_base_x[slot] - bw / 2;
    int y = s_tile_base_y[slot] - bw / 2;
    if (is_scott() && focused && slot == s_focus_slot && s_bounce_left > 0) {
        int lift = (s_bounce_left > BOUNCE_TICKS / 2)
                 ? BOUNCE_PX
                 : (BOUNCE_PX * s_bounce_left) / (BOUNCE_TICKS / 2 + 1);
        y -= lift;
    }
    lv_obj_set_pos(s_tiles[slot], x, y);
    lv_obj_set_size(s_tiles[slot], tw, th);
    if (s_stripes[slot]) {
        lv_obj_set_size(s_stripes[slot], tw, STRIPE_H);
    }
    if (s_names[slot]) {
        lv_obj_set_width(s_names[slot], tw - 8);
    }
}

static void style_tile(int slot, const os_app_t *app, bool focused)
{
    lv_obj_t *t = s_tiles[slot];
    bool scott = is_scott();
    bool night = is_night();
    uint32_t accent = scott ? s_scott_accent[slot]
                    : night ? s_night_accent[slot]
                            : s_pocket_accent[slot];
    uint32_t fill, border, ink, icon_col, stripe;

    if (scott) {
        fill = focused ? S_CREAM : S_FACE;
        border = focused ? S_PINK : S_INK;
        ink = S_INK;
        icon_col = focused ? S_PINK : accent;
        stripe = focused ? S_TEAL : accent;
    } else if (night) {
        fill = focused ? N_FACE : N_PANEL;
        border = focused ? N_CYAN : N_EDGE;
        ink = N_INK;
        icon_col = focused ? N_CYAN : accent;
        stripe = focused ? N_CYAN : accent;
    } else {
        fill = focused ? P_YELLOW : P_FACE;
        border = focused ? P_RED : P_NAVY;
        ink = focused ? P_INK : P_NAVY;
        icon_col = focused ? P_INK : accent;
        stripe = focused ? P_RED : accent;
    }

    place_tile(slot, focused && s_focus == FOCUS_GRID);
    lv_obj_set_style_bg_color(t, lv_color_hex(fill), 0);
    lv_obj_set_style_border_width(t, focused ? 5 : 2, 0);
    lv_obj_set_style_border_color(t, lv_color_hex(border), 0);
    if (s_stripes[slot]) {
        lv_obj_set_style_bg_color(s_stripes[slot], lv_color_hex(stripe), 0);
    }
    lv_obj_set_style_text_color(s_names[slot], lv_color_hex(ink), 0);
    if (s_icons[slot]) {
        if (app->symbol) {
            lv_obj_set_style_text_color(s_icons[slot], lv_color_hex(icon_col), 0);
        } else {
            uint32_t recolor = scott ? S_PINK : (night ? N_CYAN : P_INK);
            lv_obj_set_style_image_recolor(s_icons[slot], lv_color_hex(recolor), 0);
            lv_obj_set_style_image_recolor_opa(s_icons[slot],
                                               focused ? (scott || night ? LV_OPA_60 : LV_OPA_COVER)
                                                       : LV_OPA_TRANSP, 0);
        }
    }
    if (s_stars[slot]) {
        bool fav = launcher_fav_has(app->id);
        lv_obj_set_hidden(s_stars[slot], !fav);
        lv_obj_set_style_text_color(s_stars[slot],
                                    lv_color_hex(scott ? S_PINK
                                                : night ? N_AMBER : P_YELLOW), 0);
    }
}

static void layout_speed_lines(int focus_slot)
{
    if (!is_scott() || is_list()) {
        for (int i = 0; i < SPEED_N; i++) {
            if (s_speed[i]) {
                lv_obj_set_hidden(s_speed[i], true);
            }
        }
        return;
    }
    if (focus_slot < 0 || focus_slot >= PER_PAGE) {
        for (int i = 0; i < SPEED_N; i++) {
            if (s_speed[i]) {
                lv_obj_set_hidden(s_speed[i], true);
            }
        }
        return;
    }
    int tx = s_tile_base_x[focus_slot];
    int ty = s_tile_base_y[focus_slot];
    static const int16_t offs[SPEED_N] = { -10, -4, 8, 18, 28 };
    static const int16_t widths[SPEED_N] = { 28, 40, 22, 36, 18 };
    for (int i = 0; i < SPEED_N; i++) {
        if (!s_speed[i]) {
            continue;
        }
        int w = widths[i];
        int x = (focus_slot % COLS) == 0 ? tx + TILE_W + 2
              : (focus_slot % COLS) == COLS - 1 ? tx - w - 2
              : tx + TILE_W + 2;
        if ((focus_slot % COLS) == 1 && (i & 1)) {
            x = tx - w - 2;
        }
        lv_obj_set_hidden(s_speed[i], false);
        lv_obj_set_pos(s_speed[i], x, ty + 16 + offs[i]);
        lv_obj_set_size(s_speed[i], w, i == 2 ? 3 : 2);
    }
}

static void apply_bounce(void)
{
    if (!is_scott() || is_list()) {
        return;
    }
    for (int i = 0; i < PER_PAGE; i++) {
        if (!s_tiles[i] || lv_obj_is_hidden(s_tiles[i])) {
            continue;
        }
        bool focused = (s_focus == FOCUS_GRID && i == s_focus_slot);
        place_tile(i, focused);
    }
}

static void wire_icon(int slot, const os_app_t *app)
{
    bool scott = is_scott();
    bool night = is_night();
    bool want_label = app->symbol != NULL;
    bool same = s_slot_app[slot] == app && s_icons[slot]
             && s_icon_label[slot] == want_label;

    if (same) {
        if (want_label) {
            lv_label_set_text(s_icons[slot], app->symbol);
        } else {
            lv_image_set_src(s_icons[slot], app->icon);
        }
        lv_obj_align(s_icons[slot], LV_ALIGN_CENTER, 0, scott ? -6 : -8);
        return;
    }
    if (s_icons[slot]) {
        lv_obj_delete(s_icons[slot]);
        s_icons[slot] = NULL;
    }
    if (want_label) {
        s_icons[slot] = lv_label_create(s_tiles[slot]);
        lv_obj_set_style_text_font(s_icons[slot], &lv_font_montserrat_20, 0);
        lv_label_set_text(s_icons[slot], app->symbol);
        if (night) {
            lv_obj_set_style_text_color(s_icons[slot], lv_color_hex(N_CYAN), 0);
        }
    } else {
        s_icons[slot] = lv_image_create(s_tiles[slot]);
        lv_image_set_src(s_icons[slot], app->icon);
    }
    lv_obj_align(s_icons[slot], LV_ALIGN_CENTER, 0, scott ? -6 : -8);
    s_slot_app[slot] = app;
    s_icon_label[slot] = want_label;
}

static void rebuild_dots(int page)
{
    bool scott = is_scott();
    bool night = is_night();
    int pages = s_count ? (s_count + PER_PAGE - 1) / PER_PAGE : 1;
    lv_obj_clean(s_dots);
    lv_obj_set_hidden(s_dots, is_list() || pages < 2);
    for (int p = 0; p < pages; p++) {
        lv_obj_t *d = lv_obj_create(s_dots);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, p == page ? (scott ? 14 : 16) : 6, 6);
        lv_obj_set_style_radius(d, scott ? 0 : 3, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        uint32_t on = scott ? S_PINK : (night ? N_CYAN : P_YELLOW);
        uint32_t off = scott ? S_INK_SOFT : (night ? N_EDGE : P_NAVY);
        lv_obj_set_style_bg_color(d, lv_color_hex(p == page ? on : off), 0);
        if (p == page) {
            lv_obj_set_style_border_width(d, 1, 0);
            lv_obj_set_style_border_color(d,
                lv_color_hex(scott ? S_INK : (night ? N_INK : P_RED)), 0);
        }
    }
}

static void list_row(int i, ui_row_t *r, void *ctx)
{
    (void)ctx;
    if (i < 0 || i >= s_count) {
        return;
    }
    const os_app_t *app = s_list[i];
    strlcpy(r->title, app->name, sizeof(r->title));
    if (app->symbol) {
        strlcpy(r->sub, app->symbol, sizeof(r->sub));
    } else {
        strlcpy(r->sub, app->id, sizeof(r->sub));
    }
    if (launcher_fav_has(app->id)) {
        strlcpy(r->right, "*", sizeof(r->right));
        r->right_color = COL_YELLOW;
    }
    if (i == s_sel) {
        r->title_color = is_night() ? COL_BLUE : COL_GREEN;
    }
}

static void sync_list_sel(void)
{
    if (!s_vlist) {
        return;
    }
    ui_list_set_count(s_vlist, s_count);
    if (s_count > 0) {
        ui_list_select(s_vlist, s_sel);
    }
}

static void apply_layout_visibility(void)
{
    bool list = is_list();
    if (list) {
        for (int i = 0; i < PER_PAGE; i++) {
            if (s_tiles[i]) {
                lv_obj_set_hidden(s_tiles[i], true);
            }
        }
        for (int i = 0; i < SPEED_N; i++) {
            if (s_speed[i]) {
                lv_obj_set_hidden(s_speed[i], true);
            }
        }
        if (s_vs) {
            lv_obj_set_hidden(s_vs, true);
        }
        if (s_subtitle) {
            lv_obj_set_hidden(s_subtitle, true);
        }
    }
    if (s_vlist) {
        ui_list_show(s_vlist, list);
    }
    if (s_dots) {
        lv_obj_set_hidden(s_dots, list || (s_count <= PER_PAGE));
    }
}

static void render(void)
{
    int page = s_count ? s_sel / PER_PAGE : 0;
    bool list = is_list();
    bool page_changed = (page != s_page);
    bool focus_only = !page_changed && !list && s_prev_sel >= 0
                   && (s_prev_sel / PER_PAGE) == page
                   && s_focus == FOCUS_GRID;

    if (list) {
        s_page = page;
        apply_layout_visibility();
        sync_list_sel();
        if (s_empty) {
            lv_obj_set_hidden(s_empty, true);
        }
        style_chrome();
        set_hint();
        s_prev_sel = s_sel;
        return;
    }

    apply_layout_visibility();

    if (page_changed) {
        s_page = page;
        for (int i = 0; i < PER_PAGE; i++) {
            int idx = page * PER_PAGE + i;
            lv_obj_t *t = s_tiles[i];
            if (idx >= s_count) {
                lv_obj_set_hidden(t, true);
                s_slot_app[i] = NULL;
                continue;
            }
            const os_app_t *app = s_list[idx];
            lv_obj_set_hidden(t, false);
            lv_label_set_text(s_names[i], app->name);
            wire_icon(i, app);
        }
        rebuild_dots(page);
    }

    s_focus_slot = (s_sel >= 0 && s_sel < s_count && s_focus == FOCUS_GRID)
                 ? (s_sel % PER_PAGE) : -1;

    if (focus_only) {
        int old_slot = s_prev_sel % PER_PAGE;
        int new_slot = s_sel % PER_PAGE;
        int old_idx = page * PER_PAGE + old_slot;
        int new_idx = page * PER_PAGE + new_slot;
        if (old_idx < s_count && old_slot != new_slot) {
            style_tile(old_slot, s_list[old_idx], false);
        }
        if (new_idx < s_count) {
            style_tile(new_slot, s_list[new_idx], s_focus == FOCUS_GRID);
        }
    } else {
        for (int i = 0; i < PER_PAGE; i++) {
            int idx = page * PER_PAGE + i;
            if (idx < s_count && !lv_obj_is_hidden(s_tiles[i])) {
                style_tile(i, s_list[idx], s_focus == FOCUS_GRID && idx == s_sel);
            }
        }
    }

    if (s_empty) {
        if (s_count == 0) {
            const char *msg = s_query[0] ? "No apps match"
                            : s_mode == MODE_FAV ? "No favorites yet — CANCEL stars one"
                            : s_mode == MODE_RECENT ? "Nothing recent yet"
                            : "No apps";
            lv_label_set_text(s_empty, msg);
            lv_obj_set_hidden(s_empty, false);
        } else {
            lv_obj_set_hidden(s_empty, true);
        }
    }
    layout_speed_lines(s_focus_slot);
    apply_bounce();
    style_chrome();
    set_hint();

    if (is_scott() && s_subtitle && s_sel < s_count && s_vs_left <= 0 && !list) {
        lv_label_set_text(s_subtitle, s_list[s_sel]->name);
        lv_obj_set_hidden(s_subtitle, false);
    }
    s_prev_sel = s_sel;
}

static void open_search(void)
{
    if (s_kb) {
        return;
    }
    s_kb = ui_kb_create(s_root, "Search apps", SEARCH_MAX - 1);
    ui_kb_set_text(s_kb, s_query);
}

static void close_search(bool apply)
{
    if (!s_kb) {
        return;
    }
    if (apply) {
        strlcpy(s_query, ui_kb_text(s_kb), sizeof(s_query));
    }
    ui_kb_delete(s_kb);
    s_kb = NULL;
    s_page = -1;
    s_prev_sel = -1;
    collect();
    render();
    kick_focus_fx();
}

static void toggle_wifi(void)
{
    bool on = !os_wifi_enabled();
    os_wifi_set_enabled(on);
    os_toast(on ? "Wi-Fi on — joins saved network" : "Wi-Fi off — better for emu");
    style_chrome();
}

static void toggle_layout(void)
{
    int next = is_list() ? OS_LAUNCHER_LAYOUT_GRID : OS_LAUNCHER_LAYOUT_LIST;
    os_setting_set(OS_SET_LAUNCHER_LAYOUT, next);
    s_layout = next;
    s_page = -1;
    s_prev_sel = -1;
    os_toast(next == OS_LAUNCHER_LAYOUT_LIST ? "List view" : "Grid view");
    render();
    kick_focus_fx();
}

static void toggle_fav(void)
{
    if (s_sel < 0 || s_sel >= s_count) {
        return;
    }
    const os_app_t *app = s_list[s_sel];
    bool now = launcher_fav_toggle(app->id);
    os_toast(now ? "Starred %s" : "Unstarred %s", app->name);
    if (s_mode == MODE_FAV) {
        s_page = -1;
        s_prev_sel = -1;
        collect();
    }
    render();
}

static void launch_sel(void)
{
    if (s_sel < 0 || s_sel >= s_count) {
        return;
    }
    const os_app_t *app = s_list[s_sel];
    launcher_recent_push(app->id);
    if (is_scott()) {
        leds_pulse(S_TEAL);
    }
    os_launch(app);
}

static void enter(lv_obj_t *root)
{
    s_root = root;
    s_page = -1;
    s_prev_sel = -1;
    s_focus = FOCUS_GRID;
    s_kb = NULL;
    s_vlist = NULL;
    s_bounce_left = s_vs_left = s_led_left = s_pulse_phase = 0;
    s_focus_slot = -1;
    memset(s_slot_app, 0, sizeof(s_slot_app));

    s_skin = os_setting(OS_SET_LAUNCHER_SKIN);
    if (s_skin < OS_LAUNCHER_SKIN_POCKET || s_skin > OS_LAUNCHER_SKIN_NIGHT) {
        s_skin = OS_LAUNCHER_SKIN_POCKET;
    }
    s_layout = os_setting(OS_SET_LAUNCHER_LAYOUT);
    if (s_layout != OS_LAUNCHER_LAYOUT_LIST) {
        s_layout = OS_LAUNCHER_LAYOUT_GRID;
    }
    s_tile_h = is_scott() ? 68 : 70;
    launcher_prefs_load();
    collect();
    if (s_sel >= s_count) {
        s_sel = 0;
    }

    bool scott = is_scott();
    bool night = is_night();
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(stage_color()), 0);

    s_bar = lv_obj_create(root);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_pos(s_bar, 0, 0);
    lv_obj_set_size(s_bar, OS_ROOT_W, BAR_H);
    lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(s_bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(s_bar, 2, 0);
    lv_obj_set_scrollable(s_bar, false);

    static const int mode_x[MODE_COUNT] = { 4, 40, 76 };
    for (int i = 0; i < MODE_COUNT; i++) {
        lv_obj_t *l = lv_label_create(s_bar);
        lv_obj_set_style_text_font(l, &sol_mono_12, 0);
        lv_label_set_text(l, s_mode_names[i]);
        lv_obj_set_style_pad_hor(l, 3, 0);
        lv_obj_set_style_pad_ver(l, 2, 0);
        lv_obj_set_style_border_side(l, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, mode_x[i], 0);
        s_mode_lbl[i] = l;
    }

    s_wifi_chip = lv_label_create(s_bar);
    lv_obj_set_style_text_font(s_wifi_chip, &sol_mono_12, 0);
    lv_obj_set_style_bg_opa(s_wifi_chip, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_wifi_chip, 5, 0);
    lv_obj_set_style_pad_ver(s_wifi_chip, 2, 0);
    lv_obj_set_style_radius(s_wifi_chip, scott ? 2 : (night ? 4 : 6), 0);
    lv_obj_align(s_wifi_chip, LV_ALIGN_RIGHT_MID, -4, 0);

    s_layout_chip = lv_label_create(s_bar);
    lv_obj_set_style_text_font(s_layout_chip, &sol_mono_12, 0);
    lv_obj_set_style_bg_opa(s_layout_chip, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_layout_chip, 5, 0);
    lv_obj_set_style_pad_ver(s_layout_chip, 2, 0);
    lv_obj_set_style_radius(s_layout_chip, scott ? 2 : (night ? 4 : 6), 0);
    lv_obj_align(s_layout_chip, LV_ALIGN_RIGHT_MID, -72, 0);

    s_search_lbl = lv_label_create(s_bar);
    lv_obj_set_style_text_font(s_search_lbl, &sol_mono_12, 0);
    lv_obj_set_style_text_color(s_search_lbl,
                                lv_color_hex(scott ? S_PINK : (night ? N_CYAN : P_CREAM)), 0);
    lv_label_set_text(s_search_lbl, "");
    lv_obj_align(s_search_lbl, LV_ALIGN_LEFT_MID, 130, 0);
    lv_obj_set_hidden(s_search_lbl, true);

    if (scott) {
        for (int i = 0; i < SPEED_N; i++) {
            lv_obj_t *ln = lv_obj_create(root);
            lv_obj_remove_style_all(ln);
            lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(ln, lv_color_hex(S_INK), 0);
            lv_obj_set_scrollable(ln, false);
            lv_obj_set_hidden(ln, true);
            s_speed[i] = ln;
        }
        s_vs = lv_label_create(root);
        lv_obj_set_style_text_font(s_vs, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(s_vs, lv_color_hex(S_PINK), 0);
        lv_label_set_text(s_vs, "VS");
        lv_obj_align(s_vs, LV_ALIGN_TOP_RIGHT, -10, BAR_H + 1);
        lv_obj_set_hidden(s_vs, true);

        s_subtitle = lv_label_create(root);
        lv_obj_set_style_text_font(s_subtitle, &sol_mono_12, 0);
        lv_obj_set_style_text_color(s_subtitle, lv_color_hex(S_PINK), 0);
        lv_label_set_text(s_subtitle, "");
        lv_obj_align(s_subtitle, LV_ALIGN_TOP_RIGHT, -36, BAR_H + 4);
        lv_obj_set_hidden(s_subtitle, true);
    } else {
        for (int i = 0; i < SPEED_N; i++) {
            s_speed[i] = NULL;
        }
        s_vs = s_subtitle = NULL;
    }

    s_empty = lv_label_create(root);
    lv_obj_set_style_text_font(s_empty, &sol_font_14, 0);
    lv_obj_set_style_text_color(s_empty,
                                lv_color_hex(scott ? S_INK_SOFT
                                            : night ? N_DIM : P_NAVY), 0);
    lv_obj_set_width(s_empty, OS_ROOT_W - 24);
    lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_empty, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(s_empty, "");
    lv_obj_align(s_empty, LV_ALIGN_CENTER, 0, -8);
    lv_obj_set_hidden(s_empty, true);

    int x0 = (OS_ROOT_W - COLS * TILE_W - (COLS - 1) * GAP) / 2;
    int y0 = grid_y0();
    for (int i = 0; i < PER_PAGE; i++) {
        int x = x0 + (i % COLS) * (TILE_W + GAP);
        int y = y0 + (i / COLS) * (s_tile_h + GAP);
        s_tile_base_x[i] = x;
        s_tile_base_y[i] = y;

        lv_obj_t *t = lv_obj_create(root);
        lv_obj_remove_style_all(t);
        lv_obj_set_pos(t, x, y);
        lv_obj_set_size(t, TILE_W, s_tile_h);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(t,
            lv_color_hex(scott ? S_FACE : (night ? N_FACE : P_FACE)), 0);
        lv_obj_set_style_border_width(t, 2, 0);
        lv_obj_set_style_border_color(t,
            lv_color_hex(scott ? S_INK : (night ? N_EDGE : P_NAVY)), 0);
        lv_obj_set_style_radius(t, scott ? 2 : (night ? 6 : 10), 0);
        lv_obj_set_style_pad_all(t, 0, 0);
        lv_obj_set_scrollable(t, false);
        s_tiles[i] = t;

        lv_obj_t *stripe = lv_obj_create(t);
        lv_obj_remove_style_all(stripe);
        lv_obj_set_pos(stripe, 0, 0);
        lv_obj_set_size(stripe, TILE_W, STRIPE_H);
        lv_obj_set_style_bg_opa(stripe, LV_OPA_COVER, 0);
        uint32_t acc = scott ? s_scott_accent[i]
                     : night ? s_night_accent[i]
                             : s_pocket_accent[i];
        lv_obj_set_style_bg_color(stripe, lv_color_hex(acc), 0);
        lv_obj_set_scrollable(stripe, false);
        s_stripes[i] = stripe;

        s_icons[i] = NULL;

        lv_obj_t *star = lv_label_create(t);
        lv_obj_set_style_text_font(star, &sol_mono_12, 0);
        lv_label_set_text(star, "*");
        lv_obj_align(star, LV_ALIGN_TOP_RIGHT, -3, STRIPE_H + 1);
        lv_obj_set_hidden(star, true);
        s_stars[i] = star;

        lv_obj_t *name = lv_label_create(t);
        lv_obj_set_style_text_font(name, &sol_font_14, 0);
        lv_obj_set_style_text_color(name,
            lv_color_hex(scott ? S_INK : (night ? N_INK : P_NAVY)), 0);
        lv_label_set_text(name, "");
        lv_obj_set_width(name, TILE_W - 8);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(name, LV_ALIGN_BOTTOM_MID, 0, scott ? -3 : -4);
        s_names[i] = name;
    }

    s_vlist = ui_list_create_at(root, 0, BAR_H + 2,
                                OS_ROOT_W, OS_ROOT_H - BAR_H - 2 - UI_HINT_H - 4,
                                list_row, NULL);
    ui_list_set_empty(s_vlist, "No apps");
    ui_list_show(s_vlist, false);

    s_dots = lv_obj_create(root);
    lv_obj_remove_style_all(s_dots);
    lv_obj_set_size(s_dots, 120, 8);
    lv_obj_align(s_dots, LV_ALIGN_BOTTOM_MID, 0, -UI_HINT_H - 4);
    lv_obj_set_flex_flow(s_dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_dots, 4, 0);

    s_hint_bar = lv_obj_create(root);
    lv_obj_remove_style_all(s_hint_bar);
    lv_obj_set_size(s_hint_bar, OS_ROOT_W, UI_HINT_H);
    lv_obj_align(s_hint_bar, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_opa(s_hint_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_hint_bar,
        lv_color_hex(scott ? S_INK : (night ? N_PANEL : P_CREAM)), 0);
    lv_obj_set_style_border_side(s_hint_bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(s_hint_bar, 2, 0);
    lv_obj_set_style_border_color(s_hint_bar,
        lv_color_hex(scott ? S_PINK : (night ? N_CYAN : P_NAVY)), 0);
    lv_obj_set_scrollable(s_hint_bar, false);

    s_hint = lv_label_create(s_hint_bar);
    lv_obj_set_style_text_font(s_hint, &sol_mono_12, 0);
    lv_obj_set_style_text_color(s_hint,
        lv_color_hex(scott ? S_CREAM : (night ? N_INK : P_NAVY)), 0);
    lv_obj_align(s_hint, LV_ALIGN_LEFT_MID, 6, 0);

    render();
    kick_focus_fx();
}

static void exit_app(void)
{
    if (s_kb) {
        ui_kb_delete(s_kb);
        s_kb = NULL;
    }
    if (is_scott()) {
        leds_off();
    }
    s_bounce_left = s_vs_left = s_led_left = 0;
    s_root = NULL;
    s_vlist = NULL;     // LVGL deletes with root
    for (int i = 0; i < SPEED_N; i++) {
        s_speed[i] = NULL;
    }
    s_bar = s_wifi_chip = s_layout_chip = s_search_lbl = s_empty = s_vs = s_subtitle = NULL;
    s_dots = s_hint_bar = s_hint = NULL;
    for (int i = 0; i < MODE_COUNT; i++) {
        s_mode_lbl[i] = NULL;
    }
    for (int i = 0; i < PER_PAGE; i++) {
        s_tiles[i] = s_stripes[i] = s_icons[i] = s_names[i] = s_stars[i] = NULL;
        s_slot_app[i] = NULL;
    }
    s_prev_sel = -1;
}

static bool key_wifi(os_key_t k, bool repeat)
{
    switch (k) {
    case OS_KEY_LEFT:
        s_focus = FOCUS_LAYOUT;
        style_chrome();
        set_hint();
        return true;
    case OS_KEY_DOWN:
    case OS_KEY_BACK:
        if (!repeat || k == OS_KEY_DOWN) {
            s_focus = FOCUS_GRID;
            render();
        }
        return true;
    case OS_KEY_SELECT:
        if (!repeat) {
            toggle_wifi();
        }
        return true;
    default:
        return true;
    }
}

static bool key_layout(os_key_t k, bool repeat)
{
    switch (k) {
    case OS_KEY_LEFT:
        s_focus = FOCUS_MODES;
        style_chrome();
        set_hint();
        return true;
    case OS_KEY_RIGHT:
        s_focus = FOCUS_WIFI;
        style_chrome();
        set_hint();
        return true;
    case OS_KEY_DOWN:
    case OS_KEY_BACK:
        if (!repeat || k == OS_KEY_DOWN) {
            s_focus = FOCUS_GRID;
            render();
        }
        return true;
    case OS_KEY_SELECT:
        if (!repeat) {
            toggle_layout();
        }
        return true;
    default:
        return true;
    }
}

static bool key_modes(os_key_t k, bool repeat)
{
    if (repeat && (k == OS_KEY_SELECT || k == OS_KEY_BACK)) {
        return true;
    }
    switch (k) {
    case OS_KEY_RIGHT:
        if (s_mode == MODE_RECENT) {
            s_focus = FOCUS_LAYOUT;
            style_chrome();
            set_hint();
            return true;
        }
        s_mode = (s_mode + 1) % MODE_COUNT;
        s_page = -1;
        s_prev_sel = -1;
        collect();
        render();
        return true;
    case OS_KEY_LEFT: {
        s_mode = (s_mode + MODE_COUNT - 1) % MODE_COUNT;
        s_page = -1;
        s_prev_sel = -1;
        collect();
        render();
        return true;
    }
    case OS_KEY_DOWN:
    case OS_KEY_BACK:
        s_focus = FOCUS_GRID;
        render();
        return true;
    case OS_KEY_SELECT:
        open_search();
        return true;
    default:
        return true;
    }
}

static bool key(os_key_t k, bool repeat)
{
    if (s_kb) {
        ui_kb_result_t r = ui_kb_key(s_kb, k, repeat);
        if (r == UI_KB_DONE) {
            close_search(true);
        } else if (r == UI_KB_CANCEL) {
            close_search(false);
        }
        return true;
    }

    if (s_focus == FOCUS_WIFI) {
        return key_wifi(k, repeat);
    }
    if (s_focus == FOCUS_LAYOUT) {
        return key_layout(k, repeat);
    }
    if (s_focus == FOCUS_MODES) {
        return key_modes(k, repeat);
    }

    if (is_list()) {
        if (k == OS_KEY_UP && s_count > 0 && s_sel == 0 && !repeat) {
            s_focus = FOCUS_MODES;
            render();
            return true;
        }
        if (k == OS_KEY_UP || k == OS_KEY_DOWN) {
            if (s_vlist && ui_list_key(s_vlist, k, repeat)) {
                s_sel = ui_list_selected(s_vlist);
                s_prev_sel = s_sel;
                set_hint();
            }
            return true;
        }
        if (k == OS_KEY_SELECT && !repeat) {
            launch_sel();
            return true;
        }
        if (k == OS_KEY_BACK && !repeat) {
            toggle_fav();
            return true;
        }
        return true;
    }

    int n = s_sel;
    switch (k) {
    case OS_KEY_LEFT:  n--; break;
    case OS_KEY_RIGHT: n++; break;
    case OS_KEY_UP:
        if (s_count == 0 || s_sel < COLS) {
            s_focus = FOCUS_MODES;
            render();
            return true;
        }
        n -= COLS;
        break;
    case OS_KEY_DOWN:  n += COLS; break;
    case OS_KEY_SELECT:
        if (!repeat) {
            launch_sel();
        }
        return true;
    case OS_KEY_BACK:
        if (!repeat) {
            toggle_fav();
        }
        return true;
    default:
        return true;
    }

    if (s_count <= 0) {
        return true;
    }
    if (n < 0) {
        n = repeat ? 0 : (k == OS_KEY_LEFT ? s_count - 1 : s_sel);
    } else if (n >= s_count) {
        n = repeat ? s_count - 1 : (k == OS_KEY_RIGHT ? 0 : s_count - 1);
    }
    if (n != s_sel) {
        s_sel = n;
        render();
        kick_focus_fx();
    }
    return true;
}

static void tick(void)
{
    int skin = os_setting(OS_SET_LAUNCHER_SKIN);
    if (skin != s_skin && skin >= OS_LAUNCHER_SKIN_POCKET
        && skin <= OS_LAUNCHER_SKIN_NIGHT) {
        s_skin = skin;
    }
    int layout = os_setting(OS_SET_LAUNCHER_LAYOUT);
    if (layout != s_layout
        && (layout == OS_LAUNCHER_LAYOUT_GRID || layout == OS_LAUNCHER_LAYOUT_LIST)) {
        // Settings changed view while away; next enter rebuilds.
        s_layout = layout;
    }

    if (collect()) {
        s_page = -1;
        s_prev_sel = -1;
        render();
        kick_focus_fx();
    } else {
        style_chrome();
    }

    if (!is_scott() || s_kb || is_list()) {
        return;
    }

    if (s_bounce_left > 0) {
        s_bounce_left--;
        apply_bounce();
    }
    if (s_vs_left > 0) {
        s_vs_left--;
        if (s_vs) {
            bool show = (s_vs_left > VS_TICKS / 2) || (s_vs_left & 1);
            lv_obj_set_hidden(s_vs, !show);
            lv_obj_set_style_text_opa(s_vs,
                                      s_vs_left > 1 ? LV_OPA_COVER : LV_OPA_50, 0);
        }
        if (s_vs_left == 0 && s_vs) {
            lv_obj_set_hidden(s_vs, true);
        }
    }
    if (s_led_left > 0) {
        s_led_left--;
        if (s_led_left == LED_TICKS - 2) {
            leds_pulse(S_TEAL);
        } else if (s_led_left == 0) {
            leds_off();
        }
    }
    s_pulse_phase = (s_pulse_phase + 1) & 7;
    lv_opa_t line_opa = (s_pulse_phase < 4)
                      ? (LV_OPA_40 + s_pulse_phase * 20)
                      : (LV_OPA_COVER - (s_pulse_phase - 4) * 20);
    for (int i = 0; i < SPEED_N; i++) {
        if (s_speed[i] && !lv_obj_is_hidden(s_speed[i])) {
            lv_obj_set_style_bg_opa(s_speed[i], line_opa, 0);
        }
    }
    if (s_focus_slot >= 0 && s_stripes[s_focus_slot]) {
        lv_opa_t stripe_opa = (s_pulse_phase & 1) ? LV_OPA_COVER : LV_OPA_80;
        lv_obj_set_style_bg_opa(s_stripes[s_focus_slot], stripe_opa, 0);
    }
}

const os_app_t os_launcher = {
    .id = "launcher",
    .name = "Apps",
    .on_enter = enter,
    .on_exit = exit_app,
    .on_key = key,
    .on_tick = tick,
};

/* ---- Hold-CANCEL quick switcher (last 4 recents) ---- */

static void qs_style_rows(void)
{
    for (int i = 0; i < s_qs_n; i++) {
        bool hi = (i == s_qs_sel);
        lv_obj_set_style_bg_color(s_qs_row[i],
                                  lv_color_hex(hi ? 0x243048 : 0x151C2E), 0);
        lv_obj_set_style_border_width(s_qs_row[i], hi ? 3 : 1, 0);
        lv_obj_set_style_border_color(s_qs_row[i],
                                      lv_color_hex(hi ? 0x3DDCFF : 0x2A3550), 0);
        if (s_qs_lbl[i]) {
            lv_obj_set_style_text_color(s_qs_lbl[i],
                                        lv_color_hex(hi ? 0x3DDCFF : 0xE8EEF8), 0);
        }
    }
}

static void qs_close_ui(void)
{
    if (s_qs_root) {
        lv_obj_delete(s_qs_root);
        s_qs_root = NULL;
    }
    for (int i = 0; i < LAUNCHER_QUICK_MAX; i++) {
        s_qs_row[i] = s_qs_lbl[i] = NULL;
        s_qs_apps[i] = NULL;
    }
    s_qs_n = s_qs_sel = 0;
    s_qs_open = false;
}

static void qs_on_close(void)
{
    qs_close_ui();
}

static bool qs_on_key(os_key_t key, bool repeat)
{
    if (key == OS_KEY_BACK) {
        return repeat;          // press closes
    }
    if (key == OS_KEY_UP || key == OS_KEY_DOWN) {
        if (!s_qs_n) {
            return true;
        }
        int n = s_qs_sel + (key == OS_KEY_DOWN ? 1 : -1);
        if (n < 0) {
            n = repeat ? 0 : s_qs_n - 1;
        } else if (n >= s_qs_n) {
            n = repeat ? s_qs_n - 1 : 0;
        }
        s_qs_sel = n;
        qs_style_rows();
        return true;
    }
    if (key == OS_KEY_SELECT && !repeat) {
        if (s_qs_sel >= 0 && s_qs_sel < s_qs_n && s_qs_apps[s_qs_sel]) {
            const os_app_t *app = s_qs_apps[s_qs_sel];
            launcher_recent_push(app->id);
            os_overlay_close();
            os_launch(app);
            return true;
        }
        return false;
    }
    return true;
}

static const os_overlay_t s_qs_overlay = {
    .on_key = qs_on_key,
    .on_close = qs_on_close,
};

void launcher_quick_switch_open(void)
{
    if (s_qs_open || os_overlay()) {
        return;
    }
    launcher_prefs_load();
    s_qs_n = 0;
    for (int i = 0; i < launcher_recent_count() && s_qs_n < LAUNCHER_QUICK_MAX; i++) {
        const os_app_t *a = find_id(launcher_recent_at(i));
        if (a) {
            s_qs_apps[s_qs_n++] = a;
        }
    }
    if (s_qs_n == 0) {
        os_toast("No recent apps yet");
        return;
    }

    s_qs_sel = 0;
    s_qs_root = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_qs_root);
    lv_obj_set_size(s_qs_root, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_opa(s_qs_root, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(s_qs_root, lv_color_black(), 0);
    lv_obj_set_scrollable(s_qs_root, false);

    const int box_w = 240;
    const int row_h = 36;
    const int box_h = 28 + s_qs_n * row_h + 10;
    lv_obj_t *box = lv_obj_create(s_qs_root);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, box_w, box_h);
    lv_obj_center(box);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x0B1020), 0);
    lv_obj_set_style_border_width(box, 2, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(0x3DDCFF), 0);
    lv_obj_set_style_radius(box, 6, 0);
    lv_obj_set_scrollable(box, false);

    lv_obj_t *title = lv_label_create(box);
    lv_obj_set_style_text_font(title, &sol_mono_12, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x3DDCFF), 0);
    lv_label_set_text(title, "Quick switch — last apps");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 6);

    for (int i = 0; i < s_qs_n; i++) {
        lv_obj_t *row = lv_obj_create(box);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, box_w - 16, row_h - 4);
        lv_obj_set_pos(row, 8, 26 + i * row_h);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 4, 0);
        lv_obj_set_scrollable(row, false);
        s_qs_row[i] = row;

        lv_obj_t *lbl = lv_label_create(row);
        lv_obj_set_style_text_font(lbl, &sol_font_14, 0);
        char buf[48];
        snprintf(buf, sizeof(buf), "%s  %s",
                 s_qs_apps[i]->symbol ? s_qs_apps[i]->symbol : LV_SYMBOL_FILE,
                 s_qs_apps[i]->name);
        lv_label_set_text(lbl, buf);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 8, 0);
        s_qs_lbl[i] = lbl;
    }
    qs_style_rows();
    s_qs_open = true;
    os_overlay_open(&s_qs_overlay);
}
