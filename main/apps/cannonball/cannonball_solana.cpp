#include "cannonball_solana.hpp"

static uint16_t *s_fb;
static volatile bool s_ready;

extern "C" uint16_t *cannonball_solana_rgb565(void)
{
    return s_fb;
}

extern "C" void cannonball_solana_set_rgb565(uint16_t *fb)
{
    s_fb = fb;
    s_ready = false;
}

extern "C" void cannonball_solana_frame_ready(void)
{
    s_ready = true;
}

extern "C" bool cannonball_solana_take_frame(void)
{
    if (!s_ready) {
        return false;
    }
    s_ready = false;
    return true;
}
