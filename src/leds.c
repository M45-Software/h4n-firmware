/* SPDX-License-Identifier: MIT */
#include "hal.h"

/* Stock panel command 04 03 carries two physical banks and the logical
 * flags. IN1 and IN2 are reversed in the second bank. The recorder drives
 * REC in sync with the display, so clear the panel's own blink mask. */
Word lights(Word mode_led, Word flags)
{
    Word p[5];
    p[0] = 4;
    p[1] = 3;
    p[2] = mode_led | (flags & LED_MIC);
    p[3] = ((flags & LED_IN1) ? 2 : 0) | ((flags & LED_IN2) ? 1 : 0) | ((flags & LED_REC) ? 4 : 0);
    p[4] = flags;
    if (!panel_led_packet(p))
        return 0;
    p[1] = 4;
    p[2] = p[3] = p[4] = 0;
    return panel_led_packet(p);
}
