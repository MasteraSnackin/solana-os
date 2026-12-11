// Soft IPS / IPS32 patcher for emulator ROM loads (Retro-Go / common loader style).

#include "emu_ips.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_log.h"

static const char *TAG = "emuips";

void emu_ips_sibling_path(char *out, size_t n, const char *rom_path)
{
    strlcpy(out, rom_path ? rom_path : "", n);
    char *slash = strrchr(out, '/');
    char *dot = strrchr(slash ? slash + 1 : out, '.');
    if (dot) {
        strlcpy(dot, ".ips", n - (size_t)(dot - out));
    } else if (out[0]) {
        strlcat(out, ".ips", n);
    }
}

bool emu_ips_sibling_exists(const char *rom_path)
{
    char path[256];
    struct stat st;
    emu_ips_sibling_path(path, sizeof(path), rom_path);
    return path[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 8;
}

static bool read_exact(FILE *f, void *buf, size_t n)
{
    return fread(buf, 1, n, f) == n;
}

static emu_ips_status_t apply_stream(FILE *f, bool ips32, size_t rom_size,
                                     uint8_t *data,
                                     emu_ips_poke_fn poke, emu_ips_fill_fn fill, void *ud,
                                     const char **err)
{
    unsigned applied = 0;
    uint8_t hdr[8];

    for (;;) {
        if (ips32) {
            if (!read_exact(f, hdr, 4)) {
                if (err) {
                    *err = "IPS truncated";
                }
                return EMU_IPS_BAD;
            }
            if (memcmp(hdr, "EEOF", 4) == 0) {
                break;
            }
            uint32_t off = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) |
                           ((uint32_t)hdr[2] << 8) | (uint32_t)hdr[3];
            if (!read_exact(f, hdr, 2)) {
                if (err) {
                    *err = "IPS truncated";
                }
                return EMU_IPS_BAD;
            }
            uint32_t len = ((uint32_t)hdr[0] << 8) | (uint32_t)hdr[1];
            if (len == 0) {
                if (!read_exact(f, hdr, 3)) {
                    if (err) {
                        *err = "IPS RLE truncated";
                    }
                    return EMU_IPS_BAD;
                }
                uint32_t rle = ((uint32_t)hdr[0] << 8) | (uint32_t)hdr[1];
                uint8_t val = hdr[2];
                if (!rle) {
                    continue;
                }
                if ((size_t)off + (size_t)rle > rom_size) {
                    ESP_LOGW(TAG, "IPS RLE @0x%X len %u past ROM %u — skip",
                             (unsigned)off, (unsigned)rle, (unsigned)rom_size);
                    continue;
                }
                if (data) {
                    memset(data + off, val, rle);
                } else if (fill && !fill(ud, off, val, rle)) {
                    if (err) {
                        *err = "IPS write failed";
                    }
                    return EMU_IPS_BAD;
                }
                applied++;
            } else {
                if ((size_t)off + (size_t)len > rom_size) {
                    ESP_LOGW(TAG, "IPS copy @0x%X len %u past ROM %u — skip",
                             (unsigned)off, (unsigned)len, (unsigned)rom_size);
                    if (fseek(f, (long)len, SEEK_CUR) != 0) {
                        if (err) {
                            *err = "IPS seek failed";
                        }
                        return EMU_IPS_BAD;
                    }
                    continue;
                }
                if (data) {
                    if (!read_exact(f, data + off, len)) {
                        if (err) {
                            *err = "IPS data truncated";
                        }
                        return EMU_IPS_BAD;
                    }
                } else {
                    uint8_t chunk[256];
                    uint32_t left = len;
                    uint32_t at = off;
                    while (left) {
                        uint32_t n = left > sizeof(chunk) ? (uint32_t)sizeof(chunk) : left;
                        if (!read_exact(f, chunk, n) || !poke || !poke(ud, at, chunk, n)) {
                            if (err) {
                                *err = "IPS data truncated";
                            }
                            return EMU_IPS_BAD;
                        }
                        at += n;
                        left -= n;
                    }
                }
                applied++;
            }
        } else {
            if (!read_exact(f, hdr, 3)) {
                if (err) {
                    *err = "IPS truncated";
                }
                return EMU_IPS_BAD;
            }
            if (memcmp(hdr, "EOF", 3) == 0) {
                break;
            }
            uint32_t off = ((uint32_t)hdr[0] << 16) | ((uint32_t)hdr[1] << 8) | (uint32_t)hdr[2];
            if (off == 0xFFFFFFu) {
                break;
            }
            if (!read_exact(f, hdr, 2)) {
                if (err) {
                    *err = "IPS truncated";
                }
                return EMU_IPS_BAD;
            }
            uint32_t len = ((uint32_t)hdr[0] << 8) | (uint32_t)hdr[1];
            if (len == 0) {
                if (!read_exact(f, hdr, 3)) {
                    if (err) {
                        *err = "IPS RLE truncated";
                    }
                    return EMU_IPS_BAD;
                }
                uint32_t rle = ((uint32_t)hdr[0] << 8) | (uint32_t)hdr[1];
                uint8_t val = hdr[2];
                if (!rle) {
                    continue;
                }
                if ((size_t)off + (size_t)rle > rom_size) {
                    ESP_LOGW(TAG, "IPS RLE @0x%X len %u past ROM %u — skip",
                             (unsigned)off, (unsigned)rle, (unsigned)rom_size);
                    continue;
                }
                if (data) {
                    memset(data + off, val, rle);
                } else if (fill && !fill(ud, off, val, rle)) {
                    if (err) {
                        *err = "IPS write failed";
                    }
                    return EMU_IPS_BAD;
                }
                applied++;
            } else {
                if ((size_t)off + (size_t)len > rom_size) {
                    ESP_LOGW(TAG, "IPS copy @0x%X len %u past ROM %u — skip",
                             (unsigned)off, (unsigned)len, (unsigned)rom_size);
                    if (fseek(f, (long)len, SEEK_CUR) != 0) {
                        if (err) {
                            *err = "IPS seek failed";
                        }
                        return EMU_IPS_BAD;
                    }
                    continue;
                }
                if (data) {
                    if (!read_exact(f, data + off, len)) {
                        if (err) {
                            *err = "IPS data truncated";
                        }
                        return EMU_IPS_BAD;
                    }
                } else {
                    uint8_t chunk[256];
                    uint32_t left = len;
                    uint32_t at = off;
                    while (left) {
                        uint32_t n = left > sizeof(chunk) ? (uint32_t)sizeof(chunk) : left;
                        if (!read_exact(f, chunk, n) || !poke || !poke(ud, at, chunk, n)) {
                            if (err) {
                                *err = "IPS data truncated";
                            }
                            return EMU_IPS_BAD;
                        }
                        at += n;
                        left -= n;
                    }
                }
                applied++;
            }
        }
    }

    if (applied == 0) {
        if (err) {
            *err = "IPS empty";
        }
        return EMU_IPS_BAD;
    }
    ESP_LOGI(TAG, "applied %u IPS record(s)", applied);
    return EMU_IPS_OK;
}

emu_ips_status_t emu_ips_apply_file(const char *ips_path, uint8_t *data, size_t size,
                                    const char **err)
{
    if (err) {
        *err = NULL;
    }
    if (!ips_path || !ips_path[0] || !data || !size) {
        return EMU_IPS_NONE;
    }
    FILE *f = fopen(ips_path, "rb");
    if (!f) {
        return EMU_IPS_NONE;
    }
    uint8_t magic[5];
    if (!read_exact(f, magic, 5)) {
        fclose(f);
        if (err) {
            *err = "IPS too short";
        }
        return EMU_IPS_BAD;
    }
    bool ips32 = false;
    if (!memcmp(magic, "PATCH", 5)) {
        ips32 = false;
    } else if (!memcmp(magic, "IPS32", 5)) {
        ips32 = true;
    } else {
        fclose(f);
        if (err) {
            *err = "Not an IPS file";
        }
        return EMU_IPS_BAD;
    }
    emu_ips_status_t st = apply_stream(f, ips32, size, data, NULL, NULL, NULL, err);
    fclose(f);
    return st;
}

emu_ips_status_t emu_ips_apply_sibling(const char *rom_path, uint8_t *data, size_t size,
                                       const char **err)
{
    char path[256];
    if (err) {
        *err = NULL;
    }
    if (!rom_path || !rom_path[0] || !data || !size) {
        return EMU_IPS_NONE;
    }
    emu_ips_sibling_path(path, sizeof(path), rom_path);
    if (!emu_ips_sibling_exists(rom_path)) {
        return EMU_IPS_NONE;
    }
    return emu_ips_apply_file(path, data, size, err);
}

emu_ips_status_t emu_ips_apply_sibling_paged(const char *rom_path, size_t rom_size,
                                             emu_ips_poke_fn poke, emu_ips_fill_fn fill,
                                             void *ud, const char **err)
{
    char path[256];
    if (err) {
        *err = NULL;
    }
    if (!rom_path || !rom_path[0] || !rom_size || !poke || !fill) {
        return EMU_IPS_NONE;
    }
    if (!emu_ips_sibling_exists(rom_path)) {
        return EMU_IPS_NONE;
    }
    emu_ips_sibling_path(path, sizeof(path), rom_path);
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) {
            *err = "Can't open IPS";
        }
        return EMU_IPS_BAD;
    }
    uint8_t magic[5];
    if (!read_exact(f, magic, 5)) {
        fclose(f);
        if (err) {
            *err = "IPS too short";
        }
        return EMU_IPS_BAD;
    }
    bool ips32 = false;
    if (!memcmp(magic, "PATCH", 5)) {
        ips32 = false;
    } else if (!memcmp(magic, "IPS32", 5)) {
        ips32 = true;
    } else {
        fclose(f);
        if (err) {
            *err = "Not an IPS file";
        }
        return EMU_IPS_BAD;
    }
    emu_ips_status_t st = apply_stream(f, ips32, rom_size, NULL, poke, fill, ud, err);
    fclose(f);
    return st;
}
