/* SPDX-License-Identifier: MIT */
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
static Word level_time, result_time;
Word shutdown_ready; /* Bounded final LCD batches before releasing GPIO7. */
static Word last_poll, last_paint, last_buffer, last_led, settle, armed, hold_start;
static Word progress_time, progress_poll, from_settings;
Word progress_percent, progress_number;
static Word number_time, chase_time, chase_led;
enum { CHASE_MS = 160, PROGRESS_NUMBER_MS = 500 };
VerifyBatch batch;
static Word folder_from_menu, scan_warned;
static U32 progress_total, progress_remainder;
Word record_led;
static Word spins, loading, boot_polls;
static Word sent_mode, sent_flags, led_failed, led_attempt;
static void update_leds(void)
{
    Word four = four_meters();
    Word mode_led = four ? LED_4CH : LED_STEREO;
    Word chase = page == BUSY_PAGE || mount_pending;
#ifdef WITH_SPEECH
    Word processing = page == VOICE_PAGE && !shutdown_ready && voice_processing();
#endif
    Word flags = source == 0 ? LED_MIC : source == 1 ? LED_IN1 : source == 2 ? LED_IN2 : LED_IN1 | LED_IN2;
    if (four)
        flags = LED_MIC | LED_IN1 | LED_IN2;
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
        voice_close();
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
void progress_advance(Word sectors_done)
{
    /* Only multiply a burst by 100. A whole split take can overflow U32.
     * Reserve 100% for a successful checksum or remount. */
    progress_remainder += (U32)sectors_done * 100;
    while (progress_percent < 99 && progress_remainder >= progress_total) {
        progress_remainder -= progress_total;
        ++progress_percent;
    }
    progress();
}
void progress(void)
{
    service_audio();
    if (page != BUSY_PAGE) {
        /* Long FAT scans can run before the first home screen. */
        if (mount_pending)
            update_leds();
        return;
    }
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
    /* Let the bar move smoothly while the digits stay readable. */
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
static void saved(void)
{
    if (!preferences_save())
        result(NOTICE_SETTINGS_NOT_SAVED);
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
            saved();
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
            saved();
        }
        return;
    }
    if (focus == QUALITY_TRACKS) {
        if (choice_four == four_track && choice_wv == wavpack)
            return;
        four_track = choice_four;
        wavpack = choice_wv;
        source = 0;
        gain = gains[0];
    } else {
        if (choice == profile)
            return;
        profile = choice;
    }
    monitor();
    saved();
}
static void menu_input(Action a)
{
    if (a == MENU_POLL)
        return;
    if (a == MENU_GO_BACK)
        a = menu_back();
    if (a == MENU_ACTIVATE)
        a = menu_open();
    redraw = 1;
    switch (a) {
    case MENU_UP:
        menu_previous();
        break;
    case MENU_DOWN:
        menu_next();
        break;
    case MENU_RETURN_HOME:
        show(HOME);
        if (nav.edit_value && finish_setting_edit() == SAVE_TOGGLE)
            saved();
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
    case SAVE_TOGGLE:
        if (nav.items[nav.index].toggle == &auto_cleanup) {
            scan_release();
            scan_state = SCAN_PENDING;
        }
        saved();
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
    if (a == SD_BACK)
        show(page == SD_PAGE ? MENU_PAGE : SD_PAGE);
    if (a == MENU_RETURN_HOME)
        show(HOME);
    if (a == SD_SHOW_REVIEW || a == SD_SHOW_CONFIRM) {
        show(a == SD_SHOW_REVIEW ? REVIEW_PAGE : CONFIRM_PAGE);
    }
    if (a == SD_REVALIDATE) {
        if (!memory_ok()) {
            result(NOTICE_SDRAM_ERROR);
            return;
        }
        busy(formatting);
        if (format_card()) {
            result(NOTICE_FORMAT_COMPLETE);
        } else
            result(NOTICE_FORMAT_FAILED);
    }
}
static void show_level(Word kind)
{
    level_overlay = kind;
    level_time = ticks;
    redraw = 1;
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
            fault = OUTPUT_FAIL;
            return;
        }
        show_level(LEVEL_VOLUME);
    } else if (mode == MONITOR || mode == CAPTURE) {
        if (a == RAISE_GAIN) {
            if (gain < 7)
                ++gain;
        } else if (gain)
            --gain;
        if (gain != gains[source]) {
            gains[source] = gain;
            set_input();
        }
        show_level(LEVEL_GAIN);
    }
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
            mount_pending = 1;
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
            last_buffer = last_led = ticks;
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
    case LEFT_INPUT:
    case RIGHT_INPUT:
    case PAIR_INPUT:
        /* In 4-track mode the input buttons only select the gain pair. */
        if (four_track)
            source = a == MIC_INPUT ? 0 : 3;
        else
            source = a == MIC_INPUT ? 0 : a == LEFT_INPUT ? 1 : a == RIGHT_INPUT ? 2 : 3;
        gain = gains[source];
        if (!four_track)
            set_input();
        show_level(LEVEL_GAIN);
        break;
    case MENU_ACTIVATE:
        clear_words(clipped, LEN(clipped));
        redraw = 1;
        break;
    default:
        break;
    }
}
static void dispatch(void)
{
    Action key = control_action();
    if ((key == LOWER_VOLUME || key == RAISE_VOLUME || key == LOWER_GAIN || key == RAISE_GAIN) &&
        (page == HOME || page == MENU_PAGE || page == FILES_PAGE ||
         page == WAV_PAGE || page == SD_PAGE || page == FOLDER_PAGE ||
         page == VOICE_PAGE ||
         page == VERIFY_PAGE || page == SUMMARY_PAGE)) {
        level_input(key);
        return;
    }
    if (page == HOME) {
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
            mount_pending = !absent;
            settle = ticks;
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
                    saved();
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
    if (page == MENU_PAGE)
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
        level_overlay = LEVEL_NONE;
        hold_start = now;
    }
    held = (Word)(now - hold_start);
    if (held >= STEPS * STEP_MS) {
        armed = shutdown_count = 0;
        if (output_on)
            end_playback();
        audio_stop();
        mode = SILENT;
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
        mount_pending = 1;
        settle = ticks;
        redraw = 1;
    }
}
/* Identification handles transient timeouts itself. Leave a failed mount
 * offline until STOP or reinsertion, with monitor and menus still usable. */
static Word try_mount(void)
{
    Word ok;
    mount_pending = 1;
    update_leds();
    if (mount_attempts < 99)
        ++mount_attempts;
    ok = mount_card();
    mount_pending = 0;
    if (ok) {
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
    source = four_track = wavpack = 0;
    gain = gains[0] = 5;
    gains[1] = gains[2] = gains[3] = 2;
    volume = 16;
    profile = 3; /* 48 kHz, 24-bit */
    backlight = LIGHT_1M;
    debug_info = 0;
    battery = 1; /* Suppress the warning until we have valid samples. */
    checksums = 1;
    alert_minutes = ALERT_DEFAULT;
    preferences_init();
    sent_mode = led_failed = chase_led = mount_pending = 0;
    mode = SILENT;
    unmount();
    absent = 1;
    armed = 0;
    refresh();
    panel_sample(armed);
    mount_pending = !absent;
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
        if (page == REVIEW_PAGE || page == CONFIRM_PAGE || page == DELETE_PAGE)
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
        if (four_track && source) {
            source = 3;
            gain = gains[3];
        }
        monitor();
        redraw = 1;
    }
    if (!shutdown() && old == absent)
        dispatch();
}
void step(void)
{
    static Word last_scan;
    pump();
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
        /* One bounded read in spare audio time. Only monitor can reclaim. */
        if (mounted && auto_cleanup && scan_state < SCAN_DONE &&
            (page == HOME || page == SD_PAGE) && !shutdown_count && !panel_warning &&
            !mount_pending && TICKS(last_poll) < RATE_POLL_MS - 3 &&
            TICKS(last_scan) >= (mode == MONITOR ? 2 : 8) && scan_ready()) {
            Word before = scan_state;
            scan_slice();
            last_scan = ticks;
            if (io_error)
                report(SD_FAIL);
            else if (scan_state != before && scan_state >= SCAN_RECLAIM)
                redraw = 1;
        }
        return;
    }
    spins = 0;
    last_poll = ticks;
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
