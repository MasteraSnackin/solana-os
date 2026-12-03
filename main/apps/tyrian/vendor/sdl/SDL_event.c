// Button polling for Solana OS BP26 (D-pad + SELECT/CANCEL) → SDL key events.
#include "SDL_event.h"

#include <string.h>

#include "bsp.h"
#include "core/os.h"
#include "tyrian_host.h"

bool initInput = false;

typedef struct {
    uint8_t up, down, left, right, a, b;
} PadState;

static PadState s_last;

static int emit(int on, uint8_t *prev, SDL_Scancode sc, SDL_Keycode kc, SDL_Event *event)
{
    if (on == *prev) {
        return 0;
    }
    *prev = (uint8_t)on;
    event->key.keysym.scancode = sc;
    event->key.keysym.sym = kc;
    event->key.keysym.mod = 0;
    event->key.type = on ? SDL_KEYDOWN : SDL_KEYUP;
    event->key.state = on ? SDL_PRESSED : SDL_RELEASED;
    return 1;
}

int SDL_PollEvent(SDL_Event *event)
{
    if (!initInput) {
        inputInit();
    }
    if (!event) {
        return 0;
    }
    memset(event, 0, sizeof(*event));

    /* Force-quit from OS leave / exit chord — soft-exit on this task. */
    if (tyrian_host_quit_requested()) {
        tyrian_host_soft_exit(0);
    }

    uint32_t b = bsp_buttons_get();
    int up = !!(b & os_key_button(OS_KEY_UP));
    int down = !!(b & os_key_button(OS_KEY_DOWN));
    int left = !!(b & os_key_button(OS_KEY_LEFT));
    int right = !!(b & os_key_button(OS_KEY_RIGHT));
    int a = !!(b & os_key_button(OS_KEY_SELECT));
    int cancel = !!(b & os_key_button(OS_KEY_BACK));

    /* Chord: UP+DOWN = Enter (menu confirm / start). */
    int enter = up && down;
    if (enter) {
        up = down = 0;
    }
    /* Chord: LEFT+RIGHT = Escape (menu). */
    int esc_chord = left && right;
    if (esc_chord) {
        left = right = 0;
    }

    if (emit(up, &s_last.up, SDL_SCANCODE_UP, SDLK_UP, event)) {
        return 1;
    }
    if (emit(down, &s_last.down, SDL_SCANCODE_DOWN, SDLK_DOWN, event)) {
        return 1;
    }
    if (emit(left, &s_last.left, SDL_SCANCODE_LEFT, SDLK_LEFT, event)) {
        return 1;
    }
    if (emit(right, &s_last.right, SDL_SCANCODE_RIGHT, SDLK_RIGHT, event)) {
        return 1;
    }
    /* SELECT = fire (Space); also Ctrl for sidekick when held with fire in menus. */
    if (emit(a, &s_last.a, SDL_SCANCODE_SPACE, SDLK_SPACE, event)) {
        return 1;
    }
    /* CANCEL = Escape; Enter chord via UP+DOWN already handled. */
    if (emit(cancel || esc_chord, &s_last.b, SDL_SCANCODE_ESCAPE, SDLK_ESCAPE, event)) {
        return 1;
    }
    /* Inject Enter as a one-shot when chord appears. */
    static uint8_t enter_prev;
    if (emit(enter, &enter_prev, SDL_SCANCODE_RETURN, SDLK_RETURN, event)) {
        return 1;
    }
    return 0;
}

void inputInit(void)
{
    memset(&s_last, 0, sizeof(s_last));
    initInput = true;
}
