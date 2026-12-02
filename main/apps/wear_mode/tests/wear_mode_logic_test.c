#include <assert.h>
#include <stdio.h>

#include "../wear_mode_logic.h"

int main(void)
{
    assert(wear_clamp_interval_s(0) == WEAR_INTERVAL_MIN_S);
    assert(wear_clamp_interval_s(100) == WEAR_INTERVAL_MAX_S);
    assert(wear_clamp_interval_s(8) == 8);

    assert(wear_ticks_for_interval(8, 100) == 80);
    assert(wear_ticks_for_interval(3, 100) == 30);
    assert(wear_ticks_for_interval(1, 100) ==
           wear_ticks_for_interval(WEAR_INTERVAL_MIN_S, 100));

    assert(wear_next_page(WEAR_PAGE_NAMEPLATE) == WEAR_PAGE_SOCIAL);
    assert(wear_next_page(WEAR_PAGE_SOCIAL) == WEAR_PAGE_NAMEPLATE);
    assert(wear_prev_page(WEAR_PAGE_NAMEPLATE) == WEAR_PAGE_SOCIAL);
    assert(wear_prev_page(WEAR_PAGE_SOCIAL) == WEAR_PAGE_NAMEPLATE);

    int elapsed = 0;
    assert(!wear_timer_tick(&elapsed, 3, true));
    assert(elapsed == 0);

    assert(!wear_timer_tick(&elapsed, 3, false));
    assert(elapsed == 1);
    assert(!wear_timer_tick(&elapsed, 3, false));
    assert(elapsed == 2);
    assert(wear_timer_tick(&elapsed, 3, false));
    assert(elapsed == 0);

    puts("wear mode logic: ok");
    return 0;
}
