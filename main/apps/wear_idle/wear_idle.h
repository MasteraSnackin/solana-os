#pragma once

// Device-side idle sleep for wearable apps: dim backlight + LED brightness
// cap after N seconds without input; wake on the next key.

#include <stdbool.h>
#include <stdint.h>

#include "wear_idle_logic.h"

// Start / stop idle tracking for the current app. leave() restores backlight.
void wear_idle_enter(void);
void wear_idle_leave(void);

// Call at the top of on_key (before app bindings). Returns true when the key
// only woke the display — do not also change page / level / exit.
bool wear_idle_on_key(void);

// Call from on_tick. Returns true when newly asleep (repaint LEDs / status).
bool wear_idle_on_tick(void);

bool wear_idle_asleep(void);

// Effective WS2812 channel ceiling (OS_LED_MAX awake, WEAR_IDLE_LED_CAP asleep).
int wear_idle_led_max(void);

// Scale a channel already limited to OS_LED_MAX.
uint8_t wear_idle_scale_led(uint8_t value);

int wear_idle_timeout_s(void);
void wear_idle_set_timeout_s(int seconds);  // clamps, saves NVS, resets timer
