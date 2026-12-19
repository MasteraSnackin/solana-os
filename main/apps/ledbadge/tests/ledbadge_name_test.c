/* Host tests for LED Badge full-screen name layout.
 *   cc -std=c11 -Wall -Wextra -Werror -O1 -I.. \
 *      ledbadge_name_test.c ../ledbadge_name.c -o /tmp/ledbadge_name_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ledbadge_name.h"

static int fails;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        fails++;
    }
}

static int ink_count(const uint16_t *fb)
{
    int n = 0;
    for (int i = 0; i < LEDBADGE_LCD_W * LEDBADGE_LCD_H; i++) {
        if (fb[i]) {
            n++;
        }
    }
    return n;
}

static void bbox(const uint16_t *fb, int *x0, int *y0, int *x1, int *y1)
{
    *x0 = LEDBADGE_LCD_W;
    *y0 = LEDBADGE_LCD_H;
    *x1 = -1;
    *y1 = -1;
    for (int y = 0; y < LEDBADGE_LCD_H; y++) {
        for (int x = 0; x < LEDBADGE_LCD_W; x++) {
            if (!fb[y * LEDBADGE_LCD_W + x]) {
                continue;
            }
            if (x < *x0) {
                *x0 = x;
            }
            if (y < *y0) {
                *y0 = y;
            }
            if (x > *x1) {
                *x1 = x;
            }
            if (y > *y1) {
                *y1 = y;
            }
        }
    }
}

int main(void)
{
    ledbadge_name_layout_t lay;
    uint16_t *fb = calloc((size_t)LEDBADGE_LCD_W * LEDBADGE_LCD_H, sizeof(uint16_t));
    expect(fb != NULL, "framebuffer");

    ledbadge_name_layout("", false, LEDBADGE_NAME_SIZE_FULL, &lay);
    expect(lay.scale == 0, "empty name has no scale");

    ledbadge_name_layout("A", false, LEDBADGE_NAME_SIZE_FULL, &lay);
    expect(lay.lines == 1, "single letter is one line");
    expect(lay.scale >= 30, "single letter scales to near panel height");
    expect(lay.longest_cols * lay.scale <= LEDBADGE_LCD_W, "A fits width");
    expect(7 * lay.scale <= LEDBADGE_LCD_H, "A fits height");

    ledbadge_name_layout("SOLANA", false, LEDBADGE_NAME_SIZE_FULL, &lay);
    expect(lay.lines == 1, "single word stays one line");
    expect(lay.scale >= 8, "SOLANA full display is larger than the old 32px preview");
    expect(lay.longest_cols * lay.scale <= LEDBADGE_LCD_W, "SOLANA longest line fits width");
    expect(lay.longest_cols * lay.scale >= 240, "SOLANA spans most of the panel width");
    {
        int block_h = (lay.lines * 7 + (lay.lines - 1)) * lay.scale;
        expect(block_h <= LEDBADGE_LCD_H, "SOLANA block fits height");
    }

    ledbadge_name_layout("DAVE", false, LEDBADGE_NAME_SIZE_FULL, &lay);
    expect(lay.lines == 1, "DAVE is not split mid-word");

    ledbadge_name_layout("DAVE SMITH", false, LEDBADGE_NAME_SIZE_FULL, &lay);
    expect(lay.lines >= 1, "two-word name lays out");
    expect(lay.longest_cols * lay.scale <= LEDBADGE_LCD_W, "longest line of DAVE SMITH fits");
    for (int i = 0; i < lay.lines; i++) {
        expect(lay.line_cols[i] <= lay.longest_cols, "line cols tracked");
        expect(lay.line[i][0] != 0, "wrapped line non-empty");
    }

    ledbadge_name_layout("ABCDEFGHIJKLMNOPQRSTUVWX", false, LEDBADGE_NAME_SIZE_FULL, &lay);
    expect(lay.longest_cols * lay.scale <= LEDBADGE_LCD_W, "24-char name longest line fits");
    expect(lay.scale >= 4, "long unspaced name wraps so glyphs stay readable");

    ledbadge_name_layout("SOLANA", true, LEDBADGE_NAME_SIZE_FULL, &lay);
    expect(lay.lines == 1, "scroll layout stays one line");
    expect(lay.scale >= 20, "scroll name stays tall on the LCD");
    ledbadge_name_raster(fb, "SOLANA", 0x9945FFu, true, 0, &lay);
    {
        int x0, y0, x1, y1;
        bbox(fb, &x0, &y0, &x1, &y1);
        expect(ink_count(fb) > 2000, "scroll frame paints large glyphs");
        expect(y0 <= 8 && (y1 - y0) >= 180, "scroll glyphs fill the panel height");
        expect(x0 <= 8, "scroll starts with the name on the left of the panel");
    }
    {
        uint16_t *later = calloc((size_t)LEDBADGE_LCD_W * LEDBADGE_LCD_H, sizeof(uint16_t));
        expect(later != NULL, "second scroll frame");
        ledbadge_name_raster(later, "SOLANA", 0x9945FFu, true, 40, &lay);
        expect(memcmp(fb, later, (size_t)LEDBADGE_LCD_W * LEDBADGE_LCD_H * sizeof(uint16_t)) != 0,
               "scroll offset moves the LCD name");
        free(later);
    }

    /* Full display stays a static fitted name. */
    ledbadge_name_layout("SOLANA", false, LEDBADGE_NAME_SIZE_FULL, &lay);
    expect(lay.longest_cols * lay.scale <= LEDBADGE_LCD_W, "LCD SOLANA fits the panel width");
    ledbadge_name_raster(fb, "SOLANA", 0x9945FFu, false, 0, &lay);
    {
        int x0, y0, x1, y1;
        bbox(fb, &x0, &y0, &x1, &y1);
        expect(x0 >= 4 && x1 <= LEDBADGE_LCD_W - 5, "fitted SOLANA is not clipped to an edge");
        expect(y0 >= 4 && y1 <= LEDBADGE_LCD_H - 5, "fitted SOLANA stays inside the panel");
        expect((x1 - x0) >= 240, "fitted SOLANA is a full-width readable name");
    }

    ledbadge_name_layout("SOLANA", false, LEDBADGE_NAME_SIZE_FULL, &lay);
    ledbadge_name_raster(fb, "SOLANA", 0x9945FFu, false, 0, &lay);
    expect(ink_count(fb) > 2000, "full display paints a large name");
    int x0, y0, x1, y1;
    bbox(fb, &x0, &y0, &x1, &y1);
    expect(x0 >= 0 && y0 >= 0 && x1 < LEDBADGE_LCD_W && y1 < LEDBADGE_LCD_H, "ink stays on panel");
    expect((x1 - x0) >= 240, "SOLANA ink spans most of the LCD width");
    expect((y1 - y0) > 28, "SOLANA ink is taller than the old 28px preview");

    ledbadge_name_layout("HI", true, LEDBADGE_NAME_SIZE_FULL, &lay);
    ledbadge_name_raster(fb, "HI", 0x14F195u, true, 0, &lay);
    expect(ink_count(fb) > 500, "scroll paints glyphs");


    /* Size steps shrink both layouts; Full keeps the previous maximum. */
    {
        ledbadge_name_layout_t full, small, medium;
        ledbadge_name_layout("SOLANA", true, LEDBADGE_NAME_SIZE_FULL, &full);
        ledbadge_name_layout("SOLANA", true, LEDBADGE_NAME_SIZE_SMALL, &small);
        ledbadge_name_layout("SOLANA", true, LEDBADGE_NAME_SIZE_MEDIUM, &medium);
        expect(small.scale < medium.scale && medium.scale < full.scale,
               "scroll size steps increase toward Full");
        expect(small.scale >= 4, "small scroll name stays readable");
        ledbadge_name_raster(fb, "SOLANA", 0x9945FFu, true, 0, &small);
        {
            int x0, y0, x1, y1;
            bbox(fb, &x0, &y0, &x1, &y1);
            expect(ink_count(fb) > 400, "small scroll still paints glyphs");
            expect((y1 - y0) < 180, "small scroll glyphs are shorter than Full");
            expect(y0 > 8 && y1 < LEDBADGE_LCD_H - 8, "small scroll name stays centered on the panel");
        }
        {
            uint16_t *later = calloc((size_t)LEDBADGE_LCD_W * LEDBADGE_LCD_H, sizeof(uint16_t));
            expect(later != NULL, "small scroll second frame");
            ledbadge_name_raster(later, "SOLANA", 0x9945FFu, true, 40, &small);
            expect(memcmp(fb, later, (size_t)LEDBADGE_LCD_W * LEDBADGE_LCD_H * sizeof(uint16_t)) != 0,
                   "small scroll offset still moves the LCD name");
            free(later);
        }
        ledbadge_name_layout("SOLANA", false, LEDBADGE_NAME_SIZE_FULL, &full);
        ledbadge_name_layout("SOLANA", false, LEDBADGE_NAME_SIZE_SMALL, &small);
        expect(small.scale < full.scale, "full display Small is smaller than Full");
        expect(small.longest_cols * small.scale <= LEDBADGE_LCD_W, "small full display still fits width");
        ledbadge_name_raster(fb, "SOLANA", 0x9945FFu, false, 0, &small);
        {
            int x0, y0, x1, y1;
            bbox(fb, &x0, &y0, &x1, &y1);
            expect(x0 >= 4 && x1 <= LEDBADGE_LCD_W - 5, "small fitted SOLANA stays on the panel");
            expect(y0 >= 4 && y1 <= LEDBADGE_LCD_H - 5, "small fitted SOLANA stays inside the height");
            expect((y1 - y0) < 7 * full.scale, "small fitted SOLANA is shorter than Full");
        }
    }

    free(fb);
    if (fails) {
        fprintf(stderr, "%d check(s) failed\n", fails);
        return 1;
    }
    printf("ledbadge_name_test: PASS\n");
    return 0;
}
