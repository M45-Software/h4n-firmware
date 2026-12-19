/* SPDX-License-Identifier: MIT */
#include "ui.h"
#include "panel_input.h"

/* One action per report, shared by every page. The panel owns physical
 * edges, chords, repeats and interlocks. Pages only execute the action. */
static Action home_action(void)
{
    Word inputs = buttons.input_a;
    if (mode == LISTEN || mode == PAUSED) {
        if (absent || (buttons.transport & STOP))
            return MENU_RETURN_HOME;
        if (buttons.keys & MENU)
            return MENU_GO_BACK;
        if (buttons.play & PLAY)
            return TOGGLE_PLAY;
        if ((buttons.input_b & SPEED_KEY) && active_wv != WV_LOSSY)
            return REVIEW_SPEED;
        if (buttons.play & PREV)
            return PLAYER_SKIP_PREV;
        if (buttons.play & NEXT)
            return PLAYER_SKIP_NEXT;
        if (buttons.play & SEEK_BACK)
            return SCRUB_BACK;
        if (buttons.play & SEEK_FORWARD)
            return SCRUB_FORWARD;
        return MENU_POLL;
    }
    if (buttons.transport & STOP)
        return mode == CAPTURE ? STOP_CAPTURE : IDLE_STOP;
    if (debug_info && buttons.chord)
        return TOGGLE_DEBUG;
    if (mode == CAPTURE) {
        if (four_track && inputs)
            return inputs & MIC_KEY ? MIC_INPUT : PAIR_INPUT;
        return MENU_POLL;
    }
    if ((inputs & PAIR_KEYS) == PAIR_KEYS)
        return PAIR_INPUT;
    if (buttons.input_b & FOLDER_KEY)
        return OPEN_FOLDERS;
    if (buttons.input_b & FILE_KEY)
        return OPEN_PLAYER;
    if (buttons.keys & MENU)
        return OPEN_RECORDER_MENU;
    if (buttons.transport & REC)
        return BEGIN_TAKE;
    if (buttons.play & PLAY)
        return BEGIN_PLAYBACK;
    if (buttons.input_b & WAV_KEY)
        return OPEN_FORMATS;
    if (inputs & MIC_KEY)
        return MIC_INPUT;
    if (inputs & LEFT_KEY)
        return LEFT_INPUT;
    if (inputs & RIGHT_KEY)
        return RIGHT_INPUT;
    return MENU_POLL;
}

Action control_action(void)
{
    if (page == HOME) {
        Action a = home_action();
        if (a != MENU_POLL)
            return a;
    } else {
        if (buttons.transport & STOP)
            return MENU_RETURN_HOME;
        if (buttons.keys & MENU)
            return MENU_GO_BACK;
        if (buttons.transport & REC)
            return PRESS_REC;
        if (buttons.play & PLAY)
            return PRESS_PLAY;
        if (buttons.input_b & FOLDER_KEY)
            return PRESS_FOLDER;
        if (buttons.input_b & FILE_KEY)
            return PRESS_FILE;
        if (buttons.input_b & SPEED_KEY)
            return PRESS_SPEED;
        if (buttons.input_b & WAV_KEY)
            return PRESS_QUALITY;
        if (page == FILES_PAGE || page == VERIFY_PAGE || page == FOLDER_PAGE) {
            if (buttons.play & PREV)
                return MENU_UP;
            if (buttons.play & NEXT)
                return MENU_DOWN;
        }
    }
    if (buttons.keys & CLICK)
        return MENU_ACTIVATE;
    if (buttons.transport & UP)
        return MENU_UP;
    if (buttons.transport & DOWN)
        return MENU_DOWN;
    if (buttons.keys & VOL_MINUS)
        return LOWER_VOLUME;
    if (buttons.keys & VOL_PLUS)
        return RAISE_VOLUME;
    if (buttons.keys & GAIN_MINUS)
        return LOWER_GAIN;
    if (buttons.keys & GAIN_PLUS)
        return RAISE_GAIN;
    return MENU_POLL;
}
