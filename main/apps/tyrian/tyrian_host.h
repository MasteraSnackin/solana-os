#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef SOLANA_OS_EMULATOR

static inline bool tyrian_core_boot(void)
{
    return false;
}

static inline void tyrian_core_halt(void) {}

static inline bool tyrian_core_alive(void)
{
    return false;
}

static inline void tyrian_host_request_quit(void) {}

#else

bool tyrian_core_boot(void);
void tyrian_core_halt(void);
bool tyrian_core_alive(void);
void tyrian_host_request_quit(void);
bool tyrian_host_quit_requested(void);
void tyrian_host_soft_exit(int code);

#endif

#ifdef __cplusplus
}
#endif
