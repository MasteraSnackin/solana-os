// App browser: paged 3×2 grid of every registered app (but those whose
// visible() says no, e.g. Beacon on a badge that isn't one).
//
// Modes: All / Favorites / Recent, with optional name search. BACK stars the
// focused app; chrome bar LEFT/RIGHT cycles modes, SELECT opens search, and
// the Wi-Fi chip toggles the radio before a heavy emu. Skin (pocket-battle or
// Scott vs World) comes from Settings → Launcher skin.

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

enum { MODE_ALL, MODE_FAV, MODE_RECENT, MODE_COUNT };
enum { FOCUS_GRID, FOCUS_MODES, FOCUS_WIFI };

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

static const uint32_t s_pocket_accent[PER_PAGE] = {
    P_RED, P_YELLOW, P_BLUE, P_TEAL, P_ORANGE, P_BLUE
};
static const uint32_t s_scott_accent[PER_PAGE] = {
    S_PINK, S_TEAL, S_PINK, S_TEAL, S_PINK, S_TEAL
};
static const char *const s_mode_names[MODE_COUNT] = { "All", "Fav", "Recent" };

static lv_obj_t *s_root, *s_tiles[PER_PAGE], *s_stripes[PER_PAGE];
static lv_obj_t *s_icons[PER_PAGE], *s_names[PER_PAGE], *s_stars[PER_PAGE];
static lv_obj_t *s_dots, *s_hint_bar, *s_hint;
static lv_obj_t *s_bar, *s_mode_lbl[MODE_COUNT], *s_wifi_chip, *s_search_lbl;
static lv_obj_t *s_empty, *s_vs, *s_subtitle, *s_speed[SPEED_N];
static ui_kb_t *s_kb;
static int s_tile_base_y[PER_PAGE];
static int s_sel, s_page = -1, s_mode, s_focus, s_skin, s_tile_h;
static const os_app_t *s_list[LIST_MAX];
static int s_count;
static char s_query[SEARCH_MAX];

/* Scott motion (idle when pocket skin). */
static int s_bounce_left, s_vs_left, s_led_left, s_pulse_phase, s_focus_slot = -1;

static bool is_scott(void)
{
    return s_skin == OS_LAUNCHER_SKIN_SCOTT;
}

static int grid_y0(void)
{
    return BAR_H + 4;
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
    uint32_t bar_bg = scott ? S_INK : P_NAVY;
    uint32_t on = scott ? S_TEAL : P_YELLOW;
    uint32_t off = scott ? S_INK_SOFT : 0x4A5A9C;
    uint32_t wifi_bg = scott ? S_PINK : P_TEAL;

    if (s_bar) {
        lv_obj_set_style_bg_color(s_bar, lv_color_hex(bar_bg), 0);
        lv_obj_set_style_border_color(s_bar,
                                      lv_color_hex(scott ? S_TEAL : P_CREAM), 0);
    }
    for (int i = 0; i < MODE_COUNT; i++) {
        if (!s_mode_lbl[i]) {
            continue;
        }
        bool sel = (i == s_mode) && (s_focus == FOCUS_MODES || s_focus == FOCUS_GRID);
        bool hi = (i == s_mode);
        lv_obj_set_style_text_color(s_mode_lbl[i],
                                    lv_color_hex(hi ? on : off), 0);
        lv_obj_set_style_border_width(s_mode_lbl[i],
                                      (s_focus == FOCUS_MODES && hi) ? 2 : 0, 0);
        lv_obj_set_style_border_color(s_mode_lbl[i], lv_color_hex(on), 0);
        (void)sel;
    }
    if (s_wifi_chip) {
        bool on_radio = os_wifi_enabled();
        bool hi = s_focus == FOCUS_WIFI;
        lv_obj_set_style_bg_color(s_wifi_chip,
                                  lv_color_hex(on_radio ? wifi_bg : off), 0);
        lv_obj_set_style_border_width(s_wifi_chip, hi ? 2 : 1, 0);
        lv_obj_set_style_border_color(s_wifi_chip,
                                      lv_color_hex(hi ? on : (scott ? S_CREAM : P_CREAM)), 0);
        lv_label_set_text(s_wifi_chip,
                          on_radio ? LV_SYMBOL_WIFI " On" : LV_SYMBOL_WIFI " Off");
        lv_obj_set_style_text_color(s_wifi_chip,
                                    lv_color_hex(scott ? S_CREAM : P_INK), 0);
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
        lv_label_set_text(s_hint, "SELECT radio  " LV_SYMBOL_LEFT " modes  "
                                   LV_SYMBOL_DOWN " grid");
    } else if (s_focus == FOCUS_MODES) {
        lv_label_set_text(s_hint, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT
                                   " mode  SELECT search  "
                                   LV_SYMBOL_DOWN " grid");
    } else {
        lv_label_set_text(s_hint,
                          LV_SYMBOL_UP LV_SYMBOL_DOWN LV_SYMBOL_LEFT LV_SYMBOL_RIGHT
                          " move  SELECT open  CANCEL star");
    }
}

static void style_tile(int slot, const os_app_t *app, bool focused)
{
    lv_obj_t *t = s_tiles[slot];
    bool scott = is_scott();
    uint32_t accent = scott ? s_scott_accent[slot] : s_pocket_accent[slot];
    uint32_t fill, border, ink, icon_col, stripe;

    if (scott) {
        fill = focused ? S_CREAM : S_FACE;
        border = focused ? S_PINK : S_INK;
        ink = S_INK;
        icon_col = focused ? S_PINK : accent;
        stripe = focused ? S_TEAL : accent;
    } else {
        fill = focused ? P_YELLOW : P_FACE;
        border = focused ? P_RED : P_NAVY;
        ink = focused ? P_INK : P_NAVY;
        icon_col = focused ? P_INK : accent;
        stripe = focused ? P_RED : accent;
    }

    lv_obj_set_style_bg_color(t, lv_color_hex(fill), 0);
    lv_obj_set_style_border_width(t, focused ? 3 : 2, 0);
    lv_obj_set_style_border_color(t, lv_color_hex(border), 0);
    if (s_stripes[slot]) {
        lv_obj_set_style_bg_color(s_stripes[slot], lv_color_hex(stripe), 0);
    }
    lv_obj_set_style_text_color(s_names[slot], lv_color_hex(ink), 0);
    if (app->symbol) {
        lv_obj_set_style_text_color(s_icons[slot], lv_color_hex(icon_col), 0);
    } else {
        lv_obj_set_style_image_recolor(s_icons[slot],
                                       lv_color_hex(scott ? S_PINK : P_INK), 0);
        lv_obj_set_style_image_recolor_opa(s_icons[slot],
                                           focused ? (scott ? LV_OPA_60 : LV_OPA_COVER)
                                                   : LV_OPA_TRANSP, 0);
    }
    if (s_stars[slot]) {
        bool fav = launcher_fav_has(app->id);
        lv_obj_set_hidden(s_stars[slot], !fav);
        lv_obj_set_style_text_color(s_stars[slot],
                                    lv_color_hex(scott ? S_PINK : P_YELLOW), 0);
    }
}

static void layout_speed_lines(int focus_slot)
{
    if (!is_scott()) {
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
    int x0 = (OS_ROOT_W - COLS * TILE_W - (COLS - 1) * GAP) / 2;
    int tx = x0 + (focus_slot % COLS) * (TILE_W + GAP);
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
    if (!is_scott()) {
        return;
    }
    for (int i = 0; i < PER_PAGE; i++) {
        if (!s_tiles[i] || lv_obj_is_hidden(s_tiles[i])) {
            continue;
        }
        int y = s_tile_base_y[i];
        if (i == s_focus_slot && s_bounce_left > 0) {
            int lift = (s_bounce_left > BOUNCE_TICKS / 2)
                     ? BOUNCE_PX
                     : (BOUNCE_PX * s_bounce_left) / (BOUNCE_TICKS / 2 + 1);
            y -= lift;
        }
        lv_obj_set_y(s_tiles[i], y);
    }
}

static void render(void)
{
    int page = s_count ? s_sel / PER_PAGE : 0;
    int x0 = (OS_ROOT_W - COLS * TILE_W - (COLS - 1) * GAP) / 2;
    bool scott = is_scott();

    if (page != s_page) {
        s_page = page;
        for (int i = 0; i < PER_PAGE; i++) {
            int idx = page * PER_PAGE + i;
            lv_obj_t *t = s_tiles[i];
            if (idx >= s_count) {
                lv_obj_set_hidden(t, true);
                continue;
            }
            const os_app_t *app = s_list[idx];
            lv_obj_set_hidden(t, false);
            lv_label_set_text(s_names[i], app->name);
            if (s_icons[i]) {
                lv_obj_delete(s_icons[i]);
            }
            if (app->symbol) {
                s_icons[i] = lv_label_create(t);
                lv_obj_set_style_text_font(s_icons[i], &lv_font_montserrat_20, 0);
                lv_label_set_text(s_icons[i], app->symbol);
            } else {
                s_icons[i] = lv_image_create(t);
                lv_image_set_src(s_icons[i], app->icon);
            }
            lv_obj_align(s_icons[i], LV_ALIGN_CENTER, 0, scott ? -6 : -8);
        }
        int pages = s_count ? (s_count + PER_PAGE - 1) / PER_PAGE : 1;
        lv_obj_clean(s_dots);
        lv_obj_set_hidden(s_dots, pages < 2);
        for (int p = 0; p < pages; p++) {
            lv_obj_t *d = lv_obj_create(s_dots);
            lv_obj_remove_style_all(d);
            lv_obj_set_size(d, p == page ? (scott ? 14 : 16) : 6, 6);
            lv_obj_set_style_radius(d, scott ? 0 : 3, 0);
            lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(d,
                lv_color_hex(p == page ? (scott ? S_PINK : P_YELLOW)
                                       : (scott ? S_INK_SOFT : P_NAVY)), 0);
            if (p == page) {
                lv_obj_set_style_border_width(d, 1, 0);
                lv_obj_set_style_border_color(d,
                    lv_color_hex(scott ? S_INK : P_RED), 0);
            }
        }
    }

    s_focus_slot = (s_sel >= 0 && s_sel < s_count && s_focus == FOCUS_GRID)
                 ? (s_sel % PER_PAGE) : -1;
    for (int i = 0; i < PER_PAGE; i++) {
        int idx = page * PER_PAGE + i;
        if (idx < s_count) {
            style_tile(i, s_list[idx], s_focus == FOCUS_GRID && idx == s_sel);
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

    if (is_scott() && s_subtitle && s_sel < s_count && s_vs_left <= 0) {
        lv_label_set_text(s_subtitle, s_list[s_sel]->name);
        lv_obj_set_hidden(s_subtitle, false);
    }
    (void)x0;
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
    s_focus = FOCUS_GRID;
    s_kb = NULL;
    s_bounce_left = s_vs_left = s_led_left = s_pulse_phase = 0;
    s_focus_slot = -1;
    s_skin = os_setting(OS_SET_LAUNCHER_SKIN);
    if (s_skin != OS_LAUNCHER_SKIN_SCOTT) {
        s_skin = OS_LAUNCHER_SKIN_POCKET;
    }
    s_tile_h = is_scott() ? 68 : 70;
    launcher_prefs_load();
    collect();
    if (s_sel >= s_count) {
        s_sel = 0;
    }

    bool scott = is_scott();
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(scott ? S_PAPER : P_SKY), 0);

    /* Chrome: modes + Wi-Fi quick toggle. */
    s_bar = lv_obj_create(root);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_pos(s_bar, 0, 0);
    lv_obj_set_size(s_bar, OS_ROOT_W, BAR_H);
    lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(s_bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(s_bar, 2, 0);
    lv_obj_set_scrollable(s_bar, false);

    static const int mode_x[MODE_COUNT] = { 6, 44, 82 };
    for (int i = 0; i < MODE_COUNT; i++) {
        lv_obj_t *l = lv_label_create(s_bar);
        lv_obj_set_style_text_font(l, &sol_mono_12, 0);
        lv_label_set_text(l, s_mode_names[i]);
        lv_obj_set_style_pad_hor(l, 4, 0);
        lv_obj_set_style_pad_ver(l, 2, 0);
        lv_obj_set_style_border_side(l, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, mode_x[i], 0);
        s_mode_lbl[i] = l;
    }

    s_wifi_chip = lv_label_create(s_bar);
    lv_obj_set_style_text_font(s_wifi_chip, &sol_mono_12, 0);
    lv_obj_set_style_bg_opa(s_wifi_chip, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_wifi_chip, 6, 0);
    lv_obj_set_style_pad_ver(s_wifi_chip, 2, 0);
    lv_obj_set_style_radius(s_wifi_chip, scott ? 2 : 6, 0);
    lv_obj_align(s_wifi_chip, LV_ALIGN_RIGHT_MID, -6, 0);

    s_search_lbl = lv_label_create(s_bar);
    lv_obj_set_style_text_font(s_search_lbl, &sol_mono_12, 0);
    lv_obj_set_style_text_color(s_search_lbl,
                                lv_color_hex(scott ? S_PINK : P_CREAM), 0);
    lv_label_set_text(s_search_lbl, "");
    lv_obj_align(s_search_lbl, LV_ALIGN_LEFT_MID, 148, 0);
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
    lv_obj_set_style_text_color(s_empty, lv_color_hex(scott ? S_INK_SOFT : P_NAVY), 0);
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
        s_tile_base_y[i] = y;

        lv_obj_t *t = lv_obj_create(root);
        lv_obj_remove_style_all(t);
        lv_obj_set_pos(t, x, y);
        lv_obj_set_size(t, TILE_W, s_tile_h);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(t, lv_color_hex(scott ? S_FACE : P_FACE), 0);
        lv_obj_set_style_border_width(t, 2, 0);
        lv_obj_set_style_border_color(t, lv_color_hex(scott ? S_INK : P_NAVY), 0);
        lv_obj_set_style_radius(t, scott ? 2 : 10, 0);
        lv_obj_set_style_pad_all(t, 0, 0);
        lv_obj_set_scrollable(t, false);
        s_tiles[i] = t;

        lv_obj_t *stripe = lv_obj_create(t);
        lv_obj_remove_style_all(stripe);
        lv_obj_set_pos(stripe, 0, 0);
        lv_obj_set_size(stripe, TILE_W, STRIPE_H);
        lv_obj_set_style_bg_opa(stripe, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(stripe,
            lv_color_hex(scott ? s_scott_accent[i] : s_pocket_accent[i]), 0);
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
        lv_obj_set_style_text_color(name, lv_color_hex(scott ? S_INK : P_NAVY), 0);
        lv_label_set_text(name, "");
        lv_obj_set_width(name, TILE_W - 8);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(name, LV_ALIGN_BOTTOM_MID, 0, scott ? -3 : -4);
        s_names[i] = name;
    }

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
    lv_obj_set_style_bg_color(s_hint_bar, lv_color_hex(scott ? S_INK : P_CREAM), 0);
    lv_obj_set_style_border_side(s_hint_bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(s_hint_bar, 2, 0);
    lv_obj_set_style_border_color(s_hint_bar,
                                  lv_color_hex(scott ? S_PINK : P_NAVY), 0);
    lv_obj_set_scrollable(s_hint_bar, false);

    s_hint = lv_label_create(s_hint_bar);
    lv_obj_set_style_text_font(s_hint, &sol_mono_12, 0);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(scott ? S_CREAM : P_NAVY), 0);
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
    for (int i = 0; i < SPEED_N; i++) {
        s_speed[i] = NULL;
    }
    s_bar = s_wifi_chip = s_search_lbl = s_empty = s_vs = s_subtitle = NULL;
    s_dots = s_hint_bar = s_hint = NULL;
    for (int i = 0; i < MODE_COUNT; i++) {
        s_mode_lbl[i] = NULL;
    }
    for (int i = 0; i < PER_PAGE; i++) {
        s_tiles[i] = s_stripes[i] = s_icons[i] = s_names[i] = s_stars[i] = NULL;
    }
}

static bool key_wifi(os_key_t k, bool repeat)
{
    switch (k) {
    case OS_KEY_LEFT:
        s_focus = FOCUS_MODES;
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

static bool key_modes(os_key_t k, bool repeat)
{
    if (repeat && (k == OS_KEY_SELECT || k == OS_KEY_BACK)) {
        return true;
    }
    switch (k) {
    case OS_KEY_RIGHT:
        if (s_mode == MODE_RECENT) {
            s_focus = FOCUS_WIFI;
            style_chrome();
            set_hint();
            return true;
        }
        s_mode = (s_mode + 1) % MODE_COUNT;
        s_page = -1;
        collect();
        render();
        return true;
    case OS_KEY_LEFT: {
        s_mode = (s_mode + MODE_COUNT - 1) % MODE_COUNT;
        s_page = -1;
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
    if (s_focus == FOCUS_MODES) {
        return key_modes(k, repeat);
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
        && skin <= OS_LAUNCHER_SKIN_SCOTT) {
        // Settings changed skin while we were away; next enter rebuilds.
        s_skin = skin;
    }

    if (collect()) {
        s_page = -1;
        render();
        kick_focus_fx();
    } else {
        // Keep Wi-Fi chip in sync with radio state.
        style_chrome();
    }

    if (!is_scott() || s_kb) {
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
