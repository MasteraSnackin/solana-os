#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Host RGB565 framebuffer (320x240). Render::draw_frame writes here. */
uint16_t *cannonball_solana_rgb565(void);
void cannonball_solana_set_rgb565(uint16_t *fb);
void cannonball_solana_frame_ready(void);
bool cannonball_solana_take_frame(void);

#ifdef __cplusplus
}
#endif
