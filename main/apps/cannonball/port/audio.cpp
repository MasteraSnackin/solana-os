/*
 * Sound muted on Solana OS (reduced mode). YM2151 / SegaPCM are not mixed;
 * stubs keep the engine linkable without a board audio sink.
 */

#include "outrun_audio.hpp"

#include <cstdint>

void outrun_audio_frame(void) {}
void outrun_audio_pump(void) {}
void outrun_audio_reset(void) {}
void outrun_audio_vu_feed(void) {}
void outrun_audio_start_core1(void) {}

void outrun_audio_stats(uint32_t *pushed, uint32_t *dropped, uint32_t *starved, uint32_t *level)
{
    if (pushed) {
        *pushed = 0;
    }
    if (dropped) {
        *dropped = 0;
    }
    if (starved) {
        *starved = 0;
    }
    if (level) {
        *level = 0;
    }
}
