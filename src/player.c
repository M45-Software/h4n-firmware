/* SPDX-License-Identifier: MIT */
#include "recorder.h"

void browser_previous(void)
{
    if (cursor == 0)
        cursor = count;
    cursor = cursor - 1;
}

void browser_next(void)
{
    cursor = cursor + 1;
    if (cursor == count)
        cursor = 0;
}
