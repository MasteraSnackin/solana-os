/*
 * Cannonball engine boot + tick for Solana OS (ESP32-C5).
 * Adapted from pico-outrun port/glue.cpp — no Pico HDMI / Frens helpers.
 */

#include "glue.hpp"

#include <cstdio>

#include "frontend/config.hpp"
#include "globals.hpp"
#include "main.hpp"
#include "roms.hpp"
#include "video.hpp"

#include "engine/audio/osoundint.hpp"
#include "engine/oinputs.hpp"
#include "engine/outrun.hpp"

#include "outrun_audio.hpp"
#include "outrun_data.h"
#include "sdl2/input.hpp"

#include "esp_timer.h"

namespace cannonball
{
Audio audio;
int frame = 0;
bool tick_frame = true;
double frame_ms = 0;
int fps_counter = 0;
int state = STATE_BOOT;
}

static bool bind_roms(void)
{
    struct {
        RomLoader *dst;
        outrun_region_t region;
        const char *name;
    } bind[] = {
        {&roms.rom0, OUTRUN_REGION_ROM0, "rom0"},
        {&roms.rom1, OUTRUN_REGION_ROM1, "rom1"},
        {&roms.z80, OUTRUN_REGION_Z80, "z80"},
        {&roms.pcm, OUTRUN_REGION_PCM, "pcm"},
    };

    for (auto &b : bind) {
        uint32_t size = 0;
        const uint8_t *p = outrun_data_region(b.region, &size);
        if (!p) {
            printf("[cannonball] region %s missing\n", b.name);
            return false;
        }
        b.dst->set_flash(p, size);
    }
    return true;
}

bool outrun_engine_init(void)
{
    if (!outrun_data_valid()) {
        return false;
    }
    if (!bind_roms()) {
        return false;
    }

    /* Reduced mode: 30 fps logic, sound off, freeplay. */
    config.sound.enabled = 0;
    config.engine.freeplay = true;
    config.set_fps(config.video.fps);

    input.init();

    if (!video.init(&roms, &config.video)) {
        printf("[cannonball] video.init failed\n");
        return false;
    }

    /* Sound muted — skip osoundint.init to save PSRAM / CPU. */
    outrun_audio_reset();
    outrun.init();
    cannonball::state = cannonball::STATE_GAME;
    return true;
}

void outrun_engine_reset(void)
{
    outrun.init();
    cannonball::state = cannonball::STATE_GAME;
}

void outrun_engine_tick(void)
{
    using namespace cannonball;

    frame++;

    bool run_engine;
    if (config.fps == 60) {
        run_engine = true;
        tick_frame = frame & 1;
    } else {
        run_engine = (frame & 1) == 0;
        tick_frame = true;
    }

    /* Aggressive frameskip for ESP32-C5: protect logic, drop draws. */
    static uint32_t deadline_us;
    static int skipped;
    const uint32_t FRAME_US = 1000000u / 60u;
    const int MAX_SKIP = 3;

    uint32_t now_us = (uint32_t)esp_timer_get_time();
    if (deadline_us == 0) {
        deadline_us = now_us;
    }

    bool do_render = true;
    if ((int32_t)(now_us - deadline_us) > 0 && skipped < MAX_SKIP) {
        do_render = false;
        skipped++;
    } else {
        skipped = 0;
    }
    deadline_us += FRAME_US;
    if ((int32_t)(now_us - deadline_us) > (int32_t)(4u * FRAME_US)) {
        deadline_us = now_us;
    }

    if (run_engine) {
        if (tick_frame) {
            oinputs.tick();
            oinputs.do_gear();
        }
        outrun.tick(tick_frame);
        if (tick_frame) {
            input.frame_done();
        }
        if (do_render) {
            video.prepare_frame();
            video.render_frame();
        }
    }

    static uint32_t last_us, frames_since, drawn_since;
    frames_since++;
    if (do_render && run_engine) {
        drawn_since++;
    }
    uint32_t now = (uint32_t)esp_timer_get_time();
    if (now - last_us >= 1000000u) {
        outrun_fps_set(frames_since, drawn_since);
        printf("[cannonball] loop=%lu drawn=%lu\n", (unsigned long)frames_since,
               (unsigned long)drawn_since);
        frames_since = 0;
        drawn_since = 0;
        last_us = now;
    }
}
