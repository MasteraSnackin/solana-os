#include "SDL_input.h"

#include <string.h>

void SDL_SetModState(SDL_Keymod modstate)
{
    (void)modstate;
}

SDL_GrabMode SDL_WM_GrabInput(SDL_GrabMode mode)
{
    (void)mode;
    return SDL_GRAB_OFF;
}

int SDL_ShowCursor(int toggle)
{
    (void)toggle;
    return 0;
}

/* Joystick API unused on BP26 — OpenTyrian's joystick.c is already stubbed. */
void SDL_LockJoysticks(void) {}
void SDL_UnlockJoysticks(void) {}

int SDL_NumJoysticks(void)
{
    return 0;
}

SDL_Joystick *SDL_JoystickOpen(int device_index)
{
    (void)device_index;
    return NULL;
}

void SDL_JoystickClose(SDL_Joystick *joystick)
{
    (void)joystick;
}

void SDL_JoystickUpdate(void) {}

int SDL_JoystickEventState(int state)
{
    (void)state;
    return -1;
}

const char *SDL_JoystickName(SDL_Joystick *joystick)
{
    (void)joystick;
    return NULL;
}

const char *SDL_JoystickNameForIndex(int device_index)
{
    (void)device_index;
    return NULL;
}

int SDL_JoystickNumAxes(SDL_Joystick *joystick)
{
    (void)joystick;
    return 0;
}

int SDL_JoystickNumButtons(SDL_Joystick *joystick)
{
    (void)joystick;
    return 0;
}

int SDL_JoystickNumHats(SDL_Joystick *joystick)
{
    (void)joystick;
    return 0;
}

int SDL_JoystickNumBalls(SDL_Joystick *joystick)
{
    (void)joystick;
    return 0;
}

Sint16 SDL_JoystickGetAxis(SDL_Joystick *joystick, int axis)
{
    (void)joystick;
    (void)axis;
    return 0;
}

Uint8 SDL_JoystickGetButton(SDL_Joystick *joystick, int button)
{
    (void)joystick;
    (void)button;
    return 0;
}

Uint8 SDL_JoystickGetHat(SDL_Joystick *joystick, int hat)
{
    (void)joystick;
    (void)hat;
    return 0;
}

int SDL_JoystickGetBall(SDL_Joystick *joystick, int ball, int *dx, int *dy)
{
    (void)joystick;
    (void)ball;
    if (dx) {
        *dx = 0;
    }
    if (dy) {
        *dy = 0;
    }
    return -1;
}

SDL_bool SDL_JoystickGetAttached(SDL_Joystick *joystick)
{
    (void)joystick;
    return SDL_FALSE;
}

SDL_JoystickID SDL_JoystickInstanceID(SDL_Joystick *joystick)
{
    (void)joystick;
    return -1;
}
