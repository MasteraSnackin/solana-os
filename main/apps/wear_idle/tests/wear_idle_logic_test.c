#include <assert.h>
#include <stdio.h>

#include "../wear_idle_logic.h"

int main(void)
{
    assert(wear_idle_clamp_timeout_s(0) == WEAR_IDLE_TIMEOUT_MIN_S);
    assert(wear_idle_clamp_timeout_s(9999) == WEAR_IDLE_TIMEOUT_MAX_S);
    assert(wear_idle_clamp_timeout_s(30) == 30);

    assert(wear_idle_ticks_for_timeout(30, 100) == 300);
    assert(wear_idle_ticks_for_timeout(10, 100) == 100);
    assert(wear_idle_ticks_for_timeout(1, 100) ==
           wear_idle_ticks_for_timeout(WEAR_IDLE_TIMEOUT_MIN_S, 100));

    assert(wear_idle_led_ceiling(false, 24) == 24);
    assert(wear_idle_led_ceiling(true, 24) == WEAR_IDLE_LED_CAP);
    assert(wear_idle_led_ceiling(true, 2) == 2);

    assert(wear_idle_scale_channel(24, false, 24) == 24);
    assert(wear_idle_scale_channel(24, true, 24) == WEAR_IDLE_LED_CAP);
    assert(wear_idle_scale_channel(12, true, 24) == WEAR_IDLE_LED_CAP / 2);

    wear_idle_state_t st;
    wear_idle_state_reset(&st, 3, true);
    assert(!st.asleep);
    assert(!wear_idle_state_tick(&st));
    assert(st.idle_ticks == 1);
    assert(!wear_idle_state_tick(&st));
    assert(wear_idle_state_tick(&st));
    assert(st.asleep);
    assert(!wear_idle_state_tick(&st));  // already asleep

    assert(wear_idle_state_input(&st));  // wake
    assert(!st.asleep);
    assert(st.idle_ticks == 0);
    assert(!wear_idle_state_input(&st));  // already awake

    wear_idle_state_reset(&st, 5, false);
    assert(!wear_idle_state_tick(&st));  // disabled
    assert(!st.asleep);

    puts("wear idle logic: ok");
    return 0;
}
