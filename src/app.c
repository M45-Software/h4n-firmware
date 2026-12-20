/* SPDX-License-Identifier: MIT */
#include "exfat.h"
#include "ui.h"
#include "preferences.h"
Word page, debug_page, shutdown_count, buffer_percent, checking;
#define H4N_NOTICE(name, text) const char name[] = text;
#include "notices.h"
#undef H4N_NOTICE
const char *message;
const char formatting[] = "Erasing card";
const char saving_wav[] = "Saving";
const char loading_wav[] = "Loading";
const char verifying_wav[] = "Verifying take";
Word mount_pending, mount_attempts, level_overlay;
static Word level_time, result_time, settings_warning;
Word shutdown_ready; /* Bounded final LCD batches before releasing GPIO7. */
static Word last_poll, last_paint, last_buffer, last_led, settle, armed, hold_start;
static Word progress_time, progress_poll, from_settings;
Word progress_percent, progress_number;
static Word number_time, chase_time, chase_led;
enum { CHASE_MS = 160, PROGRESS_NUMBER_MS = 500, STAMINA_PULSE_MS = 48, STAMINA_PERIOD_MS = 2000 };
VerifyBatch batch;
static Word folder_from_menu, scan_warned;
static U32 progress_total, progress_remainder;
Word record_led;
static Word spins, loading, boot_polls;
static Word sent_mode, sent_flags, led_failed, led_attempt, pulse_start;
/* Three input timers and one shared All timer. A clip during cooldown
 * is consumed, never queued. Keep deadlines across meter clears. */
enum { ALL_INPUTS = LED_MIC | LED_IN1 | LED_IN2, ALL_MODES = LED_STEREO | LED_4CH | LED_MTR,
       CLIP_PHASE_MS = 96, CLIP_INTERVAL_MS = 2000 };
Word clip_light;
static Word clip_active, clip_burst, clip_start[SOURCE_COUNT + 1];
static Word clip_lamps(Word four, Word inputs)
{
    Word events = input_clip_events, flash = 0, now = ticks, i;
    const Word all = LED_MIC << SOURCE_COUNT;
    input_clip_events = 0;
    clip_light = LIGHT_DEFAULT;
    if (!clip_leds || (mode != MONITOR && mode != CAPTURE) || shutdown_ready) {
        clip_burst = 0;
        events = 0;
    }
    if (events || clip_active) {
        /* External channels come first in 4CH. Linked gains still have
         * independent clip detectors. Both mic channels share one lamp. */
        Word mic = four ? events & 12 : source == SOURCE_MIC && events;
        Word jacks = four || source != SOURCE_MIC ? events & 3 : 0;
        Word requested = (mic ? LED_MIC : 0) | (jacks & 1 ? LED_IN1 : 0) |
                         (jacks & 2 ? LED_IN2 : 0);
        if (clip_leds == CLIP_ALL) {
            clip_burst &= all;
            requested = events ? all : 0;
        } else
            clip_burst &= inputs;
        for (i = 0; i <= SOURCE_COUNT; ++i) {
            Word bit = LED_MIC << i;
            Word age = (Word)(now - clip_start[i]);
            Word on;
            if (age >= CLIP_INTERVAL_MS)
                clip_active &= ~bit;
            if ((requested & bit) && !(clip_active & bit)) {
                clip_start[i] = now;
                clip_active |= bit;
                clip_burst |= bit;
                age = 0;
            }
            if (age >= 6 * CLIP_PHASE_MS)
                clip_burst &= ~bit;
            if (!(clip_burst & bit))
                continue;
            on = age < CLIP_PHASE_MS || (age >= 2 * CLIP_PHASE_MS && age < 3 * CLIP_PHASE_MS) ||
                 (age >= 4 * CLIP_PHASE_MS && age < 5 * CLIP_PHASE_MS);
            if (bit == all)
                clip_light = on;
            else if (on)
                flash |= bit;
        }
    }
    return flash;
}
static void update_leds(void)
{
    Word four = four_meters();
    Word mode_led = four ? LED_4CH : LED_STEREO;
    Word chase = page == BUSY_PAGE || mount_pending;
#ifdef WITH_SPEECH
    Word processing = page == VOICE_PAGE && !shutdown_ready && voice_processing();
#endif
    Word flash;
    Word flags = source == SOURCE_MIC ? LED_MIC : LED_IN1 | LED_IN2;
    if (four)
        flags = ALL_INPUTS;
    flash = clip_lamps(four, flags);
#ifdef WITH_SPEECH
    chase |= processing;
    if (page == VOICE_PAGE && voice.listening && !voice.draft && !shutdown_ready)
        flags |= LED_REC;
#endif
    if (mode == CAPTURE && record_led)
        flags |= LED_REC;
    /* Overlay only the mode bank. On exit use the current meter layout,
     * which may have changed while loading a take. */
    if (chase) {
        if (!chase_led || TICKS(chase_time) >= CHASE_MS) {
            chase_led = chase_led == LED_STEREO ? LED_4CH : chase_led == LED_4CH ? LED_MTR : LED_STEREO;
            chase_time = ticks;
        }
        mode_led = chase_led;
    } else
        chase_led = 0;
#ifdef WITH_SPEECH
    /* Reuse the mode LED cadence for the dots, without a second timer. */
    if (processing) {
        Word dots = chase_led == LED_STEREO ? 1 : chase_led == LED_4CH ? 2 : 3;
        if (voice.dots != dots) {
            voice.dots = dots;
            redraw = 1;
        }
    } else
        voice.dots = 0;
#endif
    /* The LCD icon keeps its half-second blink in both modes. */
    if (stamina) {
        mode_led = 0;
        if (mode == CAPTURE && TICKS(pulse_start) >= STAMINA_PERIOD_MS)
            pulse_start = ticks;
        flags = mode == CAPTURE && TICKS(pulse_start) < STAMINA_PULSE_MS ? LED_REC : 0;
    }
    /* Normally lit inputs blink dark. STAMINA inputs blink bright. */
    if (clip_light != LIGHT_DEFAULT) {
        flags = (flags & LED_REC) | (clip_light ? ALL_INPUTS : 0);
        mode_led = clip_light ? ALL_MODES : 0;
    } else
        flags ^= flash;
    /* A failed second packet may have left a partial update. Retry the
     * latest state, even if it matches the last fully successful pair. */
    if (led_failed ? TICKS(led_attempt) < 250 : (sent_mode == mode_led && sent_flags == flags))
        return;
    led_failed = !lights(mode_led, flags);
    led_attempt = ticks;
    sent_mode = mode_led;
    sent_flags = flags;
}
static void show(Word next)
{
    panel_transition();
    level_overlay = LEVEL_NONE;
    if (page == VOICE_PAGE && next != VOICE_PAGE)
        voice_close(1);
    page = next;
    debug_page = 0;
}
static void result(const char *s)
{
    message = s;
    result_time = ticks;
    show(RESULT_PAGE);
}
/* An empty slot is a normal monitoring state. Only report errors
 * after an inserted card has finished mounting. */
static void card_problem(void)
{
    if (absent)
        show(HOME);
    else if (!mount_pending)
        result(unsupported ? NOTICE_UNSUPPORTED_FORMAT : NOTICE_CANNOT_OPEN_SD);
}
static Word takes_available(void)
{
    if (!mounted)
        card_problem();
    else if (!count)
        result(NOTICE_NO_TAKES);
    else
        return 1;
    return 0;
}
static void report(Word err)
{
    switch (err) {
    case NO_SPACE:
        result(NOTICE_CARD_FULL);
        break;
    case LIMIT:
        result(NOTICE_WAV_SAVED_AT_LIMIT);
        break;
    case STAMINA_LIMIT:
        result(NOTICE_STAMINA);
        break;
    case BAD_WAV:
        result(NOTICE_INVALID_WAV);
        break;
    case NO_CRC:
        result(NOTICE_NO_CHECKSUM);
        break;
    case CRC_FAIL:
        result(NOTICE_CRC_MISMATCH);
        break;
    case TX_STALL:
        result(NOTICE_PLAY_TX_STALL);
        break;
    case TX_UNDERRUN:
        result(NOTICE_PLAY_UNDERRUN);
        break;
    case MEMORY_FAIL:
        result(NOTICE_SDRAM_ERROR);
        break;
    case OUTPUT_FAIL:
        result(NOTICE_CODEC_ERROR);
        break;
    case REPORT_FAIL:
        result(NOTICE_WAV_SAVED_LOG_ERROR);
        break;
    case CANCELLED:
        cancelled = 0;
        show(HOME);
        break;
    case RX_FAIL:
        result(NOTICE_RX_DMA_ERROR);
        break;
    default:
        result(NOTICE_SD_ERROR);
        break;
    }
}
static void busy(const char *s)
{
    message = s;
    if (s == verifying_wav)
        verify_tenths = 0; /* First frame precedes the first read. */
    progress_percent = progress_number = 0;
    show(BUSY_PAGE);
    progress_poll = progress_time = number_time = ticks;
    update_leds();
    panel_present();
}
void progress_begin(U32 total)
{
    progress_total = total;
    progress_remainder = progress_percent = progress_number = 0;
}
void progress_advance(Word units)
{
    /* Only multiply a burst by 100. A whole split take can overflow U32.
     * Reserve 100% for a successful checksum or remount. */
    progress_remainder += (U32)units * 100;
    while (progress_percent < 99 && progress_remainder >= progress_total) {
        progress_remainder -= progress_total;
        ++progress_percent;
    }
    progress();
}
void progress(void)
{
    service_audio();
    if (phantom || plug_power)
        phantom_watch();
    /* A free-space recount runs synchronously before Home is available.
     * Use the same paced button reads and LCD bursts as other long jobs. */
    if (page != BUSY_PAGE && !mount_pending)
        return;
    if (TICKS(progress_poll) < RATE_POLL_MS)
        return;
    progress_poll = ticks;
    Word status = panel_sample(armed);
    Action key = control_action();
    if ((status == PANEL_OK && absent) ||
        (status != PANEL_MISSED && (checking || loading) &&
         (key == MENU_RETURN_HOME || key == MENU_GO_BACK)))
        cancelled = 1;
    update_leds();
    /* Let the fill move smoothly while the digits stay readable. */
    if (TICKS(progress_time) >= 100) {
        progress_time = ticks;
        if (TICKS(number_time) >= PROGRESS_NUMBER_MS) {
            number_time = ticks;
            progress_number = progress_percent;
        }
        redraw = 1;
    }
    panel_present();
}
static void finish_capture(void)
{
    Word err;
    /* Require a fresh switch release after Stop, including a failed save. */
    armed = shutdown_count = 0;
    halt_capture();
    busy(saving_wav);
    err = end_take();
    fault = 0;
    if (err)
        report(err);
    else
        result(gaps ? NOTICE_WAV_SAVED_WITH_GAP : NOTICE_WAV_SAVED);
    monitor();
}
static void finish_player(void)
{
    Word err = fault;
    end_playback();
    fault = 0;
    monitor();
    if (err)
        report(err);
    else
        show(browser ? FILES_PAGE : HOME);
}
static void open_files(void)
{
    checking = 0;
    browser = 1;
    if (!takes_available())
        return;
    cursor = 0;
    show(FILES_PAGE);
}
static void open_folders(Word from_menu)
{
    if (!mounted) {
        card_problem();
        return;
    }
    folder_from_menu = from_menu;
    cursor = disk.folder + FOLDER_FIRST;
    show(FOLDER_PAGE);
}
static void verify_selection(void)
{
    Word err = GOOD, id;
    batch.passed = batch.missing = batch.failed = batch.current = 0;
    checking = 1;
    busy(verifying_wav);
    if (cursor)
        err = verify(take_at(count - cursor));
    else {
        for (batch.current = 1; batch.current <= count; ++batch.current) {
            id = take_at(count - batch.current);
            progress_percent = progress_number = 0;
            err = verify(id);
            if (err == GOOD)
                ++batch.passed;
            else if (err == NO_CRC)
                ++batch.missing;
            else if (err == CRC_FAIL || err == BAD_WAV)
                ++batch.failed;
            else
                break; /* Cancellation, card failure or unavailable SDRAM. */
            verify_results()[id] = err;
            progress(); /* Even a take without a checksum can take time to scan. */
            if (cancelled) {
                err = CANCELLED;
                break;
            }
            err = GOOD;
        }
    }
    checking = 0;
    if (err)
        report(err);
    else if (cursor)
        result(NOTICE_CRC_MATCH);
    else {
        batch.current = count;
        show(SUMMARY_PAGE);
    }
}
static void list_input(Action key)
{
    Word folders = page == FOLDER_PAGE;
    Word last = folders ? LAST_FOLDER + FOLDER_FIRST : count;
    Word parent = folders && !folder_from_menu ? HOME : MENU_PAGE;
    if (key == MENU_GO_BACK || (folders && key == PRESS_FOLDER)) {
        show(parent);
    } else if (key == MENU_ACTIVATE) {
        if (!folders)
            verify_selection();
        else if (cursor < FOLDER_FIRST) {
            scan_release();
            voice_open(cursor == 0);
            show(VOICE_PAGE);
        }
        else if (cursor == disk.folder + FOLDER_FIRST)
            show(parent);
        else {
            busy(loading_wav);
            if (!select_folder(cursor - FOLDER_FIRST)) {
                result(NOTICE_CANNOT_OPEN_FOLDER);
                return;
            }
            elapsed = 0;
            show(parent);
            preferred_folder = disk.folder;
            preferences_request();
        }
    } else if (key == MENU_UP) {
        cursor = cursor ? cursor - 1 : last;
        redraw = 1;
    } else if (key == MENU_DOWN) {
        cursor = cursor == last ? 0 : cursor + 1;
        redraw = 1;
    }
}
static void start_player(Word id)
{
    Word err;
    busy(loading_wav);
    loading = 1;
    err = listen(id);
    loading = 0;
    if (err) {
        fault = err;
        finish_player();
    } else
        show(HOME);
}
static void file_input(Action key)
{
    if (key == MENU_GO_BACK || absent)
        show(HOME);
    else if (key == PRESS_PLAY)
        start_player(take_at(count - 1 - cursor));
    else if (key == MENU_ACTIVATE) {
        Word err;
        busy(loading_wav);
        err = describe_take(take_at(count - 1 - cursor));
        if (err)
            report(err);
        else
            show(DETAILS_PAGE);
    } else if (key == MENU_UP) {
        browser_previous();
        redraw = 1;
    } else if (key == MENU_DOWN) {
        browser_next();
        redraw = 1;
    }
}
static void details_input(Action key)
{
    if (key == MENU_GO_BACK)
        show(page == DELETE_PAGE ? DETAILS_PAGE : FILES_PAGE);
    else if (key == PRESS_REC) {
        if (page == DETAILS_PAGE)
            show(DELETE_PAGE);
        else {
            busy("Deleting");
            if (delete_take(details.id))
                result(NOTICE_DELETED);
            else
                result(NOTICE_DELETE_FAILED);
        }
    } else if (page == DETAILS_PAGE) {
        if (key == PRESS_PLAY)
            start_player(details.id);
        else if (key == MENU_ACTIVATE) {
            checking = 1;
            batch.current = 0;
            busy(verifying_wav);
            details.checksum = verify(details.id);
            checking = 0;
            if (details.checksum == GOOD || details.checksum == CRC_FAIL ||
                details.checksum == NO_CRC) {
                if (details.checksum == GOOD)
                    details.checksum = VERIFIED;
                show(DETAILS_PAGE);
            } else
                report(details.checksum);
        }
    }
}
static void player_input(Action a)
{
    static Word last_turn, resume;
    if (a == MENU_RETURN_HOME || a == MENU_GO_BACK) {
        if (a == MENU_RETURN_HOME)
            browser = 0;
        finish_player();
        return;
    }
    if (a == PLAYER_SKIP_PREV || a == PLAYER_SKIP_NEXT) {
        /* The browser is newest first. REW goes to the older take. */
        end_playback();
        if (a == PLAYER_SKIP_PREV)
            browser_next();
        else
            browser_previous();
        start_player(take_at(count - 1 - cursor));
        return;
    }
    if (a == REVIEW_SPEED) {
        play_speed = play_speed == HALF_SPEED ? NORMAL_SPEED : play_speed + 1;
        redraw = 1;
    }
    if (a == MENU_UP || a == MENU_DOWN || a == SCRUB_BACK || a == SCRUB_FORWARD) {
        Word delta = a == SCRUB_BACK || a == SCRUB_FORWARD ||
                     (scrubbing && TICKS(last_turn) < 100) ? 10 : 1;
        if (!scrubbing) {
            resume = mode == LISTEN;
            if (resume)
                pause_playback();
            scrub_time = elapsed;
            scrubbing = 1;
        }
        if (a == MENU_DOWN || a == SCRUB_FORWARD)
            scrub_time += delta;
        else
            scrub_time = scrub_time > delta ? scrub_time - delta : 0;
        last_turn = ticks;
        redraw = 1;
        return;
    }
    if (scrubbing) {
        Word err;
        if (TICKS(last_turn) < 300 && a != TOGGLE_PLAY && a != MENU_ACTIVATE)
            return;
        if (a == TOGGLE_PLAY)
            resume = 1;
        busy("Seeking");
        loading = 1;
        err = seek_playback(scrub_time);
        loading = 0;
        if (err) {
            fault = err;
            finish_player();
        } else {
            if (resume)
                pause_playback();
            show(HOME);
        }
        return;
    }
    if (a == TOGGLE_PLAY) {
        pause_playback();
        redraw = 1;
    }
}
static void open_format(Word settings_page)
{
    if (stamina) {
        result(NOTICE_STAMINA);
        return;
    }
    from_settings = settings_page;
    choice = profile;
    choice_four = four_track;
    choice_wv = wavpack;
    focus = QUALITY_RATE;
    show(WAV_PAGE);
}
static void format_input(Action key)
{
    Action a = wav_keys(key);
    if (a == MENU_POLL)
        return;
    redraw = 1;
    if (a == CLOSE_FORMATS || a == MENU_RETURN_HOME) {
        show(a == CLOSE_FORMATS && from_settings ? MENU_PAGE : HOME);
        if (focus < EDIT_RATE)
            return;
        focus -= EDIT_RATE;
    } else if (a != SAVE_FORMAT)
        return;
    if (focus == QUALITY_FILE) {
        if (wavpack != choice_wv) {
            wavpack = choice_wv;
            /* RX always supplies full samples. The clock stays unchanged. */
            audio_format = recording_profile();
            preferences_request();
        }
        return;
    }
    if (focus == QUALITY_TRACKS) {
        if (choice_four == four_track && choice_wv == wavpack)
            return;
        four_track = choice_four;
        wavpack = choice_wv;
        source = SOURCE_MIC;
    } else {
        if (choice == profile)
            return;
        profile = choice;
    }
    monitor();
    preferences_request();
}
static void show_level(Word kind)
{
    level_overlay = kind;
    level_time = ticks;
    redraw = 1;
}
/* Both jacks stay live. Only MIC <-> external changes the stereo route.
 * Linking starts at the quieter gain so neither input jumps up. */
static void select_input(Word next, Word toggle)
{
    Word before = source, left = gains[SOURCE_IN1], right = gains[SOURCE_IN2];
    Word configure = !four_track && ((before == SOURCE_MIC) != (next == SOURCE_MIC));
    Word restart = stamina && mode == MONITOR && configure;
    /* Never tear down an active RX ring or change analog power mid-take. */
    if (stamina && mode == CAPTURE && configure) {
        show_level(LEVEL_STOP_FIRST);
        return;
    }
    /* Bus waits call service_audio(). Quiesce the old route before
     * changing the shared source or touching the codec. */
    if (restart) {
        audio_stop();
        mode = SILENT;
    }
    source = next;
    if (toggle && !link_inputs && left != right) {
        gains[SOURCE_IN1] = gains[SOURCE_IN2] = left < right ? left : right;
        if (four_track || source)
            configure = 1;
    }
    if (configure && !set_input(1)) {
        source = before;
        gains[SOURCE_IN1] = left;
        gains[SOURCE_IN2] = right;
        if (restart)
            monitor();
        else
            set_input(1);
        show_level(LEVEL_INPUT_ERROR);
        return;
    }
    if (!four_track && (before == SOURCE_MIC) != (source == SOURCE_MIC))
        input_clip_events = clip_burst = 0;
    if (restart) {
        audio_monitor();
        mode = MONITOR;
    }
    if (page == HOME)
        show_level(LEVEL_GAIN);
    if (toggle) {
        link_inputs ^= 1;
        preferences_request();
    }
}
static void menu_input(Action a)
{
    if (a == MENU_POLL)
        return;
    if (a == MENU_GO_BACK)
        a = menu_back();
    if (a == MENU_ACTIVATE)
        a = menu_open();
    if (a == MENU_RETURN_HOME) {
        show(HOME);
        if (!nav.edit_value)
            return;
        a = finish_setting_edit();
    }
    redraw = 1;
    switch (a) {
    case MENU_UP:
        menu_previous();
        break;
    case MENU_DOWN:
        menu_next();
        break;
    case SD_INFO:
        cursor = 0;
        if (mounted || unsupported)
            show(SD_PAGE);
        else
            card_problem();
        break;
    case OPEN_FOLDERS:
        open_folders(1);
        break;
    case OPEN_VERIFY:
        if (takes_available()) {
            batch.current = 0;
            cursor = 1; /* Newest take, with Verify all immediately above. */
            show(VERIFY_PAGE);
        }
        break;
    case OPEN_FORMATS:
        open_format(1);
        break;
    case SHOW_STAMINA_LIMIT:
        result(NOTICE_STAMINA);
        break;
    case OPEN_PLUG:
        if (plug_power)
            plug_off();
        else if (!ext_mic)
            result(NOTICE_CONNECT_MIC);
        else if (mode == MONITOR)
            show(PLUG_CONFIRM);
        break;
    case OPEN_PHANTOM:
        phantom_choice = phantom == PH_UNKNOWN ? PH_OFF : phantom;
        show(PHANTOM_PAGE);
        break;
    case TOGGLE_LINK:
        select_input(source, 1);
        break;
    case SAVE_TOGGLE:
        if (nav.items[nav.index].action == EDIT_JACK)
            apply_jacks();
        if (nav.items[nav.index].setting == &auto_cleanup)
            scan_restart();
        preferences_request();
        break;
    default:
        break;
    }
}
static void sd_input(Action key)
{
    Action a = sd_keys(key);
    if (a == REDRAW_MENU)
        redraw = 1;
    if (a == SD_TEST) {
        Word err;
        checking = 1;
        cancelled = batch.current = verify_tenths = 0;
        busy("Testing card");
        err = benchmark();
        checking = 0;
        if (err == NO_SPACE)
            result(NOTICE_TEST_ROOM);
        else if (err == TEST_EXISTS)
            result(NOTICE_TEST_EXISTS);
        else if (err)
            report(err);
        else
            result(speed_test);
        return;
    }
    if (a == SD_BACK) {
        if (page != SD_PAGE)
            cursor = 1;
        show(page == SD_PAGE ? MENU_PAGE : SD_PAGE);
    }
    if (a == MENU_RETURN_HOME)
        show(HOME);
    if (a == SD_SHOW_REVIEW) {
        cursor = recommend_exfat();
        show(REVIEW_PAGE);
    }
    if (a == SD_SHOW_CONFIRM)
        show(CONFIRM_PAGE);
    if (a == SD_REVALIDATE) {
        if (!memory_ok()) {
            result(NOTICE_SDRAM_ERROR);
            return;
        }
        busy(formatting);
        if (cursor ? format_exfat_card() : format_card()) {
            result(NOTICE_FORMAT_COMPLETE);
        } else
            result(NOTICE_FORMAT_FAILED);
    }
}
/* The side keys work over ordinary pages. Never switch the codec to its
 * input path during playback, or wake the output just to preset volume. */
static void level_input(Action a)
{
    if (a == LOWER_VOLUME || a == RAISE_VOLUME) {
        Word before = volume;
        if (a == LOWER_VOLUME && volume)
            --volume;
        if (a == RAISE_VOLUME && volume < 31)
            ++volume;
        if (before != volume && output_on && !set_volume()) {
            volume = before;
            fault = OUTPUT_FAIL;
            return;
        }
        if (before != volume)
            preferences_request();
        show_level(LEVEL_VOLUME);
    } else if (mode == MONITOR || mode == CAPTURE) {
        Word before = gains[source];
        if (a == RAISE_GAIN) {
            if (before < 7)
                ++gains[source];
        } else if (before)
            --gains[source];
        if (source && link_inputs)
            gains[SOURCE_IN1] = gains[SOURCE_IN2] = gains[source];
        if (before != gains[source] && !set_input(0)) {
            gains[source] = before;
            if (source && link_inputs)
                gains[SOURCE_IN1] = gains[SOURCE_IN2] = before;
            set_input(0);
            show_level(LEVEL_INPUT_ERROR);
            return;
        }
        if (before != gains[source])
            preferences_request();
        show_level(LEVEL_GAIN);
    }
}
static void queue_mount(void)
{
    mount_pending = absent ? 0 : MOUNT_SETTLING;
    progress_percent = 0;
    settle = ticks;
    panel_transition();
}
static void home_input(Action a)
{
    if (mode == LISTEN || mode == PAUSED) {
        player_input(a);
        return;
    }
    switch (a) {
    case STOP_CAPTURE:
        finish_capture();
        break;
    case TOGGLE_DEBUG:
        debug_page ^= 1;
        redraw = 1;
        break;
    case IDLE_STOP:
        if (!absent && !mounted && !unsupported) {
            queue_mount();
            settle = ticks - 1000;
        }
        break;
    case OPEN_PLAYER:
        open_files();
        break;
    case OPEN_FOLDERS:
        open_folders(0);
        break;
    case OPEN_RECORDER_MENU:
        menu_root();
        show(MENU_PAGE);
        break;
    case OPEN_FORMATS:
        open_format(0);
        break;
    case BEGIN_TAKE:
        if (!mounted) {
            card_problem();
            break;
        }
        if (!disk.available) {
            result(NOTICE_CARD_FULL);
            break;
        }
        fault = begin_take();
        if (fault) {
            report(fault);
            fault = 0;
        } else {
            record_led = 1;
            buffer_percent = 0;
            pulse_start = last_buffer = last_led = ticks;
        }
        redraw = 1;
        break;
    case BEGIN_PLAYBACK:
        if (takes_available()) {
            cursor = browser = checking = 0;
            start_player(disk.last);
        }
        break;
    case MIC_INPUT:
    case INPUT_ONE:
    case INPUT_TWO:
    case TOGGLE_LINK:
        select_input(a == MIC_INPUT ? SOURCE_MIC : a == INPUT_TWO ? SOURCE_IN2 : SOURCE_IN1,
                     a == TOGGLE_LINK);
        break;
    case MENU_ACTIVATE:
        clear_words(clipped, LEN(clipped));
        input_clip_events = clip_burst = 0;
        redraw = 1;
        break;
    default:
        break;
    }
}
static void input_power_keys(Action key)
{
    if (key == MENU_RETURN_HOME) {
        show(HOME);
        return;
    }
    if (key == MENU_GO_BACK || power_key || controls_locked) {
        show(page == PHANTOM_CONFIRM ? PHANTOM_PAGE : MENU_PAGE);
        return;
    }
    if (page == PLUG_CONFIRM) {
        if (key == PRESS_REC) {
            plug_on();
            show(MENU_PAGE);
        }
    } else if (page == PHANTOM_WAIT) {
        if (phantom_ready())
            show(MENU_PAGE);
    } else if (page == PHANTOM_CONFIRM) {
        /* guard_confirmation() requires a completed LCD frame, release
         * and a fresh REC edge. No preview or navigation applies power. */
        if (key == PRESS_REC && mode == MONITOR && phantom != PH_UNKNOWN) {
            phantom_begin();
            show(PHANTOM_WAIT);
        }
    } else if (key == MENU_ACTIVATE) {
        if (phantom_choice == PH_OFF) {
            phantom_off();
            show(MENU_PAGE);
        } else if (phantom == PH_UNKNOWN) {
            phantom_problem = PH_BUS;
            show(MENU_PAGE);
        } else if (mode == MONITOR)
            show(PHANTOM_CONFIRM);
        else
            result(NOTICE_CODEC_ERROR);
    } else if (key == MENU_UP || key == MENU_DOWN) {
        if (key == MENU_UP && phantom_choice)
            --phantom_choice;
        if (key == MENU_DOWN && phantom_choice < PH_48)
            ++phantom_choice;
        redraw = 1;
    }
}
static void dispatch(void)
{
    Action key = control_action();
    if (mount_pending)
        return; /* Never act on a menu hidden by the card check. */
    if (key == PRESS_SPEED && (page == HOME || page == FILES_PAGE || page == DETAILS_PAGE)) {
        show_level(mode == LISTEN || mode == PAUSED ? LEVEL_FIXED_SPEED : LEVEL_PLAY_FIRST);
        return;
    }
    if ((key == LOWER_VOLUME || key == RAISE_VOLUME || key == LOWER_GAIN || key == RAISE_GAIN) &&
        (page == HOME || page == MENU_PAGE || page == FILES_PAGE ||
         page == WAV_PAGE || page == SD_PAGE || page == FOLDER_PAGE ||
         page == VOICE_PAGE ||
         page == VERIFY_PAGE || page == SUMMARY_PAGE)) {
        level_input(key);
        return;
    }
    if (page == HOME) {
        if (key == BEGIN_TAKE && level_overlay == LEVEL_PLAY_FIRST)
            level_overlay = LEVEL_NONE;
        home_input(key);
        return;
    }
    if (page == RESULT_PAGE) {
        if (!acknowledged)
            return;
        if (acknowledged & RETRY_CARD)
            home_input(IDLE_STOP);
        else if (io_error) {
            unmount();
            io_error = 0;
            queue_mount();
        }
        cancelled = checking = 0;
        show(HOME);
        return;
    }
    if (page == VOICE_PAGE) {
        if (editor_dialog()) {
            if (acknowledged) {
                voice.notice = 0;
                panel_transition();
            }
            return;
        }
        if (key == MENU_GO_BACK && !voice.draft && !voice.accepted)
            show(FOLDER_PAGE);
        else if (voice.accepted && key == PRESS_REC) {
            Word creating = voice.creating, status;
            status = creating ? create_folder(voice.text) : rename_folder(voice.text);
            if (status == NAME_OK) {
                cursor = disk.folder + FOLDER_FIRST;
                show(FOLDER_PAGE);
                if (creating) {
                    elapsed = 0;
                    preferred_folder = disk.folder;
                    preferences_request();
                }
            } else if (status == NAME_IO)
                result(NOTICE_SD_ERROR);
            else {
                voice.accepted = 0;
                voice.notice = status == NAME_TAKEN ? "Name in use" :
                               status == NAME_INVALID ? "Invalid name" :
                               status == NAME_NO_SLOT ? "No free folder" :
                               status == NAME_NO_ROOM ? "No room for name" : "Cannot rename";
                redraw = 1;
            }
        } else if (key == MENU_RETURN_HOME && !voice.listening && !voice.finishing)
            show(HOME);
        else if (key != MENU_POLL) {
            voice_keys(key);
            redraw = 1;
        }
        return;
    }
    if (page == PLUG_CONFIRM || page == PHANTOM_PAGE || page == PHANTOM_CONFIRM || page == PHANTOM_WAIT)
        input_power_keys(key);
    else if (page == MENU_PAGE)
        menu_input(key);
    else if (page == WAV_PAGE)
        format_input(key);
    else if (key == MENU_RETURN_HOME)
        show(HOME);
    else if (page == FILES_PAGE)
        file_input(key);
    else if (page == DETAILS_PAGE || page == DELETE_PAGE)
        details_input(key);
    else if (page == FOLDER_PAGE || page == VERIFY_PAGE)
        list_input(key);
    else if (page == SUMMARY_PAGE) {
        if (key == MENU_GO_BACK)
            show(MENU_PAGE);
        else if (key == MENU_ACTIVATE) {
            cursor = 1;
            show(VERIFY_PAGE);
        }
    }
    else if (page == SD_PAGE || page == REVIEW_PAGE || page == CONFIRM_PAGE)
        sd_input(key);
}
/* Also used when closing the desktop recorder. A power request cannot
 * cut short a take. The power switch must be held again after Stop. */
void prepare_shutdown(void)
{
    if (mode == CAPTURE)
        return;
    if (plug_power)
        plug_off();
    if (phantom)
        phantom_off();
    if (output_on)
        end_playback();
    audio_stop();
    mode = SILENT;
    if (page == VOICE_PAGE)
        voice_close(0); /* Restore the recording profile without restarting RX. */
    preferences_service(PREF_SHUTDOWN);
}
static Word shutdown(void)
{
    enum { STEPS = 3, STEP_MS = 500 };
    Word now = ticks, held;
    /* While rolling, power is only a hint. Still dispatch Stop and levels. */
    if (!power_key || mode == CAPTURE) {
        armed = !power_key;
        if (shutdown_count) {
            shutdown_count = 0;
            redraw = 1;
        }
        return 0;
    }
    if (!armed)
        return 0;
    if (!shutdown_count) {
        if (page == PLUG_CONFIRM || page == PHANTOM_WAIT || page == PHANTOM_CONFIRM)
            show(MENU_PAGE);
        level_overlay = LEVEL_NONE;
        hold_start = now;
    }
    held = (Word)(now - hold_start);
    if (held >= STEPS * STEP_MS) {
        armed = shutdown_count = 0;
        prepare_shutdown();
        lights(0, 0);
        shutdown_ready = 4;
        panel_transition();
    } else {
        Word remaining = STEPS - held / STEP_MS;
        if (remaining != shutdown_count)
            redraw = 1;
        shutdown_count = remaining;
    }
    return 1;
}
static void media_change(Word was_absent)
{
    if (absent) {
        Word recording = mode == CAPTURE, playing = output_on;
        if (recording) {
            armed = shutdown_count = 0;
            audio_stop();
            mode = SILENT;
            monitor();
        }
        if (output_on)
            finish_player();
        mount_pending = mount_attempts = checking = 0;
        unmount();
        show(HOME);
        if (recording || playing)
            result(NOTICE_CARD_REMOVED);
    } else if (was_absent) {
        queue_mount();
    }
}
/* Identification handles transient timeouts itself. Leave a failed mount
 * offline until STOP or reinsertion, with monitor and menus still usable. */
static Word try_mount(void)
{
    Word ok;
    mount_pending = MOUNT_READING;
    progress_poll = progress_time = ticks;
    update_leds();
    if (mount_attempts < 99)
        ++mount_attempts;
    ok = mount_card();
    mount_pending = 0;
    if (ok) {
        panel_transition();
        scan_warned = mount_attempts = 0;
        return 1;
    }
    /* The mount is already invalid. An unrelated dialog dismissal must
     * not schedule another mount as if it acknowledged a recording error. */
    io_error = 0;
    card_problem();
    return 0;
}
void app_init(void)
{
    crc_init();
    phantom_reset();
    input_clip_events = clip_burst = clip_active = 0;
    clip_light = LIGHT_DEFAULT;
    source = four_track = wavpack = 0;
    profile = 3; /* 48 kHz, 24-bit */
    backlight = LIGHT_1M;
    debug_info = 0;
    battery = 1; /* Suppress the warning until we have valid samples. */
    checksums = 1;
    alert_minutes = ALERT_DEFAULT;
    settings_warning = 0;
    preferences_init();
    if (jack_type[0] || jack_type[1])
        apply_jacks();
    sent_mode = 0xffff; /* Even an all-off first state must clear the loader's lamps. */
    led_failed = chase_led = mount_pending = 0;
    mode = SILENT;
    unmount();
    absent = 1;
    armed = 0;
    refresh();
    panel_sample(armed);
    queue_mount();
    /* Four two-page batches before SD identification and live audio.
     * Bound by polls so a broken LCD cannot trap startup. */
    boot_polls = 4;
    last_paint = last_poll = ticks;
    show(HOME);
    panel_present();
}
/* A missed report must suppress card actions. The LCD can still show
 * which transaction is failing if the panel accepts writes. */
static void poll_input(void)
{
    Word previous = last_detect, old = absent;
    Word status = panel_sample(armed);
    if (boot_polls) {
        if (--boot_polls)
            return;
        mount_pending = 0;
        if (status != PANEL_OK)
            absent = 1;
        if (!absent)
            try_mount();
        monitor();
        last_poll = ticks;
        redraw = 1;
        return;
    }
    if (status != PANEL_OK) {
        /* Retries can take a whole interval. Never use stale GPIO for
         * power, media changes, mounting, or erase authorization. */
        last_poll = ticks;
        if (shutdown_count)
            redraw = 1;
        armed = shutdown_count = 0;
        if (page == REVIEW_PAGE || page == CONFIRM_PAGE || page == DELETE_PAGE ||
            page == PLUG_CONFIRM || page == PHANTOM_CONFIRM || page == PHANTOM_WAIT)
            show(HOME);
        else if (status == PANEL_KEYS_ONLY &&
                 (control_action() != MENU_POLL || acknowledged))
            dispatch();
        return;
    }
    if (old != absent || (absent && (mounted || unsupported)))
        media_change(old);
    /* Only a long gap could plausibly hide an entire hand swap.
     * Never reset the SD controller during capture or playback. */
    else if (mounted && mode == MONITOR && TICKS(previous) >= 1000 && !sd_identity()) {
        unmount();
        media_change(1);
        show(HOME);
        return;
    }
    if (mount_pending && !absent && TICKS(settle) >= 1000) {
        if (!try_mount())
            return; /* This poll predates the new dialog. */
        monitor();
        redraw = 1;
        return; /* The input report predates the mount. */
    }
    if (!shutdown() && old == absent)
        dispatch();
}
void step(void)
{
    static Word last_scan;
    pump();
    phantom_watch();
    if (page == PLUG_CONFIRM && !ext_mic)
        show(MENU_PAGE);
#ifdef WITH_SPEECH
    if (page == VOICE_PAGE && !shutdown_ready && voice_process())
        redraw = 1;
#endif
    if (mode == CAPTURE && fault)
        finish_capture();
    if (output_on && (mode == SILENT || fault))
        finish_player();
    /* A watchdog on poll iterations keeps STOP reachable if Timer 0 stops. */
    if (TICKS(last_poll) < RATE_POLL_MS && ++spins < 60000u) {
        /* Service just the two pulse edges between 32 ms input polls.
         * Use the normal panel owner and leave failed writes to its retry. */
        if (stamina && mode == CAPTURE && !led_failed &&
            TICKS(pulse_start) >= (sent_flags & LED_REC ? STAMINA_PULSE_MS : STAMINA_PERIOD_MS))
            update_leds();
        /* Idle reads yield to pump() and panel deadlines after each slice.
         * Keep the spacing between reclaim writes and during transport. */
        if (mounted && auto_cleanup && scan_state < SCAN_DONE &&
            (page == HOME || page == SD_PAGE) && !shutdown_count && !panel_warning &&
            !mount_pending && TICKS(last_poll) < RATE_POLL_MS - 3 &&
            (mode == MONITOR ? (scan_state < SCAN_RECLAIM || TICKS(last_scan) >= 2)
                             : TICKS(last_scan) >= 8) && scan_ready()) {
            Word before = scan_state;
            scan_slice();
            last_scan = ticks;
            if (io_error)
                report(SD_FAIL);
            else if (scan_state != before && scan_state >= SCAN_RECLAIM)
                redraw = 1;
            return;
        }
        if (page == VOICE_PAGE)
            return; /* Matching work continues between input polls. */
        /* Only after pumping audio, with no full SD batch waiting.
         * Never sleep inside a peripheral wait or a scan slice. */
        if (stamina && (mode == MONITOR || (mode == CAPTURE && fill < capture_batch())) &&
            !fault && !shutdown_count && !shutdown_ready && !mount_pending &&
            !panel_warning && page != BUSY_PAGE && TICKS(last_poll) < RATE_POLL_MS)
            audio_idle();
        return;
    }
    spins = 0;
    last_poll = ticks;
    if (stamina && mode == MONITOR && !shutdown_ready && !input_ready(0)) {
        audio_stop();
        mode = SILENT;
        report(OUTPUT_FAIL);
    }
    if (shutdown_ready)
        panel_sample(armed); /* Keep the normal panel cadence. Release cannot cancel now. */
    else
        poll_input();
    if (shutdown_ready) {
        /* Blank up to two pages per poll. A dead LCD cannot veto power-off. */
        if (panel_present() || !--shutdown_ready)
            power_down();
        return;
    }
    if (page == RESULT_PAGE && message == NOTICE_WAV_SAVED && TICKS(result_time) >= 1000)
        show(HOME);
    /* Voice entry borrows the recording profile. A result dialog can
     * stay up indefinitely, so defer only the warning in that case. */
    if (!preferences_service((shutdown_count || page == BUSY_PAGE
                              || page == VOICE_PAGE
                             ) ? PREF_DEFER : PREF_NORMAL))
        settings_warning = 1;
    if (plug_problem && !shutdown_count && (mode == MONITOR || mode == SILENT) &&
        (page == HOME || page == MENU_PAGE)) {
        plug_problem = 0;
        result(NOTICE_MIC_POWER);
    }
    if (phantom_problem && !shutdown_count && (mode == MONITOR || mode == SILENT) &&
        (page == HOME || page == MENU_PAGE || page == PHANTOM_PAGE ||
         page == PHANTOM_CONFIRM || page == PHANTOM_WAIT)) {
        result(phantom_problem == PH_ADC ? NOTICE_PH_ADC : NOTICE_PH_BUS);
        phantom_problem = PH_OK;
    }
    if (settings_warning && page != RESULT_PAGE && !shutdown_count &&
        (mode == MONITOR || mode == SILENT)) {
        settings_warning = 0;
        result(NOTICE_SETTINGS_NOT_SAVED);
    }
    /* Report a failed read-only scan once per mount, never over an
     * active transport, an unfinished operation or its result. */
    if (scan_state == SCAN_FAILED && !scan_warned && mounted && auto_cleanup &&
        mode == MONITOR && !shutdown_count && (page == HOME || page == SD_PAGE)) {
        scan_warned = 1;
        result(NOTICE_SCAN_FAILED);
    }
    if (level_overlay && TICKS(level_time) >= 1000) {
        level_overlay = LEVEL_NONE;
        redraw = 1;
    }
    if (mode == CAPTURE) {
        if (TICKS(last_led) >= 500) {
            record_led ^= 1;
            last_led = ticks;
            redraw = 1;
        }
        if (TICKS(last_buffer) >= 1000) {
            buffer_percent = (Word)divide((U32)high_water * 100 + capture_capacity() - 1, capture_capacity());
            high_water = fill;
            last_buffer = ticks;
        }
    }
    update_leds();
    if (redraw || (page == HOME && TICKS(last_paint) >= METER_MS)) {
        last_paint = ticks;
        redraw = 1;
    }
    panel_present();
}
