#pragma once
#include "esp_attr.h"
/* IDF 6.x: large Cannonball engine singletons must not sit in internal DRAM
 * when Tyrian + Cave Story + Arcade share the keep-all image. */
#ifndef EXT_RAM_ATTR
#define EXT_RAM_ATTR EXT_RAM_BSS_ATTR
#endif
