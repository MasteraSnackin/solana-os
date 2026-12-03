#pragma once

#include "esp_attr.h"

/* IDF 6.x dropped EXT_RAM_ATTR; jkirsons OpenTyrian uses it for large BSS. */
#ifndef EXT_RAM_ATTR
#define EXT_RAM_ATTR EXT_RAM_BSS_ATTR
#endif

/* Redirect libc exit() so OpenTyrian never aborts the Solana OS firmware. */
void tyrian_host_soft_exit(int code) __attribute__((noreturn));

#ifdef exit
#undef exit
#endif
#define exit(code) tyrian_host_soft_exit(code)
