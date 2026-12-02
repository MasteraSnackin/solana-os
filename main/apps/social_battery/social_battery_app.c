// Social Battery: wearable status badge. LEFT/RIGHT adjust the level in 10%
// steps; the 8x WS2812 strip mirrors the red→green meter. UP/DOWN toggles an
// optional auto-drain that slowly empties the battery while the app is open.

#include "esp_timer.h"
#include "nvs.h"
#include "bsp.h"
#include "core/os.h"
#include "core/ui.h"
#include "../wear_idle/wear_idle.h"
#include "social_battery_logic.h"

#define NVS_NS              "socialbattery"
#define NVS_LEVEL           "level"
#define NVS_AUTODRAIN       "autodrain"
#define TRACK_X             18
#define TRACK_Y             124
#define TRACK_W             (OS_ROOT_W - TRACK_X * 2)
#define TRACK_H             16
#define BOLT_W              32
#define BOLT_Y              108
#define SEGMENTS            10

static int s_level = SOCIAL_BATTERY_DEFAULT;
static bool s_autodrain;
static int64_t s_drain_deadline_us;
static lv_obj_t *s_mood;
static lv_obj_t *s_percent;
static lv_obj_t *s_bolt;
static lv_obj_t *s_track[SEGMENTS];
static lv_obj_t *s_drain;
static lv_obj_t *s_drain_hint;

static void load_state(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t saved;
    if (nvs_get_i32(h, NVS_LEVEL, &saved) == ESP_OK &&
        saved >= SOCIAL_BATTERY_MIN && saved <= SOCIAL_BATTERY_MAX) {
        s_level = social_battery_snap((int)saved);
    }
    uint8_t drain = 0;
    if (nvs_get_u8(h, NVS_AUTODRAIN, &drain) == ESP_OK) {
        s_autodrain = drain != 0;
    }
    nvs_close(h);
}

static void save_state(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    bool ok = nvs_set_i32(h, NVS_LEVEL, s_level) == ESP_OK;
    ok = nvs_set_u8(h, NVS_AUTODRAIN, s_autodrain ? 1 : 0) == ESP_OK && ok;
    if (ok) {
        nvs_commit(h);
    }
    nvs_close(h);
}

static void led_scale(uint32_t color, uint8_t *r, uint8_t *g, uint8_t *b)
{
    int led_max = wear_idle_led_max();
    *r = ((color >> 16) & 0xff) * led_max / 255;
    *g = ((color >> 8) & 0xff) * led_max / 255;
    *b = (color & 0xff) * led_max / 255;
}

static void sync_leds(void)
{
    for (int i = 0; i < BOARD_RGB_COUNT; i++) {
        if (social_battery_led_on(s_level, i, BOARD_RGB_COUNT)) {
            uint8_t r, g, b;
            led_scale(social_battery_led_color(i, BOARD_RGB_COUNT), &r, &g, &b);
            bsp_rgb_set(i, r, g, b);
        } else {
            bsp_rgb_set(i, 0, 0, 0);
        }
    }
    bsp_rgb_show();
}

static void leds_off(void)
{
    bsp_rgb_fill(0, 0, 0);
    bsp_rgb_show();
}

static void arm_drain_deadline(void)
{
    s_drain_deadline_us = esp_timer_get_time() +
                          (int64_t)SOCIAL_BATTERY_DRAIN_MS * 1000;
}

static void refresh_drain_ui(void)
{
    if (!s_drain) {
        return;
    }
    lv_label_set_text(s_drain, social_battery_autodrain_label(s_autodrain));
    lv_obj_set_style_text_color(s_drain,
                                ui_col(s_autodrain ? COL_ORANGE : COL_DIM), 0);
    if (s_drain_hint) {
        lv_label_set_text(s_drain_hint,
                          s_autodrain ? "drains 10% every 5 min while open"
                                      : "UP/DOWN to enable slow drain");
    }
}

static void refresh(void)
{
    uint32_t color = social_battery_color(s_level);
    lv_label_set_text(s_mood, social_battery_label(s_level));
    lv_label_set_text_fmt(s_percent, "%d%%", s_level);
    lv_obj_set_style_text_color(s_mood, lv_color_hex(color), 0);
    lv_obj_set_style_text_color(s_percent, lv_color_hex(color), 0);

    int filled = s_level / SOCIAL_BATTERY_STEP;
    for (int i = 0; i < SEGMENTS; i++) {
        uint32_t segment_color = social_battery_color((i + 1) * SOCIAL_BATTERY_STEP);
        lv_obj_set_style_bg_color(s_track[i],
                                  i < filled ? lv_color_hex(segment_color)
                                             : ui_col(COL_PANEL), 0);
        lv_obj_set_style_border_color(s_track[i],
                                      i < filled ? lv_color_hex(segment_color)
                                                 : ui_col(COL_BORDER), 0);
    }

    int bolt_x = social_battery_position(s_level, TRACK_X - BOLT_W / 2,
                                          TRACK_X + TRACK_W - BOLT_W / 2);
    lv_obj_set_x(s_bolt, bolt_x);
    lv_obj_set_style_text_color(s_bolt, lv_color_hex(color), 0);
    refresh_drain_ui();
    sync_leds();
}

static void set_level(int level)
{
    int next = social_battery_snap(level);
    if (next == s_level) {
        return;
    }
    s_level = next;
    if (s_autodrain) {
        arm_drain_deadline();
    }
    refresh();
    save_state();
}

static void set_autodrain(bool on)
{
    if (s_autodrain == on) {
        return;
    }
    s_autodrain = on;
    if (s_autodrain) {
        arm_drain_deadline();
    }
    refresh_drain_ui();
    save_state();
}

static void build_track(lv_obj_t *root)
{
    const int gap = 3;
    const int width = (TRACK_W - gap * (SEGMENTS - 1)) / SEGMENTS;
    for (int i = 0; i < SEGMENTS; i++) {
        lv_obj_t *seg = lv_obj_create(root);
        lv_obj_remove_style_all(seg);
        lv_obj_set_pos(seg, TRACK_X + i * (width + gap), TRACK_Y);
        lv_obj_set_size(seg, width, TRACK_H);
        lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(seg, 1, 0);
        lv_obj_set_style_radius(seg, 4, 0);
        lv_obj_set_scrollable(seg, false);
        s_track[i] = seg;
    }

    s_bolt = ui_label(root, &sol_font_32, COL_TEXT, LV_SYMBOL_CHARGE);
    lv_obj_set_width(s_bolt, BOLT_W);
    lv_obj_set_style_text_align(s_bolt, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_y(s_bolt, BOLT_Y);
}

static void enter(lv_obj_t *root)
{
    load_state();
    wear_idle_enter();
    if (s_autodrain) {
        arm_drain_deadline();
    }

    lv_obj_t *title = ui_label(root, &sol_mono_12, COL_DIM, "SOCIAL BATTERY");
    lv_obj_set_width(title, OS_ROOT_W);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(title, 0, 6);

    s_mood = ui_label(root, &sol_font_20, COL_TEXT, "");
    lv_obj_set_width(s_mood, OS_ROOT_W);
    lv_obj_set_style_text_align(s_mood, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_mood, 0, 24);

    s_percent = ui_label(root, &sol_font_32, COL_TEXT, "");
    lv_obj_set_width(s_percent, OS_ROOT_W);
    lv_obj_set_style_text_align(s_percent, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_percent, 0, 56);

    build_track(root);

    lv_obj_t *low = ui_label(root, &sol_mono_12, COL_DIM, "LOW");
    lv_obj_set_pos(low, TRACK_X, 146);
    lv_obj_t *full = ui_label(root, &sol_mono_12, COL_DIM, "FULL");
    lv_obj_align(full, LV_ALIGN_TOP_RIGHT, -TRACK_X, 146);

    // Clear auto-drain toggle: large status + short helper line.
    s_drain = ui_label(root, &sol_font_20, COL_DIM, "");
    lv_obj_set_width(s_drain, OS_ROOT_W);
    lv_obj_set_style_text_align(s_drain, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_drain, 0, 168);

    s_drain_hint = ui_label(root, &sol_mono_12, COL_DIM, "");
    lv_obj_set_width(s_drain_hint, OS_ROOT_W);
    lv_obj_set_style_text_align(s_drain_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_drain_hint, 0, 192);

    ui_hint(root, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT
                  " level  "
                  LV_SYMBOL_UP LV_SYMBOL_DOWN
                  " drain  SELECT +10");
    refresh();
}

static void leave(void)
{
    save_state();
    leds_off();
    wear_idle_leave();
    s_mood = s_percent = s_bolt = s_drain = s_drain_hint = NULL;
    for (int i = 0; i < SEGMENTS; i++) {
        s_track[i] = NULL;
    }
}

static void on_tick(void)
{
    if (wear_idle_on_tick()) {
        sync_leds();
        return;
    }
    if (!s_autodrain || s_level <= SOCIAL_BATTERY_MIN) {
        return;
    }
    if (esp_timer_get_time() < s_drain_deadline_us) {
        return;
    }
    int next = social_battery_drain_once(s_level);
    if (next == s_level) {
        return;
    }
    s_level = next;
    arm_drain_deadline();
    refresh();
    save_state();
}

static bool on_key(os_key_t key, bool repeat)
{
    if (wear_idle_on_key()) {
        sync_leds();
        os_toast("Awake");
        return true;
    }
    if (key == OS_KEY_LEFT) {
        set_level(s_level - SOCIAL_BATTERY_STEP);
        return true;
    }
    if (key == OS_KEY_RIGHT) {
        set_level(s_level + SOCIAL_BATTERY_STEP);
        return true;
    }
    if (key == OS_KEY_UP || key == OS_KEY_DOWN) {
        if (!repeat) {
            set_autodrain(!s_autodrain);
        }
        return true;
    }
    if (key == OS_KEY_SELECT && !repeat) {
        set_level(s_level >= SOCIAL_BATTERY_MAX
                      ? SOCIAL_BATTERY_MIN
                      : s_level + SOCIAL_BATTERY_STEP);
        return true;
    }
    return key != OS_KEY_BACK;
}

const os_app_t app_social_battery = {
    .id = "socialbattery",
    .name = "Social Battery",
    .symbol = LV_SYMBOL_CHARGE,
    .accent = 0xf5a623,
    .on_enter = enter,
    .on_exit = leave,
    .on_key = on_key,
    .on_tick = on_tick,
};
