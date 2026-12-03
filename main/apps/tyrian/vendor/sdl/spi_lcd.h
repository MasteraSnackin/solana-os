#ifndef TFT_LCD_H
#define TFT_LCD_H

#include <stdint.h>

void spi_lcd_wait_finish(void);
void spi_lcd_send(uint16_t *scr);
void spi_lcd_send_boarder(uint16_t *scr, int boarder);
void spi_lcd_clear(void);
void spi_lcd_init(void);
void spi_lcd_deinit(void);
const uint16_t *spi_lcd_rgb_fb(void);

extern int16_t lcdpal[256];

#endif
