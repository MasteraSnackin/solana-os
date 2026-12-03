/*
 * RGB565 surface renderer for the BP26 ILI9341 (320x240).
 * OutRun is 320x224; letterboxed with 8 blank lines top and bottom.
 * draw_frame writes into a host-owned RGB565 buffer (set via cannonball_solana).
 */

#include "sdl2/rendersurface.hpp"

#include <cmath>
#include <cstring>

#include "cannonball_solana.hpp"

#define OUTRUN_YOFFSET ((240 - 224) / 2)

void RenderBase::convert_palette(uint32_t adr, uint32_t r1, uint32_t g1, uint32_t b1)
{
    adr >>= 1;

    uint32_t r = r1 * 8;
    uint32_t g = g1 * 8;
    uint32_t b = b1 * 8;

    /* ILI9341 RGB565 */
#define PACK_RGB() (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))

    rgb[adr] = PACK_RGB();

    r = r1 * shadow_multi / 31;
    g = g1 * shadow_multi / 31;
    b = b1 * shadow_multi / 31;

    rgb[adr + S16_PALETTE_ENTRIES] = PACK_RGB();
#undef PACK_RGB
}

void RenderBase::set_shadow_intensity(float f)
{
    shadow_multi = (int)std::round(255.0f * f);
}

bool Render::init(int src_width, int src_height, int /*scale*/, int /*video_mode*/,
                  int /*scanlines*/)
{
    this->src_width = src_width;
    this->src_height = src_height;
    return true;
}

void Render::disable() {}

bool Render::start_frame()
{
    return true;
}

bool Render::finalize_frame()
{
    return true;
}

void Render::draw_frame(uint16_t *pixels)
{
    uint16_t *dst_fb = cannonball_solana_rgb565();
    if (!dst_fb || !pixels) {
        return;
    }

    const uint16_t *lut = rgb;
    const int w = src_width;
    const int h = src_height;

    /* Clear letterbox bands once per frame (cheap vs full clear). */
    memset(dst_fb, 0, 320 * OUTRUN_YOFFSET * sizeof(uint16_t));
    memset(dst_fb + 320 * (OUTRUN_YOFFSET + h), 0,
           320 * (240 - OUTRUN_YOFFSET - h) * sizeof(uint16_t));

    for (int y = 0; y < h; y++) {
        uint16_t *dst = dst_fb + (y + OUTRUN_YOFFSET) * 320;
        const uint16_t *src = pixels + (y * w);
        for (int x = 0; x < w; x++) {
            dst[x] = lut[src[x] & 0x1fff];
        }
    }
    cannonball_solana_frame_ready();
}

void outrun_fps_set(unsigned long /*loop_fps*/, unsigned long /*drawn_fps*/) {}
void outrun_fps_overlay(void) {}
