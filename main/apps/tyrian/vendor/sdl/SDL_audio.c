// Audio muted on BP26 (no I2S speaker path in Solana OS game apps).
#include "SDL_audio.h"

#include <string.h>

int SDL_OpenAudio(SDL_AudioSpec *desired, SDL_AudioSpec *obtained)
{
    if (obtained && desired) {
        *obtained = *desired;
        obtained->freq = desired->freq ? desired->freq : 11025;
        obtained->samples = desired->samples ? desired->samples : 512;
    }
    return 0;
}

void SDL_PauseAudio(int pause_on)
{
    (void)pause_on;
}

void SDL_CloseAudio(void)
{
}

void SDL_LockAudio(void)
{
}

void SDL_UnlockAudio(void)
{
}

int SDL_BuildAudioCVT(SDL_AudioCVT *cvt, Uint16 src_format, Uint8 src_channels, int src_rate,
                      Uint16 dst_format, Uint8 dst_channels, int dst_rate)
{
    (void)src_format;
    (void)src_channels;
    (void)src_rate;
    (void)dst_format;
    (void)dst_channels;
    (void)dst_rate;
    if (cvt) {
        memset(cvt, 0, sizeof(*cvt));
        cvt->len_mult = 1;
        cvt->len_ratio = 1.0;
    }
    return 0;
}

int SDL_ConvertAudio(SDL_AudioCVT *cvt)
{
    (void)cvt;
    return 0;
}

void SDL_MixAudio(Uint8 *dst, const Uint8 *src, Uint32 len, int volume)
{
    (void)dst;
    (void)src;
    (void)len;
    (void)volume;
}
