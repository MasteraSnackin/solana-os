// Wear idle sleep runtime: NVS timeout, backlight dim, LED ceiling.

#include "wear_idle.h"

#include "bsp.h"
#include "nvs.h"

#include "core/os.h"
#include "core/theme.h"

#define NVS_NS      "wearidle"
#define NVS_SECS    "secs"

static wear_idle_state_t s_st;
static int s_timeout_s = WEAR_IDLE_TIMEOUT_DEFAULT_S;
static bool s_active;

static void load_timeout(void)
{
    s_timeout_s = WEAR_IDLE_TIMEOUT_DEFAULT_S;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t secs;
    if (nvs_get_i32(h, NVS_SECS, &secs) == ESP_OK) {
        s_timeout_s = wear_idle_clamp_timeout_s((int)secs);
    }
    nvs_close(h);
}

static void save_timeout(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_set_i32(h, NVS_SECS, s_timeout_s) == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
}

static void apply_awake_backlight(void)
{
    os_brightness_apply();
}

static void apply_sleep_backlight(void)
{
    bsp_backlight_level(WEAR_IDLE_DIM_PCT);
}

void wear_idle_enter(void)
{
    load_timeout();
    s_active = true;
    wear_idle_state_reset(&s_st,
                          wear_idle_ticks_for_timeout(s_timeout_s, OS_TICK_MS),
                          true);
    apply_awake_backlight();
}

void wear_idle_leave(void)
{
    if (!s_active) {
        return;
    }
    if (s_st.asleep) {
        apply_awake_backlight();
    }
    s_st.asleep = false;
    s_st.enabled = false;
    s_active = false;
}

bool wear_idle_on_key(void)
{
    if (!s_active) {
        return false;
    }
    bool woke = wear_idle_state_input(&s_st);
    if (woke) {
        apply_awake_backlight();
    }
    return woke;
}

bool wear_idle_on_tick(void)
{
    if (!s_active) {
        return false;
    }
    bool entered = wear_idle_state_tick(&s_st);
    if (entered) {
        apply_sleep_backlight();
    }
    return entered;
}

bool wear_idle_asleep(void)
{
    return s_active && s_st.asleep;
}

int wear_idle_led_max(void)
{
    return wear_idle_led_ceiling(wear_idle_asleep(), OS_LED_MAX);
}

uint8_t wear_idle_scale_led(uint8_t value)
{
    return wear_idle_scale_channel(value, wear_idle_asleep(), OS_LED_MAX);
}

int wear_idle_timeout_s(void)
{
    return s_timeout_s;
}

void wear_idle_set_timeout_s(int seconds)
{
    s_timeout_s = wear_idle_clamp_timeout_s(seconds);
    save_timeout();
    if (s_active) {
        bool was = s_st.asleep;
        wear_idle_state_reset(&s_st,
                              wear_idle_ticks_for_timeout(s_timeout_s, OS_TICK_MS),
                              true);
        if (was) {
            apply_awake_backlight();
        }
    }
}
