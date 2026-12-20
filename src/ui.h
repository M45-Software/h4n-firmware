/* SPDX-License-Identifier: MIT */
#ifndef UI_H
#define UI_H
#include "audio.h"
#include "entry.h"
#define FOLDER_FIRST 2
enum {
    HOME,
    MENU_PAGE,
    WAV_PAGE,
    SD_PAGE,
    REVIEW_PAGE,
    CONFIRM_PAGE,
    FILES_PAGE,
    DETAILS_PAGE,
    DELETE_PAGE,
    FOLDER_PAGE,
    VERIFY_PAGE,
    SUMMARY_PAGE,
    RESULT_PAGE,
    BUSY_PAGE,
    VOICE_PAGE,
    PHANTOM_PAGE,
    PHANTOM_CONFIRM,
    PLUG_CONFIRM,
    PHANTOM_WAIT,
    PAGE_COUNT
};
extern Word page, debug_page, shutdown_count, buffer_percent, checking, mount_pending, mount_attempts;
enum { MOUNT_SETTLING = 1, MOUNT_READING };
enum { LEVEL_NONE, LEVEL_GAIN, LEVEL_VOLUME, LEVEL_INPUT_ERROR, LEVEL_STOP_FIRST,
       LEVEL_PLAY_FIRST, LEVEL_FIXED_SPEED };
enum { PANEL_HEALTHY, PANEL_KEYS_MISSING, PANEL_GPIO_MISSING };
enum { WAIT_PAINT, WAIT_FLUSH, WAIT_RELEASE, SAVE_READY };
enum { FLASH_LIGHT = 2, LIGHT_UNKNOWN, LIGHT_DEFAULT };
enum { LEVEL_KEYS = GAIN_PLUS | GAIN_MINUS | VOL_PLUS | VOL_MINUS };
extern Word level_overlay, shutdown_ready;
extern Word lcd_frame[8][128], screen_light;
enum { DISMISS_DIALOG = 1, RETRY_CARD = 2 };
/* Keep the draft in the editor while a name or microphone error is up.
 * Live speech hints must never block input or the audio queue. */
static inline Word editor_dialog(void)
{
    return page == VOICE_PAGE && voice.notice && !voice.listening &&
           !voice.finishing && !voice.accepted && !voice.draft;
}
extern Word panel_warning, panel_phase, redraw, acknowledged;
enum { SWITCH_HIDDEN, SWITCH_PENDING, SWITCH_VISIBLE };
extern Word controls_locked, unlock_hint, last_detect, stamina_hint;
Word panel_sample(Word armed);
void panel_transition(void);
Word panel_present(void);
extern Word clip_light, record_led, progress_number;
typedef struct {
    Word current, passed, failed, missing;
} VerifyBatch;
extern VerifyBatch batch;
typedef struct { Word tenths, slowest; } CardRate;
extern CardRate card_rate[2]; /* write, read */
extern const char speed_test[];
Word benchmark(void);
/* Last 32 KiB of slot 1, beyond the first verification DMA buffer. */
static inline Word *verify_results(void) { return slot(1) + 16384; }
#define H4N_NOTICE(name, text) extern const char name[];
#include "notices.h"
#undef H4N_NOTICE
extern const char *message;
extern const char formatting[], saving_wav[], loading_wav[], verifying_wav[];
enum { PLUG_OFF, PLUG_ON, PLUG_UNKNOWN };
extern Word ext_mic, plug_power, plug_problem;
void plug_off(void);
void plug_on(void);
extern Word phantom, phantom_choice;
enum { PH_OK, PH_ADC, PH_BUS };
extern Word phantom_problem;
/* Bits 0/1 identify the unbalanced inputs after debounce. */
extern Word jack_mask; /* ADC_INVALID if the detector state is unknown. */
Word jack_routes(void);
void apply_jacks(void);
void phantom_reset(void);
void phantom_watch(void);
void phantom_begin(void);
Word phantom_ready(void);
void phantom_off(void);
void paint(void);
void refresh(void);
Word flush_pages(void);
#endif
