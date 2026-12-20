/* SPDX-License-Identifier: MIT */
#include "ui.h"

/* Only a fresh REC edge can advance either destructive prompt.
 * MENU cancels the entire operation from either prompt. */
Action sd_keys(Action key)
{
    if (!mounted && !unsupported)
        return MENU_RETURN_HOME;
    if (key == MENU_GO_BACK)
        return SD_BACK;
    if (page == SD_PAGE) {
        if (mounted && (key == MENU_UP || key == MENU_DOWN)) {
            cursor = key == MENU_DOWN;
            return REDRAW_MENU;
        }
        if (key == MENU_ACTIVATE)
            return mounted && !cursor ? SD_TEST : SD_SHOW_REVIEW;
        return MENU_POLL;
    }
    if (page == REVIEW_PAGE && (key == MENU_UP || key == MENU_DOWN)) {
        cursor = key == MENU_DOWN;
        return REDRAW_MENU;
    }
    if (key == PRESS_REC) {
        if (page == REVIEW_PAGE)
            return SD_SHOW_CONFIRM;
        if (page == CONFIRM_PAGE)
            return SD_REVALIDATE;
    }
    return MENU_POLL;
}
