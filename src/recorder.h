/* SPDX-License-Identifier: MIT */
#ifndef H4N_RECORDER_H
#define H4N_RECORDER_H

#include "types.h"
enum { STANDARD_PCM, WV_LOSSLESS, WV_LOSSY };
extern volatile Word backlight, checksums, debug_info, four_track, wavpack;
extern volatile Word auto_cleanup, keep_pitch, battery_saver, link_inputs, clip_leds, force_split_4gb;
enum { CLIP_OFF, CLIP_CHANNEL, CLIP_ALL, CLIP_COUNT };
enum { JACK_AUTO, JACK_XLR, JACK_PHONE, JACK_COUNT };
extern volatile Word jack_type[2];
enum { LIGHT_OFF, LIGHT_ON, LIGHT_30S, LIGHT_1M, LIGHT_5M, LIGHT_15M, LIGHT_COUNT };
enum { ALERT_DEFAULT = 2, ALERT_MAX = 15 };
enum { CONTRAST_DEFAULT = 5, CONTRAST_MAX = 8 };
extern Word alert_minutes, contrast;
extern volatile Word focus, choice, choice_four, choice_wv;
enum {
    QUALITY_RATE, QUALITY_DEPTH, QUALITY_TRACKS, QUALITY_FILE,
    EDIT_RATE, EDIT_DEPTH, EDIT_TRACKS, EDIT_FILE
};
extern volatile Word browser, cursor, count, absent, mounted, unsupported;
extern volatile Word volume, output_on;

enum {
    MENU = 2,
    CLICK = 64,
    STOP = 16,
    REC = 1,
    UP = 128,
    DOWN = 64,
    PLAY = 1,
    PREV = 32,
    NEXT = 64,
    SEEK_BACK = 2,
    SEEK_FORWARD = 4,
    MIC_KEY = 2,
    LEFT_KEY = 4,
    RIGHT_KEY = 8,
    PAIR_KEYS = LEFT_KEY | RIGHT_KEY,
    INPUT_KEYS = MIC_KEY | PAIR_KEYS,
    FOLDER_KEY = 2,
    FILE_KEY = 4,
    SPEED_KEY = 8,
    WAV_KEY = 16,
    TRACK_KEYS = FOLDER_KEY | FILE_KEY | SPEED_KEY | WAV_KEY,
    GAIN_PLUS = 4,
    GAIN_MINUS = 8,
    VOL_PLUS = 16,
    VOL_MINUS = 32
};

typedef enum {
    IDLE_STOP,
    INPUT_ONE,
    INPUT_TWO,
    TOGGLE_LINK,
    OPEN_FOLDERS,
    OPEN_PLAYER,
    OPEN_RECORDER_MENU,
    BEGIN_TAKE,
    BEGIN_PLAYBACK,
    OPEN_FORMATS,
    MIC_INPUT,
    TOGGLE_DEBUG,
    STOP_CAPTURE,
    PRESS_REC,
    PRESS_PLAY,
    PRESS_FOLDER,
    PRESS_FILE,
    PRESS_SPEED,
    PRESS_QUALITY,
    LOWER_VOLUME,
    RAISE_VOLUME,
    LOWER_GAIN,
    RAISE_GAIN,
    MENU_RETURN_HOME,
    MENU_POLL,
    MENU_GO_BACK,
    MENU_ACTIVATE,
    MENU_UP,
    MENU_DOWN,
    OPEN_SETTINGS,
    OPEN_INPUTS,
    OPEN_JACK_TYPES,
    OPEN_RECORD_PLAY,
    OPEN_DISPLAY,
    OPEN_PLUG,
    OPEN_PHANTOM,
    OPEN_HELP,
    REDRAW_MENU,
    SD_INFO,
    OPEN_VERIFY,
    EDIT_ALERT,
    EDIT_LIGHT,
    EDIT_CONTRAST,
    EDIT_CLIP,
    EDIT_JACK,
    SAVE_TOGGLE,
    MENU_MOVED,
    CLOSE_FORMATS,
    SAVE_FORMAT,
    WAV_REDRAW,
    SCRUB_BACK,
    SCRUB_FORWARD,
    TOGGLE_PLAY,
    PLAYER_SKIP_PREV,
    PLAYER_SKIP_NEXT,
    REVIEW_SPEED,
    SD_BACK,
    SD_SHOW_REVIEW,
    SD_SHOW_CONFIRM,
    SD_TEST,
    SD_REVALIDATE,
    SHOW_STAMINA_LIMIT
} Action;

Action control_action(void);
enum { MAIN_MENU, SETTINGS_MENU, HELP_MENU, INPUTS_MENU, JACK_TYPES_MENU, RECORD_PLAY_MENU, DISPLAY_MENU };
typedef struct {
    const char *label;
    Action action;
    volatile Word *setting;
} MenuItem;
typedef struct {
    /* edit_value is one-based. Zero means browsing. */
    Word screen, index, root_index, group_index, input_index, length, edit_value;
    const char *title;
    const MenuItem *items;
} Navigation;
extern Navigation nav;
/* Menu rows and page titles share a single copy on the DSP. */
extern const char title_rear[];
extern const char title_phantom[];
extern const char title_settings[], title_card[], title_verify[];
extern const char title_folder[], title_help[], title_quality[];
void menu_root(void);
Action finish_setting_edit(void);
Action menu_back(void);
Action menu_open(void);
Action menu_previous(void);
Action menu_next(void);
Action wav_keys(Action key);
void browser_previous(void);
void browser_next(void);
Action sd_keys(Action key);
#endif
