#pragma once

#include "esp_attr.h"

/*
 * Large Tyrian statics: park in PSRAM *without* boot-time zeroing.
 * EXT_RAM_BSS_ATTR is wiped during startup (adds to soft-hang / SW_CPU
 * pressure on keep-all). NOINIT defers init until tyrian_core_boot().
 * IDF 6.x dropped EXT_RAM_ATTR; jkirsons OpenTyrian still uses the name.
 */
#ifndef EXT_RAM_ATTR
#if defined(EXT_RAM_NOINIT_ATTR)
#define EXT_RAM_ATTR EXT_RAM_NOINIT_ATTR
#else
#define EXT_RAM_ATTR EXT_RAM_BSS_ATTR
#endif
#endif

/* Redirect libc exit() so OpenTyrian never aborts the Solana OS firmware. */
void tyrian_host_soft_exit(int code) __attribute__((noreturn));

#ifdef exit
#undef exit
#endif
#define exit(code) tyrian_host_soft_exit(code)
