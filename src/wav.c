/* SPDX-License-Identifier: MIT */
#include "system.h"

/* One field at a time. The active profile stays unchanged while turning. */
Action wav_keys(Action key)
{
    Word last = choice_four ? QUALITY_TRACKS : QUALITY_FILE;
    if (key == MENU_RETURN_HOME)
        return MENU_RETURN_HOME;
    if (key == MENU_ACTIVATE || key == MENU_GO_BACK) {
        if (focus >= EDIT_RATE) {
            focus -= EDIT_RATE;
            return SAVE_FORMAT;
        }
        if (key == MENU_GO_BACK)
            return CLOSE_FORMATS;
        focus += EDIT_RATE;
        return WAV_REDRAW;
    }
    if (key == MENU_UP || key == MENU_DOWN) {
        if (focus == EDIT_TRACKS) {
            choice_four ^= 1;
            if (choice_four)
                choice_wv = 0;
        } else if (focus == EDIT_FILE) {
            if (key == MENU_DOWN && choice_wv < WV_LOSSY)
                choice_wv = WV_LOSSY;
            else if (key == MENU_UP && choice_wv > STANDARD_PCM)
                choice_wv = STANDARD_PCM;
            else
                return MENU_POLL;
        } else if (focus == EDIT_DEPTH)
            choice ^= 1;
        else if (focus == EDIT_RATE) {
            /* Two profiles per rate, with bit zero selecting 24-bit. */
            if (key == MENU_UP && choice >= 2)
                choice -= 2;
            else if (key == MENU_DOWN && choice < 4)
                choice += 2;
            else
                return MENU_POLL;
        } else {
            if (key == MENU_UP)
                focus = focus == QUALITY_RATE ? last : focus - 1;
            else
                focus = focus == last ? QUALITY_RATE : focus + 1;
            if (choice_wv == WV_LOSSY && focus == QUALITY_DEPTH)
                focus = key == MENU_UP ? QUALITY_RATE : QUALITY_TRACKS;
        }
        return WAV_REDRAW;
    }
    return key == PRESS_QUALITY ? CLOSE_FORMATS : MENU_POLL;
}
