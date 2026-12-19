/* SPDX-License-Identifier: MIT */
#ifndef VOICE_WHEEL_H
#define VOICE_WHEEL_H
#include <string.h>

/* Manual groups are independent of the model's symbol order. */
#define WHEEL_LETTERS " ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define WHEEL_NUMBERS "0123456789-"

#define WHEEL_ALL WHEEL_LETTERS WHEEL_NUMBERS

/* Rank suggestions first, then fill from the full wheel. For "oh", keep
 * the recognized O and insert 0 immediately after it, even on a revisit.
 * A direct jump restores plain character order until this edit ends. */
static unsigned wheel_order(char *order, const char *group, const char *ranked,
                            unsigned count, int suggest_zero)
{
    unsigned i = 0, n = 0;
    order[0] = 0;
    while (i < count || *group) {
        char c = i < count ? ranked[i++] : *group++;
        if (strchr(order, c))
            continue;
        order[n++] = c;
        if (suggest_zero && c == 'O')
            order[n++] = '0';
        order[n] = 0;
    }
    return n;
}
#endif
