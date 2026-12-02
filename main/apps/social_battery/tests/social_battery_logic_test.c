#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "../social_battery_logic.h"

int main(void)
{
    assert(social_battery_clamp(-1) == 0);
    assert(social_battery_clamp(101) == 100);
    assert(social_battery_snap(4) == 0);
    assert(social_battery_snap(5) == 10);
    assert(social_battery_snap(96) == 100);

    assert(social_battery_color(0) == 0xe33b30);
    assert(social_battery_color(50) == 0xf5a623);
    assert(social_battery_color(100) == 0x2ecc71);
    assert(social_battery_color(25) != social_battery_color(75));

    assert(strcmp(social_battery_label(0), "DO NOT DISTURB") == 0);
    assert(strcmp(social_battery_label(20), "RUNNING ON EMPTY") == 0);
    assert(strcmp(social_battery_label(40), "LOW BANDWIDTH") == 0);
    assert(strcmp(social_battery_label(60), "SELECTIVE SOCIAL") == 0);
    assert(strcmp(social_battery_label(80), "OPEN TO CHAT") == 0);
    assert(strcmp(social_battery_label(90), "FEELING SOCIAL") == 0);
    assert(strcmp(social_battery_label(100), "FULLY CHARGED") == 0);

    assert(social_battery_position(-10, 10, 290) == 10);
    assert(social_battery_position(50, 10, 290) == 150);
    assert(social_battery_position(110, 10, 290) == 290);
    assert(social_battery_position(50, 10, 5) == 10);
    return 0;
}
