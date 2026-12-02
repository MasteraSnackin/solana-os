// Social Battery: a wearable status badge with a horizontal, bolt-shaped
// level control. LEFT/RIGHT adjusts in 10% steps and the choice persists.
// Shares wear-idle sleep (dim backlight) with Wear Mode / Nameplate.

#include "nvs.h"
#include "core/os.h"
#include "core/ui.h"
#include "../wear_idle/wear_idle.h"
#include "social_battery_logic.h"

#define NVS_NS              "socialbattery"
#define NVS_LEVEL           "level"
#define TRACK_X             18
#define TRACK_Y             133
#define TRACK_W             (OS_ROOT_W - TRACK_X * 2)
#define TRACK_H             16
#define BOLT_W              32
#define BOLT_Y              117
#define SEGMENTS            10

static int s_level = SOCIAL_BATTERY_DEFAULT;
static lv_obj_t *s_mood;
static lv_obj_t *s_percent;
static lv_obj_t *s_bolt;
static lv_obj_t *s_track[SEGMENTS];

static void load_level(void)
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
    nvs_close(h);
}

static void save_level(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_set_i32(h, NVS_LEVEL, s_level) == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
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
}

static void set_level(int level)
{
    int next = social_battery_snap(level);
    if (next == s_level) {
        return;
    }
    s_level = next;
    refresh();
    save_level();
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
    load_level();
    wear_idle_enter();

    lv_obj_t *title = ui_label(root, &sol_mono_12, COL_DIM, "SOCIAL BATTERY");
    lv_obj_set_width(title, OS_ROOT_W);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(title, 0, 8);

    s_mood = ui_label(root, &sol_font_20, COL_TEXT, "");
    lv_obj_set_width(s_mood, OS_ROOT_W);
    lv_obj_set_style_text_align(s_mood, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_mood, 0, 30);

    s_percent = ui_label(root, &sol_font_32, COL_TEXT, "");
    lv_obj_set_width(s_percent, OS_ROOT_W);
    lv_obj_set_style_text_align(s_percent, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_percent, 0, 67);

    build_track(root);

    lv_obj_t *low = ui_label(root, &sol_mono_12, COL_DIM, "LOW");
    lv_obj_set_pos(low, TRACK_X, 157);
    lv_obj_t *full = ui_label(root, &sol_mono_12, COL_DIM, "FULL");
    lv_obj_align(full, LV_ALIGN_TOP_RIGHT, -TRACK_X, 157);

    ui_hint(root, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT
                  " adjust  SELECT +10  CANCEL exit");
    refresh();
}

static void leave(void)
{
    save_level();
    wear_idle_leave();
    s_mood = s_percent = s_bolt = NULL;
    for (int i = 0; i < SEGMENTS; i++) {
        s_track[i] = NULL;
    }
}

static void on_tick(void)
{
    (void)wear_idle_on_tick();
}

static bool on_key(os_key_t key, bool repeat)
{
    if (wear_idle_on_key()) {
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
