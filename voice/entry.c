/* SPDX-License-Identifier: MIT */
#include "ui.h"
#include "entry.h"
#include "fixed.h"
#include "wheel.h"

VoiceEntry voice;
#ifdef WITH_SPEECH
/* Index complete mono blocks, not samples. Each block stays within one
 * C55x addressing page and the block counters fit in a 16-bit Word. */
enum { BLOCKS_PER_SLOT = WORD_ADDRESS(SLOT_BYTES) / CHUNK,
       END_BLOCK = SLOTS * BLOCKS_PER_SLOT };
typedef char complete_slots[WORD_ADDRESS(SLOT_BYTES) % CHUNK == 0 &&
                            SLOTS * (WORD_ADDRESS(SLOT_BYTES) / CHUNK) <= 65535UL ? 1 : -1];
enum { RX_OK, MIC_GAP, QUEUE_FULL };
enum { LISTEN_MS = 30000 };
static Word listen_start;
static Word first_block, head, tail, queued, consumed;
static Word behind, mic_used;
static Word saved_profile, saved_source, saved_four, saved_gain, saved_mic;
static Word overrun, last_rx, jumped, inserting, ready;
static char candidates[VOICE_WIDTH][4];
#include "context.h"
static Word nearby[VOICE_WIDTH], speech_start;
static int16_t *voice_block(Word id)
{
    return (int16_t *)(slot(id / BLOCKS_PER_SLOT) + (id % BLOCKS_PER_SLOT) * CHUNK);
}
static Word advance(Word id)
{
    return id+1 == END_BLOCK ? first_block : id+1;
}
#else
static Word jumped, inserting;
static char candidates[VOICE_WIDTH][4];
#endif

static void current_name(void)
{
    folder_title(voice.text, disk.folder);
    voice.length = (Word)strlen(voice.text);
    voice.original = 1;
    memset(candidates, 0, sizeof candidates);
}
void voice_open(Word creating)
{
    memset(&voice, 0, sizeof voice);
    voice.creating = creating;
    if (!creating)
        current_name();
    jumped = inserting = 0;
#ifdef WITH_SPEECH
    saved_profile = profile;
    saved_source = source;
    saved_four = four_track;
    saved_gain = gain;
    saved_mic = gains[0];
    ready = mic_used = 0;
    speech_start = VOICE_WIDTH;
#endif
}
#ifdef WITH_SPEECH
/* Text entry needs neither a voice profile nor a change to the monitor. */
static void start_mic(void)
{
    if (!valid_model() || voice_model[0] != SYMBOL_COUNT) {
        voice.notice = "Check voice profile";
        return;
    }
    if (!memory_ok()) {
        voice.notice = "Memory error";
        return;
    }
    mic_used = 1;
    /* Reuse monitor DMA. Stop it before changing the number of RX words. */
    if (mode != MONITOR || four_track || source || profile != 3) {
        audio_stop();
        mode = SILENT;
        four_track = source = 0;
        gain = gains[0];
        profile = 3;
        monitor();
    }
    if (mode != MONITOR) {
        voice.notice = "Mic setup failed";
        return;
    }
    first_block = voice_workspace_blocks();
    ready = 1;
}
#endif
void voice_close(void)
{
#ifdef WITH_SPEECH
    voice.listening = ready = 0;
    if (mic_used && (profile != saved_profile || four_track != saved_four ||
        source != saved_source || gain != saved_gain || mode != MONITOR)) {
        audio_stop();
        mode = SILENT;
        profile = saved_profile;
        four_track = saved_four;
        source = saved_source;
        gain = saved_gain;
        gains[0] = saved_mic;
        monitor();
    }
#endif
    memset(&voice, 0, sizeof voice);
}

#ifdef WITH_SPEECH
/* Called from the existing audio pump, including inside bus waits.
 * Only enqueue here. The foreground does all recognition and drawing. */
void voice_rx(const Word *s, Word lost)
{
    Word i;
    int16_t *dst;
    if (!voice.listening || voice.draft || overrun || TICKS(listen_start) >= LISTEN_MS)
        return;
    last_rx = ticks;
    if (lost || queued == END_BLOCK - first_block) {
        overrun = lost ? MIC_GAP : QUEUE_FULL;
        return;
    }
    dst = voice_block(head);
    for (i=0; i<CHUNK; ++i, s+=4)
        dst[i] = (int16_t)(((int32_t)(int16_t)s[0] + (int16_t)s[2]) >> 1);
    head = advance(head);
    ++queued;
}
static void resume(void)
{
    if (!ready)
        start_mic();
    if (!ready)
        return;
    head = tail = first_block;
    behind = queued = consumed = 0;
    overrun = RX_OK;
    listen_start = last_rx = ticks;
    reset_voice();
    if (voice.original) {
        voice.original = voice.length = voice.pos = 0;
        voice.text[0] = 0;
    }
    speech_start = voice.length;
    voice.listening = 1;
    voice.notice = 0;
}
/* Stop accepting samples but leave the partial block, queue and any
 * match in flight intact. Only REC on the preview can write a name. */
static void finish_listening(void)
{
    voice.listening = 0;
    voice.notice = 0;
    voice.finishing = 1;
}
#endif
static void move_char(Word to, Word from)
{
    voice.text[to] = voice.text[from];
    voice.marked[to] = voice.marked[from];
    memcpy(candidates[to], candidates[from], sizeof candidates[to]);
}
static void remove_char(void)
{
    Word i;
    for (i=voice.pos; i+1<voice.length; ++i)
        move_char(i, i+1);
    /* Undoing a provisional insertion also restores REC to SPEAK for
     * an untouched current name. A real deletion starts an edited name. */
    if (!inserting)
        voice.original = 0;
    voice.text[--voice.length] = 0;
    if (voice.pos && (inserting || voice.pos==voice.length))
        --voice.pos;
    voice.notice = 0;
}
static void finish_edit(Word keep)
{
    if (keep && voice.draft) {
        voice.original = 0;
        voice.text[voice.pos] = voice.draft;
        voice.marked[voice.pos] = 0;
        candidates[voice.pos][0] = 0;
    }
    if (inserting && !keep)
        remove_char();
    if (voice.draft)
        voice.notice = 0;
    if (voice.length == VOICE_WIDTH) {
        voice.listening = 0;
        voice.notice = "Text full";
    }
#ifdef WITH_SPEECH
    else if (voice.draft && voice.listening)
        resume();
#endif
    voice.draft = 0;
    jumped = inserting = 0;
}
/* Drawing and turning use the same window, including ranked alternatives
 * and the transition between the last and first characters. */
void voice_choices(char out[VOICE_VISIBLE])
{
    char order[SYMBOL_COUNT+1];
    Word i, n, at, suggestions = !jumped && candidates[voice.pos][0] ? 4 : 0;
    const char *p;
    n = wheel_order(order, WHEEL_ALL, candidates[voice.pos], suggestions,
                    !jumped && voice.text[voice.pos]=='O');
    p = strchr(order, voice.draft ? voice.draft : voice.text[voice.pos]);
    at = p ? (Word)(p-order) : 0;
    if (at < VOICE_RADIUS)
        at += n;
    at -= VOICE_RADIUS;
    for (i=0; i<VOICE_VISIBLE; ++i) {
        out[i] = order[at];
        if (++at == n)
            at = 0;
    }
}
static void turn(Word down)
{
    char choices[VOICE_VISIBLE];
    voice_choices(choices);
    voice.draft = choices[down ? VOICE_RADIUS+1 : VOICE_RADIUS-1];
}

static void insert_char(char initial)
{
    Word i;
    if (voice.length == VOICE_WIDTH)
        return;
    finish_edit(1);
    if (voice.length)
        ++voice.pos;
    for (i=voice.length; i>voice.pos; --i)
        move_char(i, i-1);
    voice.text[++voice.length] = 0;
    voice.marked[voice.pos] = candidates[voice.pos][0] = 0;
    voice.draft = voice.text[voice.pos] = initial;
    inserting = jumped = 1;
    voice.notice = 0;
}
/* Automatic completion can land immediately before the next REC sample.
 * Never inherit the LCD acknowledgement of a previous draft or page. */
static void preview(Word accepted)
{
#ifdef WITH_SPEECH
    if (speech_start < voice.length)
        voice_rescore(&voice, speech_start, candidates, nearby);
    speech_start = VOICE_WIDTH;
#endif
    voice.accepted = accepted;
    panel_transition();
}
void voice_keys(Action key)
{
#ifdef WITH_SPEECH
    if (voice.finishing) {
        if (key == MENU_RETURN_HOME)
            voice.finishing = 0;
        return;
    }
    /* From here a button may change the text. A new recording will set
     * a fresh boundary. DONE keeps the pending run through queue drain. */
    if (key != PRESS_REC || !voice.listening || voice.draft)
        speech_start = VOICE_WIDTH;
#endif
    if (voice.accepted) {
        /* Only a second REC, handled in app.c, commits a folder name. */
        if (key != MENU_GO_BACK && key != MENU_ACTIVATE && key != MENU_UP && key != MENU_DOWN)
            return;
        voice.accepted = 0;
        voice.notice = 0;
        if (key == MENU_GO_BACK)
            return;
    }
    if ((key == MENU_GO_BACK) || (key == MENU_RETURN_HOME)) {
        if (key == MENU_RETURN_HOME)
            voice.listening = 0;
        finish_edit(0);
    } else if (key == PRESS_REC) {
#ifdef WITH_SPEECH
        if (voice.original && !voice.draft)
            resume();
        else if (voice.listening && !voice.draft)
            finish_listening();
        else
#endif
        if (voice.length) {
            voice.listening = 0;
            finish_edit(1);
            preview(1);
            voice.notice = 0;
        }
#ifdef WITH_SPEECH
        else if (!voice.listening)
            resume();
    } else if (key == PRESS_PLAY) {
        finish_edit(1);
        if (voice.listening)
            voice.listening = 0;
        else if (voice.length < VOICE_WIDTH)
            resume();
#endif
    } else if (key == PRESS_SPEED)
        insert_char(' ');
    else if (!voice.length) {
        if (key == PRESS_FILE)
            insert_char('0');
        else if (key == PRESS_FOLDER)
            insert_char(' ');
        else if (key == MENU_ACTIVATE)
            insert_char('A');
    } else if (key == MENU_ACTIVATE) {
        if (voice.draft)
            finish_edit(1);
        else
            voice.draft = voice.text[voice.pos];
    } else if (key == PRESS_QUALITY) {
        if (!inserting)
            remove_char();
        finish_edit(0);
    } else if (key == PRESS_FOLDER || key == PRESS_FILE) {
        jumped = 1;
        voice.draft = key == PRESS_FOLDER ? WHEEL_LETTERS[0] : WHEEL_NUMBERS[0];
    } else if (key == MENU_UP || key == MENU_DOWN) {
        if (voice.draft)
            turn(key == MENU_DOWN);
        else if ((key == MENU_UP) && voice.pos)
            --voice.pos;
        else if ((key == MENU_DOWN) && voice.pos+1 < voice.length)
            ++voice.pos;
    }
}
#ifdef WITH_SPEECH
Word voice_processing(void)
{
    return voice.finishing || (voice.listening && behind && !voice.draft &&
                              !voice.notice && !calibration);
}
const char *voice_status(void)
{
    if (voice.finishing)
        return "Processing";
    if (voice.notice)
        return voice.notice;
    if (!voice.listening)
        return "";
    if (calibration)
        return "Wait for quiet";
    return behind ? "Processing" : "Listening";
}
Word voice_process(void)
{
    Word i, was_behind = behind, measuring = calibration, cleared = 0;
    if ((!voice.listening && !voice.finishing) || voice.draft)
        return 0;
    if (overrun || (voice.listening && TICKS(last_rx)>300)) {
        voice.notice = overrun == MIC_GAP ? "Mic gap" :
                       overrun == QUEUE_FULL ? "Buffer full" : "Mic stalled";
        voice.listening = voice.finishing = 0;
        return 1;
    }
    if (voice.listening && TICKS(listen_start) >= LISTEN_MS) {
        finish_listening();
        return 1;
    }
    if (state==MATCHING)
        match_step();
    else if (queued || voice.finishing) {
        const int16_t *src = queued ? voice_block(tail) : 0;
        /* After the last real sample, 30 blocks of silence (160 ms)
         * flush the FIR, partial frame and 130 ms speech endpoint. */
        if (!src && voice.finishing > 30) {
            voice.finishing = 0;
            preview(voice.length != 0 && !voice.notice);
            return 1;
        }
        /* A match can start mid-block. Keep the unread suffix queued. */
        while (consumed < CHUNK) {
            Word end = consumed < CHUNK/2 ? CHUNK/2 : CHUNK;
            consumed += feed_48k(src ? src+consumed : 0, end-consumed);
            if (state>=MATCHING)
                break;
            if (consumed == CHUNK/2)
                service_audio();
        }
        if (consumed == CHUNK) {
            consumed = 0;
            if (src) {
                tail = advance(tail);
                --queued;
            } else
                ++voice.finishing;
        }
    }
    /* A backlog can contain more speech. Wait for the detector to
     * catch up before treating a gap as the end of dictation. */
    if (voice.listening && !queued && voice_idle()) {
        finish_listening();
        return 1;
    }
    /* Ignore brief bursts. At 48 kHz these boundaries are 101 and 64 ms.
     * The microphone keeps running while the foreground catches up. */
    if (queued >= 19)
        behind = 1;
    else if (queued <= 12)
        behind = 0;
    if (state==HEARING && voice.notice) {
        voice.notice = 0;
        cleared = 1;
    }
    if (state==RESULT) {
        voice.pos = voice.length++;
        for (i=0; i<4; ++i)
            candidates[voice.pos][i] = ALPHABET[best[i]];
        voice.text[voice.pos] = candidates[voice.pos][0];
        voice.text[voice.length] = 0;
        voice.marked[voice.pos] = check_word;
        nearby[voice.pos] = near_count;
        next_voice();
        if (voice.length==VOICE_WIDTH) {
            preview(voice.finishing != 0);
            voice.finishing = 0;
            voice.listening = 0;
            voice.notice = "Text full";
        }
        return 1;
    }
    if (state>RESULT) {
        /* Short transients such as button clicks need no prompt. */
        voice.notice = state==TOO_LOUD ? "Too loud" : state==TOO_LONG ? "Too long" : 0;
        next_voice();
        return 1;
    }
    return (measuring && !calibration) || cleared || was_behind!=behind;
}
#endif
