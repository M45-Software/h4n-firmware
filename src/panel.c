/* SPDX-License-Identifier: MIT */
#include "ui.h"
#include "panel_input.h"

/* One panel report per poll. Only this layer knows which report bytes
 * remain usable when the separate card/power transaction fails. */
PanelInput buttons;
static Word prev[9], arrow, consumed[3], missed_polls;
static Word repeat_key, repeat_time, repeat_delay;
Word panel_warning, panel_phase, redraw, acknowledged;
Word controls_locked, unlock_hint, last_detect;
static Word hint_time, low_samples;
static Word idle_seconds, second_start;

static void wake_light(void)
{
    second_start = ticks;
    idle_seconds = 0;
}
/* One word per pair of acknowledged LCD columns, left column first.
 * Drawing and panel transfers still use one word per column. */
static Word sent[8][64];
static Word invalid, scan_row, sending, sent_light, light_failed, light_time;

static inline Word column_pair(const Word *p)
{
    return (Word)((p[0] << 8) | p[1]);
}

/* Walk both rows sequentially so the DSP can advance the addresses
 * directly instead of recalculating both array indices for every pair. */
static Word same_page(const Word *saved, const Word *pixels)
{
    Word n;
    for (n = LEN(sent[0]); n; --n, pixels += 2)
        if (*saved++ != column_pair(pixels))
            return 0;
    return 1;
}
static void remember_page(Word *saved, const Word *pixels)
{
    Word n;
    for (n = LEN(sent[0]); n; --n, pixels += 2)
        *saved++ = column_pair(pixels);
}

/* At most one step per successful poll, even after a long SD wait. */
static Word level_due(Word down)
{
    if (down != repeat_key) {
        repeat_key = down;
        repeat_delay = 400;
    } else if (TICKS(repeat_time) < repeat_delay)
        return 0;
    else
        repeat_delay = 128;
    repeat_time = ticks;
    return 1;
}
static void cancel_repeat(Word down)
{
    consumed[0] |= down & LEVEL_KEYS;
    repeat_key = 0;
}
/* This invalidates authorization immediately, even when an automatic
 * transition happens just before the next input poll. Live updates use
 * redraw alone so they cannot repeatedly restart a pending LCD sweep. */
void panel_transition(void)
{
    cancel_repeat(prev[0]);
    arrow = 0;
    panel_phase = WAIT_PAINT;
    redraw = 1;
    sending = scan_row = 0;
}

static void input_health(Word status)
{
    Word warning = PANEL_HEALTHY;
    if (status == PANEL_OK)
        missed_polls = 0;
    else {
        if (panel_phase == SAVE_READY)
            panel_phase = WAIT_RELEASE;
        if (missed_polls < 4)
            ++missed_polls;
        if (missed_polls < 4)
            return;
        warning = status == PANEL_KEYS_ONLY ? PANEL_GPIO_MISSING : PANEL_KEYS_MISSING;
    }
    if (warning != panel_warning) {
        panel_warning = warning;
        redraw = 1;
    }
}

/* Filter confirmations after edge detection. Suppressed keys still
 * update prev, so holding a rejected press cannot submit it later. */
static void guard_confirmation(void)
{
    Word prompt = page == REVIEW_PAGE || page == CONFIRM_PAGE ||
                  page == DETAILS_PAGE || page == DELETE_PAGE;
    if (page == VOICE_PAGE && voice.accepted)
        prompt = 1;
    if (page == SD_PAGE && panel_phase != SAVE_READY)
        buttons.keys &= ~CLICK;
    if (prompt && (panel_phase != SAVE_READY || buttons.keys || buttons.play ||
                   buttons.input_a || buttons.input_b || arrow ||
                   (buttons.transport & (STOP | UP | DOWN))))
        buttons.transport &= ~REC;
}

/* REW and FF occupy the same bit in different report banks. A chord
 * consumes both keys until release. A tap selects a take on release,
 * a hold sends seek pulses. Never synthesize a tap from a missing poll. */
static void arrows(const Word *r, Word blocked)
{
    static Word since, repeating;
    Word down = ((r[7] | r[13]) & 32 ? PREV : 0) |
                ((r[8] | r[14]) & 32 ? NEXT : 0);
    Word playing = mode == LISTEN || mode == PAUSED;
    buttons.chord = 0;
    if (blocked || power_key || page == BUSY_PAGE || page == RESULT_PAGE ||
        (buttons.transport & STOP) || (buttons.keys & MENU) || (buttons.play & PLAY)) {
        arrow = down ? PREV | NEXT : 0;
    } else if (!down) {
        if (playing && !repeating && arrow != (PREV | NEXT))
            buttons.play |= arrow;
        arrow = 0;
    } else if (down == (PREV | NEXT)) {
        buttons.chord = arrow != down;
        arrow = down;
    } else if (arrow != (PREV | NEXT)) {
        if (arrow != down) {
            /* A reversal can fall between two polls without a blank report. */
            arrow = down;
            since = ticks;
            repeating = playing && scrubbing;
            if (!playing)
                buttons.play |= arrow;
            if (!repeating)
                return;
        } else if (!playing || TICKS(since) < (repeating ? 160 : 400))
            return;
        repeating = 1;
        since = ticks;
        buttons.play |= down == PREV ? SEEK_BACK : SEEK_FORWARD;
    }
}

/* Side-key repeat is subordinate to transport and navigation on every
 * screen. Only deliver one action per poll, including after long waits. */
static void levels(void)
{
    Word down = buttons.keys & LEVEL_KEYS;
    if (buttons.transport || buttons.play || (buttons.keys & (MENU | CLICK)) ||
        buttons.input_a || buttons.input_b || buttons.chord) {
        cancel_repeat(down);
        buttons.keys &= ~LEVEL_KEYS;
        if (level_overlay) {
            level_overlay = LEVEL_NONE;
            redraw = 1;
        }
    } else if (down && (down & (down - 1))) {
        cancel_repeat(down);
        buttons.keys &= ~LEVEL_KEYS;
    } else if (down && !level_due(down))
        buttons.keys &= ~LEVEL_KEYS;
}

/* System 1.90 checks GPB0 at boot (0xd5ef4d) and while polling
 * (0xd4bfec). Only use the ADC for the AA gauge. Require eight low
 * samples and a higher recovery voltage to avoid light-load chatter. */
static void sample_power(Word port_b)
{
    if (port_b & 1)
        battery = POWER_ADAPTER;
    else if (battery_adc < (battery ? 0x120 : 0x128)) {
        if (low_samples < 8)
            ++low_samples;
        battery = low_samples < 8;
        return;
    } else
        battery = 1 + (battery_adc >= 0x150) + (battery_adc >= 0x180);
    low_samples = 0;
}

Word panel_sample(Word armed)
{
    static const Word key_mask[] = {0x7e, 0x3f, 0x7f};
    Word r[15], g[2], i;
    Word suppress = controls_locked, activity;
    Word status = panel_read(r, g);
    /* GPA3 is active low. A missing report is not a removal event. */
    if (status == PANEL_OK) {
        sample_power(g[1]);
        absent = !!(g[0] & 8);
        last_detect = ticks;
    }
    scan_card_detect(status == PANEL_OK && !absent);
    input_health(status);
    acknowledged = 0;
    if (status == PANEL_MISSED) {
        buttons.keys = buttons.transport = buttons.play = 0;
        buttons.input_a = buttons.input_b = buttons.chord = 0;
        arrow = PREV | NEXT;
        return status;
    }
    if (status == PANEL_OK) {
        /* MCP23017 GPB2 is active low. Keep the last switch state on
         * partial reads. Quarantine the first report across unlock too. */
        controls_locked = !(g[1] & 4);
        if (suppress != controls_locked || (g[1] & 8))
            wake_light();
        if (suppress != controls_locked) {
            panel_transition();
            unlock_hint = level_overlay = 0;
        }
        if (controls_locked)
            g[1] &= ~8u;
        /* A fresh release after the whole frame was acknowledged is
         * required for every REC confirmation. Test both raw banks. */
        if (!controls_locked && panel_phase == WAIT_RELEASE && !((r[1] | r[7]) & REC))
            panel_phase = SAVE_READY;
        if (mode == CAPTURE && power_key != (g[1] & 8))
            redraw = 1;
        power_key = g[1] & 8;
    } else {
        /* Navigation only. Consume blocked presses until release so
         * recovery cannot replay REC, CLICK, PLAY or a track key. */
        consumed[0] |= (r[0] | r[6]) & ~MENU;
        consumed[1] |= (r[1] | r[7]) & ~STOP;
        consumed[2] |= r[2] | r[8];
    }
    activity = (r[1] & (UP | DOWN)) | ((r[13] | r[14]) & 32);
    if (controls_locked || suppress) {
        /* Latch held keys in both banks, including STOP and level
         * repeats. Wheel movement is a pulse, never queue it. */
        Word pressed = r[1] & (UP | DOWN);
        for (i = 0; i < LEN(key_mask); i++) {
            consumed[i] = (r[i] | r[i + 6]) & key_mask[i];
            pressed |= consumed[i];
        }
        if (pressed && controls_locked) {
            hint_time = ticks;
            if (!unlock_hint)
                redraw = 1;
            unlock_hint = 1;
        } else if (unlock_hint && TICKS(hint_time) >= 2000) {
            unlock_hint = 0;
            redraw = 1;
        }
    }
    /* Press and held banks describe the same keys. Ignore wheel turns,
     * unknown status bits and the key that originally opened a result.
     * Consume the dismissing press until release, including gain repeats. */
    for (i = 0; i < LEN(key_mask); ++i) {
        Word down = (r[i] | r[i + 6]) & key_mask[i];
        activity |= down;
        consumed[i] &= down;
        if (page == RESULT_PAGE
            || editor_dialog()
        ) {
            Word fresh = down & ~(prev[i] | prev[i + 6] | consumed[i]);
            Word stop = i == 1 && (fresh & STOP);
            if (fresh && (page != RESULT_PAGE || message != NOTICE_CARD_FULL || stop))
                acknowledged |= DISMISS_DIALOG;
            if (stop && status == PANEL_OK && page == RESULT_PAGE && message == NOTICE_CANNOT_OPEN_SD)
                acknowledged |= RETRY_CARD;
            consumed[i] |= fresh;
        }
        r[i] &= ~consumed[i];
        r[i + 6] &= ~consumed[i];
    }
    if (activity)
        wake_light();
    if (controls_locked || suppress)
        clear_words(r, LEN(r));
    if (status == PANEL_KEYS_ONLY) {
        r[0] &= MENU;
        r[6] &= MENU;
        r[1] &= page == HOME ? STOP : STOP | UP | DOWN;
        r[7] &= STOP;
        r[2] = r[8] = r[13] = r[14] = 0;
    }
    r[0] |= r[6] & (MENU | CLICK | LEVEL_KEYS);
    if (!(r[0] & LEVEL_KEYS))
        repeat_key = 0;
    else if ((power_key && armed && mode != CAPTURE) || page == BUSY_PAGE || page == REVIEW_PAGE || page == CONFIRM_PAGE)
        cancel_repeat(r[0]);
    buttons.keys = r[0] & (MENU | CLICK | LEVEL_KEYS) & ~(prev[0] & (MENU | CLICK));
    buttons.transport = (r[1] & (UP | DOWN | REC | STOP)) & ~(prev[1] & (REC | STOP));
    buttons.play = r[2] & ~prev[2] & PLAY;
    /* Some panels also report MIC and the paired input in byte 1. */
    buttons.input_a = r[7] & INPUT_KEYS;
    if (!buttons.input_a && mode != CAPTURE)
        buttons.input_a = (r[1] & 6) ? MIC_KEY : (r[1] & 8) ? PAIR_KEYS : 0;
    buttons.input_b = r[8] & ~prev[8] & TRACK_KEYS;
    arrows(r, status != PANEL_OK || controls_locked || suppress);
    guard_confirmation();
    levels();
    for (i = 0; i < 9; i++)
        prev[i] = r[i];
    return status;
}
void refresh(void)
{
    low_samples = 0;
    wake_light();
    invalid = 255;
    panel_phase = WAIT_PAINT;
    missed_polls = panel_warning = 0;
    sent_light = LIGHT_UNKNOWN;
    light_failed = 0;
    sending = scan_row = 0;
}
/* Time the warning independently of LCD repaints. The power-saving
 * pulse takes precedence over the faster card warning until shutdown. */
static void update_light(void)
{
    static const Word timeout[LIGHT_COUNT] = {0, 0xffff, 30, 60, 300, 900};
    Word wanted = screen_light;
    /* Ticks wrap every 65.536 seconds. Keep whole seconds and carry
     * the fractional interval through late polls and warning flashes. */
    while (idle_seconds < 900 && TICKS(second_start) >= 1000) {
        second_start += 1000;
        ++idle_seconds;
    }
    if (wanted == LIGHT_DEFAULT)
        wanted = idle_seconds < timeout[backlight];
    else if (wanted == FLASH_LIGHT)
        wanted = !(ticks & 512);
    if (shutdown_ready)
        wanted = 0;
    else if (!battery && battery_saver)
        wanted = (ticks & 2047) < 128;
    if (sent_light != wanted && (!light_failed || TICKS(light_time) >= 100)) {
        light_time = ticks;
        light_failed = !light(wanted);
        sent_light = light_failed ? LIGHT_UNKNOWN : wanted;
    }
}
/* Compare against acknowledged pages only. Retry a rejected page on
 * a later pass through the scheduler, after the next key sample. */
Word flush_pages(void)
{
    Word i, n = 0, row;
    update_light();
    for (i = 0; i < 8 && n < 2; i++) {
        row = scan_row;
        scan_row = (scan_row + 1) & 7;
        if (!(invalid & (1u << row)) && same_page(sent[row], lcd_frame[row]))
            continue;
        if (!panel_page(row, lcd_frame[row])) {
            /* A failed transfer may have changed part of this row. Retry
             * even if cancelling the prompt restores its previous pixels. */
            invalid |= 1u << row;
            /* Resume at the failed row. Do not publish the footer of
             * a new prompt before its title and content are visible. */
            scan_row = row;
            return 0;
        }
        remember_page(sent[row], lcd_frame[row]);
        invalid &= ~(1u << row);
        ++n;
    }
    return n == 0;
}

/* PCM bursts normally clear the high-water mark quickly. WV can stay
 * there for an entire take. Pace its two-page batches before that point
 * and keep the timer and buffer warning visible even under sustained load.
 * Never wait here or throttle input sampling. */
static Word defer_capture_lcd(void)
{
    static Word last_batch;
    Word half = capture_capacity() / 2;
    if (!active_wv)
        return fill >= half;
    if (fill >= half / 4) {
        Word interval = fill >= half + half / 2 ? 512 :
                        fill >= half ? 256 : fill >= half / 2 ? 128 : 64;
        if (TICKS(last_batch) < interval)
            return 1;
    }
    last_batch = ticks;
    return 0;
}

Word panel_present(void)
{
    if (mode == CAPTURE && defer_capture_lcd()) {
        /* A deferred frame must not stretch a short pulse for seconds. */
        update_light();
        return 0;
    }
    /* Keep the frame immutable across input polls. Coalesce live
     * changes in redraw until every changed page has been acknowledged.
     * Explicit screen transitions can supersede the old frame. */
    if (redraw && !sending) {
        paint();
        redraw = 0;
        panel_phase = WAIT_FLUSH;
    }
    if (!flush_pages()) {
        sending = 1;
        panel_phase = WAIT_FLUSH;
        return 0;
    }
    sending = 0;
    if (redraw) {
        /* The acknowledged frame predates the pending selection. */
        panel_phase = WAIT_PAINT;
        return 0;
    }
    if (panel_phase == WAIT_FLUSH && !shutdown_count && !shutdown_ready && !level_overlay)
        panel_phase = WAIT_RELEASE;
    return 1;
}
