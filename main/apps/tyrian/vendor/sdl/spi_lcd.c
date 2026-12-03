// Solana OS / BP26: palette→RGB565 blit via bsp_lcd (replaces Gadget Workbench SPI LCD).
#include "esp_attr.h"
#include "spi_lcd.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

#include "bsp.h"

static const char *TAG = "tyrian-lcd";

EXT_RAM_BSS_ATTR int16_t lcdpal[256];

static uint16_t *s_rgb;
static const int VGA_W = 320;
static const int VGA_H = 200;
static const int BLIT_Y = (BOARD_LCD_V_RES - VGA_H) / 2; /* letterbox 20+20 */

void spi_lcd_init(void)
{
    if (!s_rgb) {
        s_rgb = heap_caps_malloc((size_t)VGA_W * VGA_H * sizeof(uint16_t),
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_rgb) {
            ESP_LOGE(TAG, "no PSRAM for RGB565 fb");
            return;
        }
        memset(s_rgb, 0, (size_t)VGA_W * VGA_H * sizeof(uint16_t));
    }
}

void spi_lcd_clear(void)
{
    if (s_rgb) {
        memset(s_rgb, 0, (size_t)VGA_W * VGA_H * sizeof(uint16_t));
    }
}

void spi_lcd_wait_finish(void)
{
}

void spi_lcd_send(uint16_t *scr)
{
    spi_lcd_send_boarder(scr, BLIT_Y);
}

/* scr is 8-bit indexed 320x200 (stored as uint16_t* for historical API). */
void spi_lcd_send_boarder(uint16_t *scr, int boarder)
{
    if (!scr) {
        return;
    }
    if (!s_rgb) {
        spi_lcd_init();
        if (!s_rgb) {
            return;
        }
    }
    const uint8_t *src = (const uint8_t *)scr;
    for (int i = 0; i < VGA_W * VGA_H; i++) {
        s_rgb[i] = (uint16_t)lcdpal[src[i]];
    }
    int y = boarder >= 0 ? boarder : BLIT_Y;
    (void)bsp_lcd_blit_rgb565(0, y, VGA_W, VGA_H, s_rgb, VGA_W);
}

void spi_lcd_deinit(void)
{
    heap_caps_free(s_rgb);
    s_rgb = NULL;
}

const uint16_t *spi_lcd_rgb_fb(void)
{
    return s_rgb;
}
