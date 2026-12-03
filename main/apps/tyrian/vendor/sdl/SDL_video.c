#include "SDL_video.h"
#include "spi_lcd.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

SDL_Surface *primary_surface;

int SDL_LockSurface(SDL_Surface *surface)
{
    (void)surface;
    return 0;
}

void SDL_UnlockSurface(SDL_Surface *surface)
{
    (void)surface;
}

void SDL_UpdateRect(SDL_Surface *screen, Sint32 x, Sint32 y, Sint32 w, Sint32 h)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    SDL_Flip(screen);
}

SDL_VideoInfo *SDL_GetVideoInfo(void)
{
    return calloc(1, sizeof(SDL_VideoInfo));
}

char *SDL_VideoDriverName(char *namebuf, int maxlen)
{
    if (namebuf && maxlen > 0) {
        strlcpy(namebuf, "solana-bsp-ili9341", (size_t)maxlen);
        return namebuf;
    }
    return (char *)"solana-bsp-ili9341";
}

SDL_Rect **SDL_ListModes(SDL_PixelFormat *format, Uint32 flags)
{
    (void)format;
    (void)flags;
    static SDL_Rect mode = { 0, 0, 320, 200 };
    static SDL_Rect *modes[] = { &mode, NULL };
    return modes;
}

void SDL_WM_SetCaption(const char *title, const char *icon)
{
    (void)title;
    (void)icon;
}

char *SDL_GetKeyName(SDLKey key)
{
    (void)key;
    return (char *)"";
}

SDL_Keymod SDL_GetModState(void)
{
    return (SDL_Keymod)0;
}

Uint32 SDL_GetTicks(void)
{
    return (Uint32)(esp_timer_get_time() / 1000ULL);
}

Uint32 SDL_WasInit(Uint32 flags)
{
    (void)flags;
    return 0;
}

int SDL_InitSubSystem(Uint32 flags)
{
    if (flags & SDL_INIT_VIDEO) {
        spi_lcd_init();
    }
    return 0;
}

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask)
{
    (void)Rmask;
    (void)Gmask;
    (void)Bmask;
    (void)Amask;
    if (depth != 8) {
        depth = 8;
    }
    SDL_Surface *surface = calloc(1, sizeof(SDL_Surface));
    if (!surface) {
        return NULL;
    }
    SDL_PixelFormat *pf = calloc(1, sizeof(SDL_PixelFormat));
    if (!pf) {
        free(surface);
        return NULL;
    }
    static SDL_Color col = { 0, 0, 0, 0 };
    static SDL_Palette pal = { 1, &col };
    pf->palette = &pal;
    pf->BitsPerPixel = 8;
    pf->BytesPerPixel = 1;

    surface->flags = flags;
    surface->format = pf;
    surface->w = width;
    surface->h = height;
    surface->pitch = width;
    surface->clip_rect = (SDL_Rect){ 0, 0, width, height };
    surface->refcount = 1;
    surface->pixels = heap_caps_malloc((size_t)width * (size_t)height, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!surface->pixels) {
        free(pf);
        free(surface);
        return NULL;
    }
    memset(surface->pixels, 0, (size_t)width * (size_t)height);
    if (!primary_surface) {
        primary_surface = surface;
    }
    return surface;
}

int SDL_FillRect(SDL_Surface *dst, SDL_Rect *dstrect, Uint32 color)
{
    if (!dst || !dst->pixels) {
        return 0;
    }
    if (dstrect) {
        for (int y = dstrect->y; y < dstrect->y + dstrect->h; y++) {
            if (y < 0 || y >= dst->h) {
                continue;
            }
            int x = dstrect->x < 0 ? 0 : dstrect->x;
            int w = dstrect->w;
            if (x + w > dst->w) {
                w = dst->w - x;
            }
            if (w > 0) {
                memset((unsigned char *)dst->pixels + y * dst->pitch + x, (unsigned char)color, (size_t)w);
            }
        }
    } else {
        memset(dst->pixels, (unsigned char)color, (size_t)dst->pitch * (size_t)dst->h);
    }
    return 0;
}

SDL_Surface *SDL_GetVideoSurface(void)
{
    return primary_surface;
}

Uint32 SDL_MapRGB(SDL_PixelFormat *fmt, Uint8 r, Uint8 g, Uint8 b)
{
    if (fmt && fmt->BitsPerPixel == 16) {
        uint16_t bb = (b >> 3) & 0x1f;
        uint16_t gg = ((g >> 2) & 0x3f) << 5;
        uint16_t rr = ((r >> 3) & 0x1f) << 11;
        return (Uint32)(rr | gg | bb);
    }
    (void)r;
    (void)g;
    (void)b;
    return 0;
}

int SDL_SetColors(SDL_Surface *surface, SDL_Color *colors, int firstcolor, int ncolors)
{
    (void)surface;
    for (int i = firstcolor; i < firstcolor + ncolors; i++) {
        int v = ((colors[i].r >> 3) << 11) + ((colors[i].g >> 2) << 5) + (colors[i].b >> 3);
        /* native-endian RGB565 for bsp_lcd_blit_rgb565 */
        lcdpal[i] = (int16_t)v;
    }
    return 1;
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
    (void)width;
    (void)height;
    (void)bpp;
    (void)flags;
    if (!primary_surface) {
        return SDL_CreateRGBSurface(0, 320, 200, 8, 0, 0, 0, 0);
    }
    return SDL_GetVideoSurface();
}

void SDL_FreeSurface(SDL_Surface *surface)
{
    if (!surface) {
        return;
    }
    if (surface == primary_surface) {
        primary_surface = NULL;
    }
    heap_caps_free(surface->pixels);
    free(surface->format);
    free(surface);
}

void SDL_QuitSubSystem(Uint32 flags)
{
    (void)flags;
}

int SDL_Flip(SDL_Surface *screen)
{
    if (!screen || !screen->pixels) {
        return 0;
    }
    spi_lcd_send_boarder((uint16_t *)screen->pixels, 20);
    return 0;
}

int SDL_VideoModeOK(int width, int height, int bpp, Uint32 flags)
{
    (void)width;
    (void)height;
    (void)flags;
    return bpp == 8 ? 1 : 0;
}

SemaphoreHandle_t display_mutex;

void SDL_LockDisplay(void)
{
    if (!display_mutex) {
        display_mutex = xSemaphoreCreateMutex();
    }
    if (display_mutex) {
        xSemaphoreTake(display_mutex, portMAX_DELAY);
    }
}

void SDL_UnlockDisplay(void)
{
    if (display_mutex) {
        xSemaphoreGive(display_mutex);
    }
}
