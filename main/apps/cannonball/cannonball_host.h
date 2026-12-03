#pragma once

// C API around the vendored Cannonball (OutRun) engine.
// Web emulator builds get stubs (C-only).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CANNONBALL_WIDTH   320
#define CANNONBALL_HEIGHT  240
#define CANNONBALL_FB_STRIDE 320

#ifdef __cplusplus
extern "C" {
#endif

#ifdef SOLANA_OS_EMULATOR

static inline bool cannonball_core_boot(const char *romdir)
{
    (void)romdir;
    return false;
}

static inline void cannonball_core_halt(void) {}

static inline int cannonball_core_tick(uint32_t joy, const uint16_t **fb)
{
    (void)joy;
    (void)fb;
    return 0;
}

static inline bool cannonball_core_alive(void)
{
    return false;
}

static inline const char *cannonball_core_status(void)
{
    return "";
}

#else

bool cannonball_core_boot(const char *romdir);
void cannonball_core_halt(void);
/* Returns 1 if a new RGB565 320x240 frame is ready in *fb, 0 otherwise, -1 fatal. */
int cannonball_core_tick(uint32_t joy, const uint16_t **fb);
bool cannonball_core_alive(void);
const char *cannonball_core_status(void);

#endif

#ifdef __cplusplus
}
#endif
