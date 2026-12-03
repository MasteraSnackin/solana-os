#pragma once

// Shared API for the three galagino-style arcade cores hosted by arcade_app.c.
// Games render into a caller-owned RGB565 framebuffer (FIELD_W × FIELD_H).

#include <stdbool.h>
#include <stdint.h>
#include "core/os.h"

#define ARCADE_FIELD_W  320
#define ARCADE_FIELD_H  168

typedef enum {
    ARCADE_GAME_GALAGA = 0,
    ARCADE_GAME_PACMAN,
    ARCADE_GAME_DKONG,
    ARCADE_GAME_COUNT
} arcade_game_id_t;

typedef struct {
    const char *id;          /* short id used in paths / NVS */
    const char *title;       /* picker row */
    const char *subtitle;    /* picker sub */
    const char *rom_hint;    /* expected SD layout blurb */
    void (*reset)(uint32_t seed);
    void (*tick)(void);      /* ~10 Hz (OS_TICK) */
    void (*draw)(uint16_t *fb);
    /* Return false only to request exit back to the game list. */
    bool (*on_key)(os_key_t key, bool repeat);
    const char *(*hud)(void);   /* "SCORE 123  BEST 456" */
    const char *(*hint)(void);
} arcade_game_ops_t;

const arcade_game_ops_t *arcade_galaga_ops(void);
const arcade_game_ops_t *arcade_pacman_ops(void);
const arcade_game_ops_t *arcade_dkong_ops(void);

static inline const arcade_game_ops_t *arcade_ops_for(arcade_game_id_t id)
{
    switch (id) {
    case ARCADE_GAME_GALAGA: return arcade_galaga_ops();
    case ARCADE_GAME_PACMAN: return arcade_pacman_ops();
    case ARCADE_GAME_DKONG:  return arcade_dkong_ops();
    default:                 return NULL;
    }
}
