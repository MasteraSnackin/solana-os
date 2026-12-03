/* Unused 8bpp / alpha blit paths — keep symbols for SDL_blit.c without the code. */
#include <stddef.h>

struct SDL_Surface;
struct SDL_BlitInfo;
typedef void (*SDL_loblit)(struct SDL_BlitInfo *info);

SDL_loblit LRSDL_CalculateBlit0(struct SDL_Surface *surface, int blit_index)
{
  (void)surface;
  (void)blit_index;
  return NULL;
}

SDL_loblit LRSDL_CalculateBlit1(struct SDL_Surface *surface, int blit_index)
{
  (void)surface;
  (void)blit_index;
  return NULL;
}

SDL_loblit LRSDL_CalculateAlphaBlit(struct SDL_Surface *surface, int blit_index)
{
  (void)surface;
  (void)blit_index;
  return NULL;
}
