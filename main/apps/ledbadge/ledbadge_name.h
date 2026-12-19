// Full-screen name layout + RGB565 raster for LED Badge (host-testable).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LEDBADGE_LCD_W          320
#define LEDBADGE_LCD_H          240
#define LEDBADGE_NAME_CAP       24
#define LEDBADGE_NAME_LINES_MAX 6

typedef struct {
    int scale;                              // LCD pixels per 5×7 font unit
    int lines;
    int longest_cols;                       // font columns on the longest line
    int origin_x;
    int origin_y;
    int line_cols[LEDBADGE_NAME_LINES_MAX];
    char line[LEDBADGE_NAME_LINES_MAX][LEDBADGE_NAME_CAP];
} ledbadge_name_layout_t;

// 5×7 columns for one character (same glyphs as the LED strip).
const uint8_t *ledbadge_glyph_cols(char c, int *n);

// Font columns of a string: 5 per glyph + 1 gap, no trailing gap.
int ledbadge_text_cols(const char *s);

enum {
    LEDBADGE_NAME_SIZE_SMALL = 0,
    LEDBADGE_NAME_SIZE_MEDIUM,
    LEDBADGE_NAME_SIZE_LARGE,
    LEDBADGE_NAME_SIZE_FULL,
    LEDBADGE_NAME_SIZE_COUNT
};

// Full display: wrap so the longest line can scale as large as possible on
// 320×240. Scroll: one tall line; the LCD marquee uses scroll_px.
// size is Small/Medium/Large/Full; Full keeps the previous maximum glyphs.
// scale is 0 when name is empty.
void ledbadge_name_layout(const char *name, bool scroll, int size,
                          ledbadge_name_layout_t *out);

// Paint a 320×240 RGB565 frame. scroll_px is the marquee offset in LCD pixels
// (ignored when scroll is false). rgb is 0xRRGGBB.
void ledbadge_name_raster(uint16_t *fb, const char *name, uint32_t rgb,
                          bool scroll, int scroll_px, const ledbadge_name_layout_t *lay);
