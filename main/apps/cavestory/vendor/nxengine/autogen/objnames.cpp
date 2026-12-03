/* Size: name table omitted from flash; debug-only strings. */
#include "esp_attr.h"

#ifndef OBJ_LAST
#define OBJ_LAST 512
#endif

/* Non-const so EXT_RAM_BSS_ATTR lands in NOLOAD PSRAM, not flash .data. */
EXT_RAM_BSS_ATTR const char *object_names[OBJ_LAST];
