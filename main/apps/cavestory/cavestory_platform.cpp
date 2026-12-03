// Solana OS platform for vendored NXEngine (replaces libretro.cpp).
// RGB565 320x240 framebuffer; joypad from emu_pad bits; audio muted.

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "libretro.h"
#include "libretro_shared.h"
#include "graphics/graphics.h"
#include "input.h"
#include "nx.h"
#include "cavestory_host.h"
#include "apps/emu_pad.h"

extern bool pre_main(void);
extern void post_main(void);
extern bool run_main(void);

void *retro_frame_buffer;
unsigned retro_frame_buffer_width;
unsigned retro_frame_buffer_height;
unsigned retro_frame_buffer_pitch;

extern "C" bool libretro_supports_bitmasks = true;

bool retro_60hz = true;
unsigned pitch;

static const char *TAG = "cavestory";
static bool s_alive;
static uint32_t s_joy;
static unsigned s_frame_cnt;
static char s_title[64];

static void nx_esp_log(enum retro_log_level level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    esp_log_level_t lv = ESP_LOG_INFO;
    if (level == RETRO_LOG_ERROR) {
        lv = ESP_LOG_ERROR;
    } else if (level == RETRO_LOG_WARN) {
        lv = ESP_LOG_WARN;
    } else if (level == RETRO_LOG_DEBUG) {
        lv = ESP_LOG_DEBUG;
    }
    esp_log_writev(lv, TAG, fmt, ap);
    va_end(ap);
}

retro_log_printf_t log_cb = nx_esp_log;

unsigned retro_get_tick(void)
{
    return s_frame_cnt;
}

extern "C" const char *retro_get_save_dir(void)
{
    return g_dir;
}

extern "C" int16_t input_state_wrapper(unsigned port, unsigned device,
                                       unsigned index, unsigned id)
{
    (void)port;
    (void)index;
    if (device != RETRO_DEVICE_JOYPAD) {
        return 0;
    }
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
        int16_t bits = 0;
        if (s_joy & EMU_PAD_UP) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_UP);
        }
        if (s_joy & EMU_PAD_DOWN) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_DOWN);
        }
        if (s_joy & EMU_PAD_LEFT) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_LEFT);
        }
        if (s_joy & EMU_PAD_RIGHT) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_RIGHT);
        }
        // Badge SELECT → jump (Cave Story Z); CANCEL → fire (X).
        if (s_joy & EMU_PAD_A) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_B);
        }
        if (s_joy & EMU_PAD_B) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_A);
        }
        if (s_joy & EMU_PAD_START) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_START); // inventory
        }
        if (s_joy & EMU_PAD_SELECT) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_X); // map
        }
        if (s_joy & EMU_PAD_L) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_L);
        }
        if (s_joy & EMU_PAD_R) {
            bits |= (1 << RETRO_DEVICE_ID_JOYPAD_R);
        }
        return bits;
    }
    switch (id) {
    case RETRO_DEVICE_ID_JOYPAD_UP:
        return (s_joy & EMU_PAD_UP) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_DOWN:
        return (s_joy & EMU_PAD_DOWN) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_LEFT:
        return (s_joy & EMU_PAD_LEFT) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_RIGHT:
        return (s_joy & EMU_PAD_RIGHT) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_A:
        return (s_joy & EMU_PAD_B) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_B:
        return (s_joy & EMU_PAD_A) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_START:
        return (s_joy & EMU_PAD_START) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_X:
        return (s_joy & EMU_PAD_SELECT) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_L:
        return (s_joy & EMU_PAD_L) ? 1 : 0;
    case RETRO_DEVICE_ID_JOYPAD_R:
        return (s_joy & EMU_PAD_R) ? 1 : 0;
    default:
        return 0;
    }
}

static void setup_mappings(void)
{
    memset(inputs, 0, sizeof(inputs));
    memset(lastinputs, 0, sizeof(lastinputs));
    memset(mappings, 0, sizeof(mappings));
    for (unsigned i = 0; i < INPUT_COUNT; ++i) {
        mappings[i] = RETROK_DUMMY;
    }
    controller_device = RETRO_DEVICE_JOYPAD;
    mappings[LEFTKEY] = RETRO_DEVICE_ID_JOYPAD_LEFT;
    mappings[RIGHTKEY] = RETRO_DEVICE_ID_JOYPAD_RIGHT;
    mappings[UPKEY] = RETRO_DEVICE_ID_JOYPAD_UP;
    mappings[DOWNKEY] = RETRO_DEVICE_ID_JOYPAD_DOWN;
    mappings[JUMPKEY] = RETRO_DEVICE_ID_JOYPAD_B;
    mappings[FIREKEY] = RETRO_DEVICE_ID_JOYPAD_A;
    mappings[PREVWPNKEY] = RETRO_DEVICE_ID_JOYPAD_L;
    mappings[NEXTWPNKEY] = RETRO_DEVICE_ID_JOYPAD_R;
    mappings[MAPSYSTEMKEY] = RETRO_DEVICE_ID_JOYPAD_X;
    mappings[INVENTORYKEY] = RETRO_DEVICE_ID_JOYPAD_START;
    mappings[F3KEY] = RETRO_DEVICE_ID_JOYPAD_SELECT;
    libretro_supports_bitmasks = true;
}


bool cavestory_core_boot(const char *data_dir)
{
    cavestory_core_halt();
    if (!data_dir || !data_dir[0]) {
        return false;
    }
    strlcpy(g_dir, data_dir, sizeof(g_dir));
    strlcpy(s_title, "Cave Story", sizeof(s_title));
    setup_mappings();
    s_frame_cnt = 0;
    s_joy = 0;
    retro_frame_buffer = NULL;
    ESP_LOGI(TAG, "boot g_dir=%s", g_dir);
    retro_init_saves();
    if (pre_main()) {
        ESP_LOGE(TAG, "pre_main failed (need freeware data under %s)", g_dir);
        post_main();
        return false;
    }
    s_alive = true;
    return true;
}

void cavestory_core_halt(void)
{
    if (s_alive) {
        post_main();
    }
    s_alive = false;
    retro_frame_buffer = NULL;
    s_joy = 0;
}

bool cavestory_core_alive(void)
{
    return s_alive;
}

const char *cavestory_core_title(void)
{
    return s_title;
}

int cavestory_core_tick(uint32_t joy, const uint16_t **fb)
{
    if (!s_alive) {
        return -1;
    }
    s_joy = joy;
    if (!game.running) {
        s_alive = false;
        return -1;
    }

    if (screen) {
        screen->Flip();
    }
    while (!run_main()) {
        if (!game.running) {
            s_alive = false;
            return -1;
        }
    }
    s_frame_cnt++;

    if (fb) {
        *fb = (const uint16_t *)retro_frame_buffer;
    }
    return retro_frame_buffer ? 1 : 0;
}
