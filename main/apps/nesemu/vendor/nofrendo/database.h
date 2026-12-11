// Stubbed Retro-Go NES DB (full Mesen DB omitted to fit 4 MB OTA).
// iNES headers drive mapper/mirroring for Solana BP26.

#pragma once

#include <stdint.h>

typedef struct __attribute__((packed))
{
    uint32_t crc;
    uint32_t system:2;
    uint32_t mapper:8;
    uint32_t submap:3;
    uint32_t mirror:3;
    uint32_t battery:1;
    uint32_t prg_rom:10;
    uint32_t prg_ram:4;
    int16_t  chr_rom:10;
    int16_t  chr_ram:6;
} db_game_t;

static const db_game_t games_database[] = {
    {0},
};
