/*
 * Host glue: pack ROMs from SD, boot Cannonball, map emu_pad → OutRun controls.
 */

#include "cannonball_host.h"
#include "cannonball_solana.hpp"

#include "apps/emu_pad.h"
#include "glue.hpp"
#include "outrun_data.h"
#include "outrun_alloc.hpp"
#include "sdl2/input.hpp"

#include "esp_heap_caps.h"
#include "esp_log.h"

#include <cstdio>
#include <cstring>

static const char *TAG = "cannonball";

static bool s_alive;
static uint16_t *s_fb;
static char s_status[96];
static uint32_t s_prev_joy;

extern "C" bool cannonball_core_boot(const char *romdir)
{
    s_alive = false;
    s_prev_joy = 0;
    snprintf(s_status, sizeof(s_status), "packing…");

    if (!romdir || !romdir[0]) {
        snprintf(s_status, sizeof(s_status), "no ROM dir");
        return false;
    }

    if (!outrun_data_init(romdir, true, NULL)) {
        outrun_data_error_t err = outrun_data_error();
        snprintf(s_status, sizeof(s_status), "data err %d (%d)", (int)err,
                 outrun_data_error_detail());
        ESP_LOGE(TAG, "outrun_data_init failed: %s", s_status);
        return false;
    }

    s_fb = (uint16_t *)outrun_psram_alloc(CANNONBALL_WIDTH * CANNONBALL_HEIGHT *
                                          sizeof(uint16_t));
    if (!s_fb) {
        snprintf(s_status, sizeof(s_status), "no FB memory");
        outrun_data_shutdown();
        return false;
    }
    memset(s_fb, 0, CANNONBALL_WIDTH * CANNONBALL_HEIGHT * sizeof(uint16_t));
    cannonball_solana_set_rgb565(s_fb);

    if (!outrun_engine_init()) {
        snprintf(s_status, sizeof(s_status), "engine init failed");
        outrun_psram_free(s_fb);
        s_fb = NULL;
        cannonball_solana_set_rgb565(NULL);
        outrun_data_shutdown();
        return false;
    }

    snprintf(s_status, sizeof(s_status), "running (muted)");
    s_alive = true;
    ESP_LOGI(TAG, "boot ok from %s", outrun_data_romdir());
    return true;
}

extern "C" void cannonball_core_halt(void)
{
    s_alive = false;
    /* Video / engine have no explicit shutdown that frees all; drop FB + data. */
    cannonball_solana_set_rgb565(NULL);
    if (s_fb) {
        outrun_psram_free(s_fb);
        s_fb = NULL;
    }
    outrun_data_shutdown();
    snprintf(s_status, sizeof(s_status), "halted");
}

static void feed_joy(uint32_t joy)
{
    /* Best-effort D-pad mapping for BP26 six-key pad. */
    input.set_button(Input::LEFT, (joy & EMU_PAD_LEFT) != 0);
    input.set_button(Input::RIGHT, (joy & EMU_PAD_RIGHT) != 0);
    input.set_button(Input::UP, (joy & EMU_PAD_UP) != 0);
    input.set_button(Input::DOWN, (joy & EMU_PAD_DOWN) != 0);

    /* SELECT = accelerate; CANCEL = brake */
    input.set_button(Input::ACCEL, (joy & EMU_PAD_A) != 0);
    input.set_button(Input::BRAKE, (joy & EMU_PAD_B) != 0);

    /* UP+DOWN or SELECT+CANCEL = Start; LEFT+RIGHT = Coin / gear nudge */
    bool start = (joy & EMU_PAD_START) != 0;
    bool select = (joy & EMU_PAD_SELECT) != 0;
    input.set_button(Input::START, start);
    input.set_button(Input::COIN, select);

    /* Gear: L/R chords (LEFT+RIGHT+UP/DOWN via emu_pad) toggle high/low. */
    bool gear = (joy & (EMU_PAD_L | EMU_PAD_R)) != 0;
    bool gear_edge = gear && !(s_prev_joy & (EMU_PAD_L | EMU_PAD_R));
    if (gear_edge) {
        input.set_button(Input::GEAR1, true);
    } else if (!gear) {
        input.set_button(Input::GEAR1, false);
    }

    /* Viewpoint change: face Start edge while not gearing. */
    bool view = start && !(s_prev_joy & EMU_PAD_START);
    input.set_button(Input::VIEWPOINT, view);

    s_prev_joy = joy;
}

extern "C" int cannonball_core_tick(uint32_t joy, const uint16_t **fb)
{
    if (!s_alive) {
        return -1;
    }
    feed_joy(joy);
    outrun_engine_tick();
    if (cannonball_solana_take_frame()) {
        if (fb) {
            *fb = s_fb;
        }
        return 1;
    }
    if (fb) {
        *fb = NULL;
    }
    return 0;
}

extern "C" bool cannonball_core_alive(void)
{
    return s_alive;
}

extern "C" const char *cannonball_core_status(void)
{
    return s_status;
}
