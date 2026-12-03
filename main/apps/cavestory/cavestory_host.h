#pragma once

// C API around vendored NXEngine (libretro nxengine). The web emulator is
// C-only and does not compile the core; those builds get stubs.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAVESTORY_WIDTH     320
#define CAVESTORY_HEIGHT    240
#define CAVESTORY_FB_STRIDE 320

#ifdef __cplusplus
extern "C" {
#endif

#ifdef SOLANA_OS_EMULATOR

static inline bool cavestory_core_boot(const char *data_dir)
{
    (void)data_dir;
    return false;
}

static inline void cavestory_core_halt(void) {}

static inline int cavestory_core_tick(uint32_t joy, const uint16_t **fb)
{
    (void)joy;
    (void)fb;
    return 0;
}

static inline bool cavestory_core_alive(void)
{
    return false;
}

static inline const char *cavestory_core_title(void)
{
    return "";
}

#else

bool cavestory_core_boot(const char *data_dir);
void cavestory_core_halt(void);
// Run one NXEngine frame. Returns 1 if a new RGB565 frame is ready in *fb
// (320x240, stride CAVESTORY_FB_STRIDE), 0 if no picture this tick, -1 on quit.
int cavestory_core_tick(uint32_t joy, const uint16_t **fb);
bool cavestory_core_alive(void);
const char *cavestory_core_title(void);

#endif

#ifdef __cplusplus
}
#endif
