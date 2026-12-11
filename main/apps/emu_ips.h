#pragma once

// Soft-apply a sibling .ips (or IPS32) patch to an in-memory ROM.
// Never rewrites the ROM file on SD — only the RAM image.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    EMU_IPS_NONE = 0,   // no sibling .ips
    EMU_IPS_OK,         // applied at least one record
    EMU_IPS_BAD,        // present but invalid / unreadable
} emu_ips_status_t;

// rom_path → out as same basename with ".ips".
void emu_ips_sibling_path(char *out, size_t n, const char *rom_path);

// True when a non-empty sibling .ips exists next to the ROM.
bool emu_ips_sibling_exists(const char *rom_path);

// Apply sibling .ips / IPS32 to data[0..size). On EMU_IPS_BAD, *err may name why.
// Records that overrun size are skipped (soft); a bad header/EOF is EMU_IPS_BAD.
emu_ips_status_t emu_ips_apply_sibling(const char *rom_path, uint8_t *data, size_t size,
                                       const char **err);

// Apply an explicit patch file (same rules). Returns EMU_IPS_NONE if missing.
emu_ips_status_t emu_ips_apply_file(const char *ips_path, uint8_t *data, size_t size,
                                    const char **err);

// Byte-at-a-time applicator for paged ROM stores (GBA). poke(ud, off, src, n)
// writes n bytes from src (or fills with *src when n has high bit? — use fill API).
typedef bool (*emu_ips_poke_fn)(void *ud, uint32_t offset, const uint8_t *src, uint32_t len);
typedef bool (*emu_ips_fill_fn)(void *ud, uint32_t offset, uint8_t value, uint32_t len);

emu_ips_status_t emu_ips_apply_sibling_paged(const char *rom_path, size_t rom_size,
                                             emu_ips_poke_fn poke, emu_ips_fill_fn fill,
                                             void *ud, const char **err);
