// Wear Mode: cycle Nameplate (name + Contact QR) and Social Battery
// (mood + bolt meter) on a timer. Reads the same NVS namespaces as the
// standalone apps so edits there show up here. Display-oriented: no
// on-device editing in this app.

#include <stdio.h>
#include <string.h>

#include "bsp.h"
#include "nvs.h"

#include "core/os.h"
#include "core/theme_battle.h"
#include "core/ui.h"

#include "../social_battery/social_battery_logic.h"
#include "../wear_idle/wear_idle.h"
#include "wear_mode_logic.h"

#define CONTENT_H           (OS_ROOT_H - UI_HINT_H)
#define QR_BOX              148
#define QR_SIZE             132
#define COL_X               (10 + QR_BOX + 10)
#define COL_W               (OS_ROOT_W - COL_X - 8)

#define CONTACT_PAGE_URL    "https://masterasnackin.github.io/personal-contact-page/"
#define DEFAULT_NAME        "Dave Cheng"
#define DEFAULT_TITLE       "Get in touch"

#define NVS_NS              "wearmode"
#define NVS_INTERVAL        "secs"
#define NP_NVS_NS           "nameplate"
#define SB_NVS_NS           "socialbattery"
#define NP_NAME_MAX         32
#define TITLE_MAX           40

#define TRACK_X             18
#define TRACK_Y             133
#define TRACK_W             (OS_ROOT_W - TRACK_X * 2)
#define TRACK_H             16
#define BOLT_W              32
#define BOLT_Y              117
#define SEGMENTS            10
#define LED_NAME_INK        0x2EC4B6

static lv_obj_t *s_root, *s_view, *s_hint;
static int s_page = WEAR_PAGE_NAMEPLATE;
static int s_interval_s = WEAR_INTERVAL_DEFAULT_S;
static int s_elapsed;
static bool s_paused;
static bool s_led_on;

static char s_name[NP_NAME_MAX];
static char s_title[TITLE_MAX];
static int s_level = SOCIAL_BATTERY_DEFAULT;

static lv_obj_t *s_name_lbl, *s_title_lbl;
static lv_obj_t *s_mood, *s_percent, *s_bolt;
static lv_obj_t *s_track[SEGMENTS];
static lv_obj_t *s_status;

static lv_obj_t *label_at(lv_obj_t *parent, const lv_font_t *font, uint32_t color,
                          const char *text, int x, int y, int w)
{
    lv_obj_t *l = ui_label(parent, font, color, text);
    lv_obj_set_pos(l, x, y);
    if (w > 0) {
        lv_obj_set_width(l, w);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    }
    return l;
}

static void load_nameplate(void)
{
    strlcpy(s_name, DEFAULT_NAME, sizeof(s_name));
    strlcpy(s_title, DEFAULT_TITLE, sizeof(s_title));

    nvs_handle_t h;
    if (nvs_open(NP_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t n = sizeof(s_name);
    if (nvs_get_str(h, "name", s_name, &n) != ESP_OK || !s_name[0]) {
        strlcpy(s_name, DEFAULT_NAME, sizeof(s_name));
    }
    n = sizeof(s_title);
    if (nvs_get_str(h, "title", s_title, &n) != ESP_OK || !s_title[0]) {
        strlcpy(s_title, DEFAULT_TITLE, sizeof(s_title));
    }
    nvs_close(h);
}

static void load_social(void)
{
    s_level = SOCIAL_BATTERY_DEFAULT;
    nvs_handle_t h;
    if (nvs_open(SB_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t saved;
    if (nvs_get_i32(h, "level", &saved) == ESP_OK &&
        saved >= SOCIAL_BATTERY_MIN && saved <= SOCIAL_BATTERY_MAX) {
        s_level = social_battery_snap((int)saved);
    }
    nvs_close(h);
}

static void load_interval(void)
{
    s_interval_s = WEAR_INTERVAL_DEFAULT_S;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t secs;
    if (nvs_get_i32(h, NVS_INTERVAL, &secs) == ESP_OK) {
        s_interval_s = wear_clamp_interval_s((int)secs);
    }
    nvs_close(h);
}

static void save_interval(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_set_i32(h, NVS_INTERVAL, s_interval_s) == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
}

static void led_clear(void)
{
    if (!s_led_on) {
        return;
    }
    bsp_rgb_fill(0, 0, 0);
    bsp_rgb_show();
    s_led_on = false;
}

static void led_paint_page(void)
{
    uint32_t ink = (s_page == WEAR_PAGE_NAMEPLATE)
                       ? LED_NAME_INK
                       : social_battery_color(s_level);
    int led_max = wear_idle_led_max();
    uint8_t r = (uint8_t)(((ink >> 16) & 0xFF) * led_max / 255);
    uint8_t g = (uint8_t)(((ink >> 8) & 0xFF) * led_max / 255);
    uint8_t b = (uint8_t)((ink & 0xFF) * led_max / 255);
    bsp_rgb_fill(r, g, b);
    bsp_rgb_show();
    s_led_on = true;
}

static void update_status(void)
{
    if (!s_status) {
        return;
    }
    const char *page = (s_page == WEAR_PAGE_NAMEPLATE) ? "Nameplate" : "Social";
    if (wear_idle_asleep()) {
        lv_label_set_text_fmt(s_status, "WEAR  ·  %s  ·  sleep  ·  any key wakes",
                              page);
        return;
    }
    if (s_paused) {
        lv_label_set_text_fmt(s_status, "WEAR  ·  %s  ·  paused  ·  %ds",
                              page, s_interval_s);
    } else {
        int left = wear_ticks_for_interval(s_interval_s, OS_TICK_MS) - s_elapsed;
        if (left < 0) {
            left = 0;
        }
        int secs_left = (left * OS_TICK_MS + 999) / 1000;
        lv_label_set_text_fmt(s_status, "WEAR  ·  %s  ·  next %ds  ·  every %ds",
                              page, secs_left, s_interval_s);
    }
}

static void update_hint(void)
{
    battle_set_hint(s_hint,
                    s_paused
                        ? "L/R page  U/D interval  SEL resume  CANCEL exit"
                        : "L/R page  U/D interval  SEL pause  CANCEL exit");
}

static void build_nameplate(void)
{
    lv_color_t fg = lv_color_hex(T_INK);
    lv_color_t bg = lv_color_hex(T_FACE);

    lv_obj_t *box = battle_card(s_view, 8, 10, QR_BOX, QR_BOX, T_TEAL);
    lv_obj_t *inner = lv_obj_create(box);
    lv_obj_remove_style_all(inner);
    lv_obj_set_size(inner, QR_SIZE + 8, QR_SIZE + 8);
    lv_obj_center(inner);
    lv_obj_set_style_bg_opa(inner, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(inner, bg, 0);
    lv_obj_set_scrollable(inner, false);

    lv_obj_t *qr = lv_qrcode_create(inner);
    lv_qrcode_set_size(qr, QR_SIZE);
    lv_qrcode_set_dark_color(qr, fg);
    lv_qrcode_set_light_color(qr, bg);
    if (lv_qrcode_update(qr, CONTACT_PAGE_URL, strlen(CONTACT_PAGE_URL)) != LV_RESULT_OK) {
        lv_obj_delete(qr);
        lv_obj_t *err = battle_label(inner, &sol_font_14, T_INK,
                                     "Link too long\nfor a QR code");
        lv_obj_center(err);
    } else {
        lv_obj_center(qr);
    }

    lv_obj_t *cap = battle_label(s_view, &sol_mono_12, T_NAVY, "Scan for Contact");
    lv_obj_set_pos(cap, 4, 10 + QR_BOX + 4);
    lv_obj_set_width(cap, QR_BOX + 8);
    lv_obj_set_style_text_align(cap, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *info = battle_card(s_view, COL_X, 10, COL_W, 150, T_YELLOW);
    lv_obj_t *hdr = battle_label(info, &sol_mono_12, T_DIM, "NAMEPLATE");
    lv_obj_set_pos(hdr, 10, 14);
    s_name_lbl = battle_label(info, &sol_font_32, T_INK,
                              s_name[0] ? s_name : "(name)");
    lv_obj_set_pos(s_name_lbl, 10, 36);
    lv_obj_set_width(s_name_lbl, COL_W - 20);
    lv_label_set_long_mode(s_name_lbl, LV_LABEL_LONG_MODE_WRAP);
    s_title_lbl = battle_label(info, &sol_font_20, T_TEAL,
                               s_title[0] ? s_title : "(title)");
    lv_obj_set_pos(s_title_lbl, 10, 84);
    lv_obj_set_width(s_title_lbl, COL_W - 20);
    lv_label_set_long_mode(s_title_lbl, LV_LABEL_LONG_MODE_WRAP);
}

static void refresh_social(void)
{
    uint32_t color = social_battery_color(s_level);
    if (s_mood) {
        lv_label_set_text(s_mood, social_battery_label(s_level));
        lv_obj_set_style_text_color(s_mood, lv_color_hex(color), 0);
    }
    if (s_percent) {
        lv_label_set_text_fmt(s_percent, "%d%%", s_level);
        lv_obj_set_style_text_color(s_percent, lv_color_hex(color), 0);
    }

    int filled = s_level / SOCIAL_BATTERY_STEP;
    for (int i = 0; i < SEGMENTS; i++) {
        if (!s_track[i]) {
            continue;
        }
        uint32_t segment_color = social_battery_color((i + 1) * SOCIAL_BATTERY_STEP);
        lv_obj_set_style_bg_color(s_track[i],
                                  i < filled ? lv_color_hex(segment_color)
                                             : lv_color_hex(T_CREAM), 0);
        lv_obj_set_style_border_color(s_track[i],
                                      i < filled ? lv_color_hex(segment_color)
                                                 : lv_color_hex(T_NAVY), 0);
    }

    if (s_bolt) {
        int bolt_x = social_battery_position(s_level, TRACK_X - BOLT_W / 2,
                                             TRACK_X + TRACK_W - BOLT_W / 2);
        lv_obj_set_x(s_bolt, bolt_x);
        lv_obj_set_style_text_color(s_bolt, lv_color_hex(color), 0);
    }
}

static void build_social(void)
{
    lv_obj_t *title = label_at(s_view, &sol_mono_12, COL_DIM, "SOCIAL BATTERY",
                               0, 8, OS_ROOT_W);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

    s_mood = ui_label(s_view, &sol_font_20, COL_TEXT, "");
    lv_obj_set_width(s_mood, OS_ROOT_W);
    lv_obj_set_style_text_align(s_mood, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_mood, 0, 30);

    s_percent = ui_label(s_view, &sol_font_32, COL_TEXT, "");
    lv_obj_set_width(s_percent, OS_ROOT_W);
    lv_obj_set_style_text_align(s_percent, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_percent, 0, 67);

    const int gap = 3;
    const int width = (TRACK_W - gap * (SEGMENTS - 1)) / SEGMENTS;
    for (int i = 0; i < SEGMENTS; i++) {
        lv_obj_t *seg = lv_obj_create(s_view);
        lv_obj_remove_style_all(seg);
        lv_obj_set_pos(seg, TRACK_X + i * (width + gap), TRACK_Y);
        lv_obj_set_size(seg, width, TRACK_H);
        lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(seg, 1, 0);
        lv_obj_set_style_radius(seg, 4, 0);
        lv_obj_set_scrollable(seg, false);
        s_track[i] = seg;
    }

    s_bolt = ui_label(s_view, &sol_font_32, COL_TEXT, LV_SYMBOL_CHARGE);
    lv_obj_set_width(s_bolt, BOLT_W);
    lv_obj_set_style_text_align(s_bolt, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_y(s_bolt, BOLT_Y);

    lv_obj_t *low = ui_label(s_view, &sol_mono_12, COL_DIM, "LOW");
    lv_obj_set_pos(low, TRACK_X, 157);
    lv_obj_t *full = ui_label(s_view, &sol_mono_12, COL_DIM, "FULL");
    lv_obj_align(full, LV_ALIGN_TOP_RIGHT, -TRACK_X, 157);

    refresh_social();
}

static void build(void)
{
    if (s_view) {
        lv_obj_delete(s_view);
    }
    s_name_lbl = s_title_lbl = NULL;
    s_mood = s_percent = s_bolt = s_status = NULL;
    for (int i = 0; i < SEGMENTS; i++) {
        s_track[i] = NULL;
    }

    s_view = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_view);
    lv_obj_set_size(s_view, OS_ROOT_W, CONTENT_H);
    lv_obj_set_scrollable(s_view, false);

    if (s_page == WEAR_PAGE_NAMEPLATE) {
        load_nameplate();
        build_nameplate();
    } else {
        load_social();
        build_social();
    }

    s_status = label_at(s_view, &sol_mono_12, COL_DIM, "", 8, CONTENT_H - 22,
                        OS_ROOT_W - 16);
    update_status();
    update_hint();
    led_paint_page();
}

static void show_page(int page)
{
    s_page = page % WEAR_PAGE_COUNT;
    s_elapsed = 0;
    build();
}

static void on_enter(lv_obj_t *root)
{
    s_root = root;
    s_view = NULL;
    s_hint = NULL;
    s_page = WEAR_PAGE_NAMEPLATE;
    s_elapsed = 0;
    s_paused = false;
    s_led_on = false;
    load_interval();
    wear_idle_enter();
    battle_paint_stage(root);
    s_hint = battle_hint(root, "");
    build();
}

static void leave(void)
{
    led_clear();
    wear_idle_leave();
    s_root = s_view = s_hint = NULL;
    s_name_lbl = s_title_lbl = NULL;
    s_mood = s_percent = s_bolt = s_status = NULL;
    for (int i = 0; i < SEGMENTS; i++) {
        s_track[i] = NULL;
    }
}

static void on_tick(void)
{
    if (wear_idle_on_tick()) {
        led_paint_page();
        update_status();
        update_hint();
        return;
    }
    // Pause page flips while asleep — backlight/LEDs already dimmed.
    if (wear_timer_tick(&s_elapsed,
                        wear_ticks_for_interval(s_interval_s, OS_TICK_MS),
                        s_paused || wear_idle_asleep())) {
        show_page(wear_next_page(s_page));
        return;
    }
    update_status();
}

static bool on_key(os_key_t key, bool repeat)
{
    if (wear_idle_on_key()) {
        led_paint_page();
        update_status();
        update_hint();
        os_toast("Awake");
        return true;
    }
    if (key == OS_KEY_LEFT && !repeat) {
        show_page(wear_prev_page(s_page));
        return true;
    }
    if (key == OS_KEY_RIGHT && !repeat) {
        show_page(wear_next_page(s_page));
        return true;
    }
    if (key == OS_KEY_UP && !repeat) {
        s_interval_s = wear_clamp_interval_s(s_interval_s + WEAR_INTERVAL_STEP_S);
        save_interval();
        s_elapsed = 0;
        update_status();
        os_toast("%ds", s_interval_s);
        return true;
    }
    if (key == OS_KEY_DOWN && !repeat) {
        s_interval_s = wear_clamp_interval_s(s_interval_s - WEAR_INTERVAL_STEP_S);
        save_interval();
        s_elapsed = 0;
        update_status();
        os_toast("%ds", s_interval_s);
        return true;
    }
    if (key == OS_KEY_SELECT && !repeat) {
        s_paused = !s_paused;
        if (!s_paused) {
            s_elapsed = 0;
        }
        update_status();
        update_hint();
        os_toast("%s", s_paused ? "Paused" : "Cycling");
        return true;
    }
    return key != OS_KEY_BACK;
}

const os_app_t app_wear_mode = {
    .id = "wearmode",
    .name = "Wear Mode",
    .symbol = LV_SYMBOL_REFRESH,
    .accent = T_TEAL,
    .on_enter = on_enter,
    .on_exit = leave,
    .on_key = on_key,
    .on_tick = on_tick,
};
