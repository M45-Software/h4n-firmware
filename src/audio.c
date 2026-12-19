/* SPDX-License-Identifier: MIT */
#include "wv.h"
#include "entry.h"
/* WavPack borrows two queue slots for compressed I/O and the first
 * sector, whose total sample count changes at each checkpoint. */
#define WV_IO slot(SLOTS - 1)
#define WV_FIRST slot(SLOTS - 2)
/* Keep one sector before the batch for the first group's header. */
#define WV_BODY (WV_IO + SECTOR)
#define WV_BATCH (8 * WV_SECTORS)
#if WV_BATCH + 1 > BURST
#error WavPack batch exceeds its SDRAM slot
#endif
Word active_wv, wv_pending, time_alert_armed;
static U32 wv_index;
static Word wv_header, wv_fixed, wv_left, wv_pos;
static Word tail_frames;
/* One 120-sector capture slot holds five 24-bit stereo WV input groups. */
#if BURST % ((WV_FRAMES / CHUNK) * 3)
#error WavPack input groups must fill a capture slot
#endif
static Word queue_slots(void)
{
    return active_wv ? SLOTS - 2 : SLOTS;
}
Word capture_capacity(void)
{
    return (queue_slots() - SCAN_SLOTS) * BURST;
}
Word mode, fault, peak[4], clipped[4], fill, high_water, gaps, part, take;
Word play_four, audio_format, write_retries;
Word input_clip_events;
U32 elapsed, frames, part_limit;
static Word front, back, in_words, out_words, rx_time, tx_time, tx_index;
static Word buffered[SLOTS], eof;
static U32 subsecond, next_checkpoint, pcm_crc;
static File current;
static Reader reader;
static char path[12];
static U32 sums[100];
static Word events;
static U32 lost_rx, lost_queue;
typedef struct {
    Word part, retry;
    U32 at, lost;
} Event;
static Event logbook[5];

Word four_meters(void)
{
    return mode == LISTEN || mode == PAUSED ? play_four : four_track;
}
static Word frame_words(Word fmt, Word four)
{
    return FRAME_WORDS(fmt) << four;
}
U32 pcm_bytes_per_second(Word fmt, Word four)
{
    return rate(fmt) * (2 * frame_words(fmt, four));
}
U32 recording_rate(Word fmt, Word four, Word type)
{
    if (!four && type == WV_LOSSY)
        return rate(fmt) * WV_SECTORS / (WV_FRAMES / 512);
    return pcm_bytes_per_second(fmt, four);
}
/* Split the dividend before converting 512-byte sectors to bytes.
 * Even the remainder at 96/24 four-track fits in 32 bits. */
U32 remaining_seconds(U32 free_sectors)
{
    U32 bytes_per_second = recording_rate(profile, four_track, wavpack);
    U32 whole, rest;
    whole = divide(free_sectors, bytes_per_second);
    rest = free_sectors - whole * bytes_per_second;
    return whole * 512 + divide(rest * 512, bytes_per_second);
}
static inline Word swap(Word w)
{
    return (Word)((w << 8) | (w >> 8));
}
/* DMA is right-first, MSB-aligned in a pair of words per channel.
 * Packed WAV is left-first, little endian with no padding between samples. */
void encode(const Word *s, Word *d, Word n, Word wide)
{
    if (wide)
        while (n--) {
            *d++ = (s[3] & 0xff00) | (s[2] & 255);
            *d++ = (s[2] & 0xff00) | (s[1] >> 8);
            *d++ = swap(s[0]);
            s += 4;
        }
    else
        while (n--) {
            *d++ = swap(s[2]);
            *d++ = swap(s[0]);
            s += 4;
        }
}
void decode(const Word *s, Word *d, Word n, Word wide)
{
    if (wide)
        while (n--) {
            *d++ = swap(s[2]);
            *d++ = (Word)(s[1] << 8);
            *d++ = (s[1] & 0xff00) | (s[0] & 255);
            *d++ = s[0] & 0xff00;
            s += 3;
        }
    else
        while (n--) {
            *d++ = swap(s[1]);
            *d++ = 0;
            *d++ = swap(s[0]);
            *d++ = 0;
            s += 2;
        }
}
static void measure(const Word *s, Word n, Word tracks, Word *maxima)
{
    Word i;
    for (i = 0; i < tracks; i += 2) {
        Word l = maxima[i], r = maxima[i + 1], j;
        const Word *p = s + 2 * i;
        for (j = 0; j < n; ++j) {
            Word a = p[2], b = p[0];
            if (a & 0x8000)
                a = (Word)(0u - a);
            if (b & 0x8000)
                b = (Word)(0u - b);
            if (a > l)
                l = a;
            if (b > r)
                r = b;
            if (j + 1 < n)
                p += tracks * 2;
        }
        maxima[i] = l;
        maxima[i + 1] = r;
    }
}
static void publish_peaks(const Word *maxima, Word tracks)
{
    Word i;
    for (i = 0; i < tracks; ++i) {
        if (maxima[i] > peak[i])
            peak[i] = maxima[i];
        /* The LCD holds peaks between paints. Only new full-scale RX
         * samples can request a flash. No bus I/O in the audio path. */
        if (maxima[i] >= 32767) {
            clipped[i] = 1;
            if (mode == MONITOR || mode == CAPTURE)
                input_clip_events |= 1u << i;
        }
    }
}
static void reset_queue(void)
{
    scan_audio();
    front = back = in_words = out_words = fill = high_water = eof = 0;
    elapsed = subsecond = frames = part = 0;
    clear_words(peak, LEN(peak));
    clear_words(clipped, LEN(clipped));
    input_clip_events = 0;
}
static void clock_samples(Word n)
{
    subsecond += n;
    if (subsecond >= rate(audio_format)) {
        subsecond -= rate(audio_format);
        ++elapsed;
    }
}
static Word next_slot(Word i)
{
    if (i == 1)
        return 2 + SCAN_SLOTS;
    return i + 1 == queue_slots() ? 0 : i + 1;
}
static void event(Word retry, U32 dropped)
{
    if (events < LEN(logbook)) {
        Event *e = &logbook[events];
        e->at = frames;
        e->part = part;
        e->retry = retry;
        e->lost = dropped;
    }
    if (events < 65535u)
        ++events;
}
static void capture(const Word *s, Word lost)
{
    Word w = frame_words(audio_format, four_track);
    Word full_queue = fill >= capture_capacity();
    if (lost || full_queue) {
        /* Keep totals beyond the five detailed entries in the report. */
        lost_rx += (U32)lost * CHUNK;
        if (full_queue)
            lost_queue += CHUNK;
        if (gaps < 65535u)
            ++gaps;
        event(0, ((U32)lost + full_queue) * CHUNK);
        if (full_queue)
            return;
    }
    if (active_wv)
        wv_pack_rx(s, slot(back) + in_words, CHUNK, audio_format & 1);
    else
        encode(s, slot(back) + in_words, CHUNK << four_track, audio_format & 1);
    fill += w;
    in_words += CHUNK * w;
    if (in_words == BURST * SECTOR) {
        in_words = 0;
        back = next_slot(back);
    }
    if (fill > high_water)
        high_water = fill;
    clock_samples(CHUNK);
}
/* Meter each pair before mixing. Publish peaks only once that TX half
 * has played, not when the read-ahead queue first sees the samples. */
typedef struct {
    Word peaks[4], input;
} PlayBlock;
/* Keep slot 66 for four finished stereo blocks, 67 for the time
 * stretcher and 68 for compressed I/O. Capture still owns all its slots. */
enum { READY = 4 };
#if 4UL * HALF * 4 * 2 > SLOT_BYTES
#error Ready blocks exceed the playback slot
#endif
static PlayBlock staged[2], prepared[READY];
static Word head, ready;
static Word *ready_pcm(Word index)
{
    return slot(SLOTS - 3) + index * (4 * HALF);
}
/* Meter the original high words while unpacking. A negative full-scale
 * sample has magnitude 32768, so widen before taking its absolute value. */
static inline Word peak_of(Word peak_value, Word sample)
{
    S32 value = (short)sample;
    Word magnitude = (Word)(value < 0 ? -value : value);
    return magnitude > peak_value ? magnitude : peak_value;
}
/* Keep all low bits through the sum, including half-LSB results on
 * 16-bit input. The two high words are signed, the low bytes unsigned. */
static inline void mix_sample(Word *dst, Word a, Word b, Word lows)
{
    U32 sum = ((U32)((S32)(short)a + (short)b) << 8) + lows;
    dst[0] = (Word)(sum >> 9);
    dst[1] = (Word)(sum << 7) & 0xff00;
}
/* The encoder, Verify, take indexing and voice editor are idle during
 * playback. Mix in place in their internal RAM, then reuse the same
 * workspace for pitch search. Keep the previous fade outside the work area. */
/* Each 512-frame synthesis step starts with a 50% crossfade. */
enum { HOP = 512, FADE = HOP / 2, MIX_FRAMES = 512 };
#pragma DATA_SECTION(play_work, ".play_fast")
#pragma DATA_SECTION(tail, ".play_fast")
static Word play_work[MIX_FRAMES * 6], tail[FADE * 4];
typedef char fit_search[2 * (HOP + FADE) + 16 <= LEN(play_work) ? 1 : -1];
/* Time stretching works on 16-bit stereo at 44.1 or 48 kHz. Keep
 * the file cursor, DMA and playback clock at the original rate. */
static Word stretching, half_rate;
static inline void mix_block(Word n, Word *maxima, Word wide, Word quick)
{
    Word l = maxima[0], r = maxima[1], l2 = maxima[2], r2 = maxima[3];
    Word step = (wide ? 6 : 4) << (quick && half_rate);
    Word *dst = play_work;
    const Word *s = play_work;
    while (n--) {
        Word a, b, c, d, lo_l = 0, lo_r = 0;
        if (wide) {
            Word x = s[0], y = s[1], z = s[3], w = s[4];
            a = (y & 0xff00) | (x & 255);
            b = swap(s[2]);
            c = (w & 0xff00) | (z & 255);
            d = swap(s[5]);
            lo_l = (x >> 8) + (z >> 8);
            lo_r = (y & 255) + (w & 255);
        } else {
            a = swap(s[0]);
            b = swap(s[1]);
            c = swap(s[2]);
            d = swap(s[3]);
        }
        s += step;
        l = peak_of(l, a);
        r = peak_of(r, b);
        l2 = peak_of(l2, c);
        r2 = peak_of(r2, d);
        if (quick) {
            /* Reuse the 16-bit meter values. Widen before averaging
             * so a pair of full-scale samples cannot wrap. */
            dst[0] = (Word)(((S32)(short)b + (short)d) >> 1);
            dst[2] = (Word)(((S32)(short)a + (short)c) >> 1);
            dst[1] = dst[3] = 0;
        } else {
            mix_sample(dst, b, d, lo_r);
            mix_sample(dst + 2, a, c, lo_l);
        }
        dst += 4;
    }
    maxima[0] = l;
    maxima[1] = r;
    maxima[2] = l2;
    maxima[3] = r2;
}
static void mix_four(const Word *src, Word *out, Word frames_in, Word *maxima)
{
    Word wide = audio_format & 1;
    while (frames_in) {
        Word block = frames_in > MIX_FRAMES ? MIX_FRAMES : frames_in;
        Word words = block * (wide ? 6 : 4);
        copy_words(play_work, src, words);
        frames_in -= block;
        if (stretching) {
            block = (block + half_rate) >> half_rate;
            mix_block(block, maxima, wide, 1);
        } else
            mix_block(block, maxima, wide, 0);
        copy_words(out, play_work, block * 4);
        src += words;
        out += block * 4;
    }
}
Word play_speed, scrubbing, tx_issue;
U32 scrub_time;
TakeInfo details;

/* WV_FIRST holds decoded stereo during variable-speed playback. */
static Word overlap;
static Word play_next(Word i)
{
    return i == SLOTS - 4 ? 0 : next_slot(i);
}

/* WAV slots hold file data. Both current and legacy WV slots are already
 * stereo DMA frames. Use the same stride for consuming and seeking. */
static Word playback_words(void)
{
    return active_wv ? 4 : frame_words(audio_format, play_four);
}

/* Extract the same high words as decode(), in right-first DMA order.
 * The common blend retains fractional precision through the crossfade. */
static void review_stereo(const Word *src, Word *dst, Word frames_in)
{
    Word step = playback_words() << half_rate;
    Word n = (frames_in + half_rate) >> half_rate;
    while (n--) {
        if (active_wv) {
            dst[0] = src[0];
            dst[2] = src[2];
        } else if (audio_format & 1) {
            dst[0] = swap(src[2]);
            dst[2] = (src[1] & 0xff00) | (src[0] & 255);
        } else {
            dst[0] = swap(src[1]);
            dst[2] = swap(src[0]);
        }
        dst[1] = dst[3] = 0;
        dst += 4;
        src += step;
    }
}

/* Decode across queue boundaries. Lookahead must not consume any samples
 * or publish meter peaks for the next half. */
static Word pull_frames(Word *p, Word want, Word *peaks, Word consume)
{
    Word b = front, left = fill, offset = out_words, n = 0;
    while (left && n < want) {
        Word k = buffered[b];
        const Word *src = slot(b) + offset;
        if (k > want - n)
            k = want - n;
        /* A file or queue split can fall between a retained frame and
         * a skipped one. Count all k frames against the original file. */
        Word skip = n & half_rate;
        Word *dst = p + ((n + half_rate) >> half_rate) * 4;
        if (skip)
            src += playback_words();
        if (play_four)
            mix_four(src, dst, k - skip, peaks);
        else if (stretching)
            review_stereo(src, dst, k - skip);
        else if (active_wv)
            copy_words(dst, src, k * 4);
        else
            decode(src, dst, k, audio_format & 1);
        n += k;
        if (consume) {
            buffered[b] -= k;
            if (buffered[b]) {
                out_words += k * playback_words();
                break;
            }
            front = play_next(b);
            out_words = 0;
            --fill;
        }
        b = play_next(b);
        offset = 0;
        --left;
    }
    return n;
}

/* Waveform similarity overlap-add. Use both channels to choose one
 * common splice. A sparse coarse pass bounds work at 96 kHz, then refine
 * to a single sample. Score high words only, blend at full resolution. */
static Word align_wave(const Word *b, Word limit)
{
    Word start = 0, end = limit, pick = 0, step = 4;
    Word k;
    /* Both spacings alternate channels. Spend the denser comparison
     * only within one coarse step of the winner. */
    short reference[(FADE * 4 + 13) / 14];
    /* Pull the high words once. All candidate scans now hit local RAM. */
    for (k = 0; k < 2 * (limit + FADE); ++k, b += 2)
        play_work[k] = *b;
    for (;;) {
        U32 best = MAX32;
        Word spacing = step != 1 ? 62 : 14;
        Word i, count = 0;
        for (i = 0; i < FADE * 4; i += spacing)
            reference[count++] = (short)tail[i];
        spacing >>= 1;
        for (i = start; i <= end; i += step) {
            const Word *q = play_work + 2 * i;
            U32 score = 0;
            Word j;
            for (j = 0; j < count; ++j, q += spacing) {
                /* Widen before subtracting so opposite rails still score 65535. */
                S32 delta = (S32)reference[j] - (short)*q;
                score += delta < 0 ? -delta : delta;
            }
            if (score < best) {
                best = score;
                pick = i;
            }
        }
        if (step == 1)
            return pick;
        start = pick > 3 ? pick - 3 : 0;
        end = pick + 3 < limit ? pick + 3 : limit;
        step = 1;
    }
}
/* Blend signed high words and unsigned low bytes separately. Each
 * product fits a native DSP multiply, even for opposite full scales. */
static void blend(Word *out, const Word *a, const Word *b, Word weight)
{
    Word c, inv = 256 - weight;
    for (c = 0; c < 2; ++c, a += 2, b += 2) {
        S32 high = (S32)(short)a[0] * (short)inv + (S32)(short)b[0] * (short)weight;
        U32 x = ((U32)high << 8) + ((a[1] >> 8) * inv + (b[1] >> 8) * weight);
        *out++ = (Word)(x >> 16);
        *out++ = (Word)x & 0xff00;
    }
}
static void stretch(Word *out, Word *src, Word available, Word frames_out, Word stride)
{
    while (frames_out) {
        Word n = frames_out < HOP ? frames_out : HOP;
        Word room = available > n + FADE ? available - n - FADE : 0;
        Word shift = overlap ? align_wave(src, room < HOP ? room : HOP) : 0;
        Word *q = src + shift * 4;
        Word *dest = half_rate ? play_work : out;
        Word j = 0;
        if (overlap) {
            for (; j < FADE * 4 && j < n * 4; j += 4) {
                Word w = j >> 2;
                Word t = w < 128 ? w : FADE - w;
                Word ease = (t * t + 64) >> 7;
                blend(dest + j, tail + j, q + j, w < 128 ? ease : FADE - ease);
            }
        }
        copy_words(dest + j, q + j, n * 4 - j);
        copy_words(tail, q + n * 4, FADE * 4);
        overlap = 1;
        src += stride * 4;
        if (half_rate) {
            /* Repeat each stereo frame while writing the DMA layout. */
            const Word *v = play_work;
            for (j = 0; j < n; ++j) {
                Word a = *v++, b = *v++, c = *v++, d = *v++;
                *out++ = a; *out++ = b; *out++ = c; *out++ = d;
                *out++ = a; *out++ = b; *out++ = c; *out++ = d;
            }
        } else
            out += n * 4;
        available = available > stride ? available - stride : 0;
        frames_out -= n;
    }
}
static Word stage(Word *dest, PlayBlock *block_info)
{
    Word *p = dest, *peaks = block_info->peaks;
    Word *src = play_speed ? WV_FIRST : p;
    /* Every full half and synthesis hop ends on a whole input frame. */
    Word quarters = play_speed == HALF_SPEED ? 2 : play_speed + 4;
    Word need = (HALF / 4) * quarters;
    Word n, k;
    stretching = play_speed && keep_pitch;
    half_rate = stretching && audio_format >= 4;
    if (!stretching)
        overlap = 0;
    clear_words(peaks, 4);
    n = k = pull_frames(src, need, peaks, 1);
    if (play_speed) {
        n = k == need ? HALF : (k * 4 + quarters - 1) / quarters;
        if (stretching) {
            Word unused[4] = {0,0,0,0};
            Word stride = (HOP / 4) * quarters;
            /* The last stride covers part of the search, hop and fade. */
            Word look = 2 * HOP + FADE - stride;
            Word got = (k + half_rate) >> half_rate;
            Word extra = pull_frames(src + got * 4, look << half_rate, unused, 0);
            extra = (extra + half_rate) >> half_rate;
            clear_words(src + (got + extra) * 4, (look - extra) * 4);
            stretch(p, src, got + extra, (n + half_rate) >> half_rate, stride);
        } else {
            Word phase, unused[4] = {0,0,0,0};
            /* A stereo frame is four words, so phase also indexes words.
             * Clamp only at EOF, where there is no next sample. */
            if (k && (quarters != 2 || !pull_frames(src + k * 4, 1, unused, 0)))
                copy_words(src + k * 4, src + (k - 1) * 4, 4);
            for (phase = 0; phase < k * 4; phase += quarters, p += 4) {
                Word *a = src + (phase & ~3u);
                if (phase & 3)
                    blend(p, a, a + 4, (phase & 3) << 6);
                else {
                    p[0] = a[0];
                    p[1] = a[1];
                    p[2] = a[2];
                    p[3] = a[3];
                }
            }
        }
    }
    clear_words(dest + n * 4, (HALF - n) * 4);
    if (!play_four)
        measure(dest, n, 2, peaks);
    block_info->input = k;
    return k == need || eof;
}
/* Render between transfers. A long peripheral wait can drain this queue,
 * so keep the direct render path available whenever source data remains. */
Word prepare_audio(void)
{
    Word index = (head + ready) % READY;
    if (ready == READY || !fill || (fill < 4 && !eof))
        return 0;
    if (!stage(ready_pcm(index), &prepared[index])) {
        fault = TX_UNDERRUN;
        return 0;
    }
    ++ready;
    return 1;
}
/* Called by peripheral waits as well as the main loop. Never starts I/O. */
void service_audio(void)
{
    if (mode == MONITOR || mode == CAPTURE) {
        Word lost = 0;
        const Word *s = audio_rx(&lost);
        if (s) {
            Word maxima[4] = {0, 0, 0, 0};
            Word tracks = 2 << four_track;
            rx_time = ticks;
            measure(s, CHUNK, tracks, maxima);
            publish_peaks(maxima, tracks);
            if (mode == CAPTURE)
                capture(s, lost);
#ifdef WITH_SPEECH
            else if (voice.listening)
                voice_rx(s, lost);
#endif
        } else if (TICKS(rx_time) > 250 && mode == CAPTURE)
            fault = RX_FAIL;
    } else if (mode == LISTEN && !fault) {
        Word done = audio_completed(), i = tx_index;
        if (done > 1) {
            tx_issue = done;
            fault = TX_UNDERRUN;
            return;
        }
        if (!done) {
            if (TICKS(tx_time) > 200)
                fault = TX_STALL;
            return;
        }
        tx_time = ticks;
        publish_peaks(staged[i].peaks, 2 << play_four);
        clock_samples(staged[i].input);
        if (ready) {
            copy_words(audio_half(i), ready_pcm(head), HALF * 4);
            staged[i] = prepared[head];
            head = (head + 1) % READY;
            --ready;
        } else if (!stage(audio_half(i), &staged[i]))
            fault = TX_UNDERRUN;
        tx_index ^= 1;
        if (eof && !staged[tx_index].input && !staged[i].input) {
            audio_stop();
            mode = SILENT;
        }
    }
}
void monitor(void)
{
    audio_stop();
    mode = SILENT;
    audio_format = recording_profile();
    clear_words(peak, LEN(peak));
    clear_words(clipped, LEN(clipped));
    input_clip_events = 0;
    if (!set_rate(audio_format) || !set_input(1)) {
        fault = OUTPUT_FAIL;
        return;
    }
    audio_monitor();
    rx_time = ticks;
    mode = MONITOR;
}
static void header(U32 bytes)
{
    Word align = frame_words(profile, four_track) * 2;
    clear_words(block, SECTOR);
    string_at(block, 0, "RIFF");
    le(block, 4, 504 + bytes);
    string_at(block, 8, "WAVEfmt ");
    le(block, 16, 16);
    le(block, 20, four_track ? 0x40001UL : 0x20001UL);
    le(block, 24, rate(profile));
    le(block, 28, pcm_bytes_per_second(profile, four_track));
    le(block, 32, align | ((U32)FRAME_WORDS(profile) << 19));
    string_at(block, 36, "JUNK");
    le(block, 40, 460);
    string_at(block, 504, "data");
    le(block, 508, bytes);
}
/* Count written audio, so a deferred checkpoint gets a full interval
 * before the next one, even when the encoder is catching up. */
static void schedule_checkpoint(void)
{
    next_checkpoint = frames + (stamina ? 30UL : 5UL) * rate(profile);
}
static Word start_part(void)
{
    name_audio(path, take, part, active_wv);
    frames = pcm_crc = 0;
    wv_pending = 0;
    schedule_checkpoint();
    return new_file(&current, path);
}
Word begin_take(void)
{
    U32 space;
    Word w = frame_words(profile, four_track);
    U32 max = MAX32 - ((U32)disk.spc << 9) + 1;
    fault = events = gaps = write_retries = cancelled = 0;
    lost_rx = lost_queue = 0;
    if (!memory_ok())
        return MEMORY_FAIL;
    if (!mounted || !create_take_dir() || !(take = disk.next_take))
        return full ? NO_SPACE : SD_FAIL;
    reset_queue();
    audio_format = recording_profile();
    active_wv = !four_track && wavpack == WV_LOSSY ? WV_LOSSY : STANDARD_PCM;
    part_limit = active_wv ? 0x3ffff800UL : divide((max - 512) >> 9, w) << 8;
    if (mode != MONITOR)
        monitor();
    if (mode != MONITOR || (stamina && !input_ready(1)))
        return OUTPUT_FAIL;
    if (!start_part()) {
        Word why = full ? NO_SPACE : SD_FAIL;
        close_writer();
        return why;
    }
    /* Start the selected STAMINA ring fresh after any power change
     * and the last blocking file operation. */
    if (stamina) {
        audio_stop();
        audio_monitor();
    }
    rx_time = ticks;
    media_recording(1);
    mode = CAPTURE;
    /* Sample once after reserving the header, before the first audio
     * chunk. Splits and checkpoints must not re-arm the warning. */
    space = recording_sectors();
    time_alert_armed = space != MAX32 && remaining_seconds(space) >= alert_minutes * 60;
    return GOOD;
}
static Word append_audio(const Word *p, Word words)
{
    Word retry = sd_retries;
    if (!write_audio(&current, p, words, &pcm_crc))
        return 0;
    if (sd_retries != retry) {
        ++write_retries;
        event(1, 0);
    }
    return 1;
}
static Word flush_wv(void)
{
    if (wv_pending && !append_audio(WV_BODY, wv_pending * SECTOR))
        return 0;
    wv_pending = 0;
    return 1;
}
static Word checkpoint(Word final)
{
    if (active_wv) {
        if (!flush_wv())
            return 0;
        copy_words(block, WV_FIRST, SECTOR);
        le(block, 12, frames);
    } else
        header(current.size);
    if (!publish(&current, path, current.size + 512, block) || !sync_info())
        return 0;
    if (final && checksums)
        sums[part] = combine(crc_words(0, block, SECTOR), pcm_crc, current.size);
    schedule_checkpoint();
    return 1;
}
static Word boundary(void)
{
    /* Leave room for the largest possible next block and cluster padding. */
    U32 max_body = MAX32 - (disk.spc + BURST + 1UL) * 512;
    if (frames != part_limit && (!active_wv || current.size <= max_body))
        return GOOD;
    if (!checkpoint(1))
        return SD_FAIL;
    if (part == 99)
        return LIMIT;
    ++part;
    if (!start_part())
        return full ? NO_SPACE : SD_FAIL;
    return GOOD;
}
static Word write_wv(const Word *pcm, Word count)
{
    Word *p = frames ? WV_BODY + wv_pending * SECTOR : WV_IO;
    Word n = wv_encode(pcm, p, audio_format, frames, count);
    if (!n)
        return MEMORY_FAIL;
    if (!frames) {
        copy_words(WV_FIRST, p, SECTOR);
        --n;
    }
    /* Reserve space for whole groups only. If this one won't fit, the
     * final checkpoint can still flush all previously accepted groups. */
    if (writable(wv_pending + n, 1) != wv_pending + n)
        return full ? NO_SPACE : SD_FAIL;
    wv_pending += n;
    frames += count;
    /* The first batch has one fewer body sector. */
    if (wv_pending >= WV_BATCH - 1 && !flush_wv())
        return SD_FAIL;
    return GOOD;
}
static Word write_chunk(void)
{
    Word w = frame_words(audio_format, four_track), n = BURST - (out_words >> 8);
    const Word *p = slot(front) + out_words;
    Word err = boundary();
    if (err)
        return err;
    if (n > fill)
        n = fill;
    if (n > ((part_limit - frames) >> 8) * w)
        n = (Word)((part_limit - frames) >> 8) * w;
    if (active_wv) {
        Word chunks = n / w, count;
        if (chunks > WV_FRAMES / CHUNK)
            chunks = WV_FRAMES / CHUNK;
        count = chunks * CHUNK;
        if (mode == SILENT && tail_frames && count < WV_FRAMES && chunks * w == fill &&
            frames + count + tail_frames <= part_limit &&
            out_words + (count + tail_frames) * w <= BURST * SECTOR) {
            wv_pack_rx(audio_half(1), slot(front) + out_words + count * w, tail_frames, audio_format & 1);
            count += tail_frames;
            tail_frames = 0;
        }
        err = write_wv(p, count);
        if (err)
            return err;
        out_words += chunks * w * CHUNK;
        fill -= chunks * w;
        n = 0;
    } else {
        n = writable(n, w);
        if (!n || !append_audio(p, n * SECTOR))
            return full ? NO_SPACE : SD_FAIL;
    }
    while (n) {
        Word k = n > w ? w : n;
        out_words += k * SECTOR;
        fill -= k;
        n -= k;
        frames += CHUNK;
        service_audio();
    }
    if (out_words == BURST * SECTOR) {
        out_words = 0;
        front = next_slot(front);
    }
    if (frames >= next_checkpoint && fill < capture_capacity() / 2 && !checkpoint(0))
        return SD_FAIL;
    return GOOD;
}
static Word decimal(Word i, U32 v)
{
    char digits[10];
    Word n = decimal_reversed(digits, v, 1);
    while (n)
        put(block, i++, digits[--n]);
    return i;
}
static Word reports(void)
{
    Word i, pos;
    char s[12];
    if (checksums)
        for (i = 0; i <= part; i++)
            if (!save_checksum(take, i, active_wv, sums[i]))
                return 0;
    if (events) {
        clear_words(block, SECTOR);
        string_at(block, 0, "Recording errors:\nRate: ");
        pos = decimal(24, rate(profile));
        put(block, pos++, '\n');
        if (gaps) {
            string_at(block, pos, "RX frames lost: ");
            pos = decimal(pos + 16, lost_rx);
            put(block, pos++, '\n');
            string_at(block, pos, "Queue frames lost: ");
            pos = decimal(pos + 19, lost_queue);
            put(block, pos++, '\n');
        }
        for (i = 0; i < events && i < LEN(logbook); i++) {
            Event *e = &logbook[i];
            name_take(s, take, e->part, "WAV");
            s[8] = 0;
            string_at(block, pos, s);
            pos += 8;
            if (e->retry) {
                string_at(block, pos, " SD WRITE RETRY OK");
                pos += 18;
            } else {
                string_at(block, pos, " GAP lost=");
                pos = decimal(pos + 10, e->lost);
            }
            string_at(block, pos, " wav=");
            pos = decimal(pos + 5, e->at);
            put(block, pos++, '\n');
        }
        if (events > 5) {
            string_at(block, pos, "Events omitted: ");
            pos = decimal(pos + 16, events - 5);
        }
        name_take(s, take, 0, "TXT");
        if (!save_small(s, block, pos))
            return 0;
    }
    return sync_info();
}
void halt_capture(void)
{
    /* Consume pending complete sections first. The stopped monitor's
     * silence buffer can then hold the last partial RX section. */
    service_audio();
    service_audio();
    audio_stop();
    mode = SILENT;
    tail_frames = fault ? 0 : audio_tail(audio_half(1));
}
static Word write_tail(void)
{
    Word w = frame_words(audio_format, four_track), words = w * tail_frames, n = (words + 255) >> 8;
    Word err = boundary();
    Word *p = slot(0);
    if (err)
        return err;
    if (active_wv) {
        wv_pack_rx(audio_half(1), p, tail_frames, audio_format & 1);
        return write_wv(p, tail_frames);
    }
    encode(audio_half(1), p, tail_frames << four_track, profile & 1);
    if (writable(n, 1) != n)
        return full ? NO_SPACE : SD_FAIL;
    clear_words(p + words, n * SECTOR - words);
    if (!append_audio(p, words))
        return SD_FAIL;
    current.size -= (U32)(n * SECTOR - words) * 2;
    frames += tail_frames;
    return GOOD;
}
Word end_take(void)
{
    Word result;
    if (mode == CAPTURE)
        halt_capture();
    /* The receiver may have stopped mid-frame. Flush only complete
     * blocks already accepted from both receivers, keeping the alert. */
    result = fault == RX_FAIL ? GOOD : fault;
    /* Capture has stopped. The PCM queue can take seconds to encode.
     * Count input sectors, since the final WV group may be partial. */
    if (active_wv && fill)
        progress_begin(fill);
    while (fill && !result) {
        Word before = fill;
        result = write_chunk();
        if (active_wv && !result)
            progress_advance(before - fill);
    }
    if (!result && tail_frames)
        result = write_tail();
    tail_frames = 0;
    if ((!result || result == NO_SPACE) && frames && !io_error) {
        if (!checkpoint(1))
            result = SD_FAIL;
        else if (!result && !reports())
            result = REPORT_FAIL;
    }
    if (!result && fault == RX_FAIL)
        result = RX_FAIL;
    if (!result && !frames)
        result = CANCELLED;
    close_writer();
    if (!io_error && (!sync_info() || !scan_takes()))
        result = SD_FAIL;
    media_recording(0);
    if (result) {
        scan_release();
        scan_state = SCAN_PENDING;
    }
    return result;
}
static Word open_part(Word id, Word index)
{
    Word fmt, four, bytes;
    name_audio(path, id, index, active_wv);
    if (!read_open(&reader, path))
        return index && !io_error ? LIMIT : BAD_WAV;
    if (!read_data(&reader, block, 1))
        return SD_FAIL;
    if (active_wv) {
        Word type = wv_lossy(block) ? WV_LOSSY : WV_LOSSLESS;
        if (index && type != active_wv)
            return BAD_WAV;
        active_wv = type;
        fmt = wv_profile(block);
        frames = little(block, 12);
        if ((reader.file.size & 511) || !frames || frames > MAX32 - 96000UL || fmt == 6 ||
            (index && fmt != audio_format))
            return BAD_WAV;
        if (!wv_sectors(block, fmt, 0))
            return BAD_WAV;
        audio_format = fmt;
        play_four = 0;
        wv_index = 0;
        /* A new part or seek discards the old read-ahead window. */
        wv_left = 0;
        wv_fixed = little(block, 4) == WV_SECTORS * 256UL - 8;
        wv_header = 1;
        copy_words(WV_IO, block, SECTOR);
        part = index;
        return GOOD;
    }
    four = little(block, 20) == 0x40001UL;
    if (reader.file.size < 512 || little(block, 4) != reader.file.size - 8 ||
        little(block, 16) != 16 || !match(block, 0, "RIFF") || !match(block, 8, "WAVEfmt ") ||
        (!four && little(block, 20) != 0x20001UL) || !match(block, 504, "data") ||
        little(block, 508) != reader.file.size - 512)
        return BAD_WAV;
    for (fmt = 0; fmt < 6; fmt++)
        if (little(block, 24) == rate(fmt) &&
            little(block, 32) == ((U32)frame_words(fmt, four) * 2 | ((U32)FRAME_WORDS(fmt) << 19)))
            break;
    bytes = 2 * frame_words(fmt, four);
    if (fmt == 6 || little(block, 28) != rate(fmt) * bytes ||
        (index && (fmt != audio_format || four != play_four)))
        return BAD_WAV;
    audio_format = fmt;
    play_four = four;
    frames = divide(reader.file.size - 512, bytes);
    if (!frames || frames * bytes != reader.file.size - 512)
        return BAD_WAV;
    part = index;
    return GOOD;
}
static Word prefetch(void)
{
    Word w = frame_words(audio_format, play_four), n = (BURST / w) * CHUNK, err;
    if (!frames) {
        err = part < 99 ? open_part(take, part + 1) : LIMIT;
        if (err == LIMIT) {
            eof = 1;
            return GOOD;
        }
        if (err)
            return err;
    }
    if (active_wv) {
        Word blocks, have = wv_header;
        Word *p = WV_IO;
        wv_header = 0;
        if (wv_fixed) {
            /* Reuse the header sector on open. Read whole groups into
             * the compressed slot, decoding just one per service pass. */
            if (!wv_left) {
                Word count = BURST - have;
                if (reader.remaining < count)
                    count = (Word)reader.remaining;
                if ((count + have) % WV_SECTORS || !count)
                    return BAD_WAV;
                if (!read_data(&reader, p + have * SECTOR, count))
                    return SD_FAIL;
                wv_pos = 0;
                wv_left = count + have;
            }
            p += wv_pos * SECTOR;
            wv_pos += WV_SECTORS;
            wv_left -= WV_SECTORS;
            have = WV_SECTORS;
        } else if (!have) {
            if (!read_data(&reader, p, 1))
                return SD_FAIL;
            have = 1;
        }
        blocks = wv_sectors(p, audio_format, wv_index);
        if (blocks < have || (wv_fixed && blocks != have) ||
            (Word)(blocks - have) > reader.remaining || wv_lossy(p) != (active_wv == WV_LOSSY))
            return BAD_WAV;
        if (blocks > have && !read_data(&reader, p + have * SECTOR, blocks - have))
            return SD_FAIL;
        n = wv_decode(p, slot(back), audio_format, blocks);
        if (!n || n > frames || (n == frames) != (!reader.remaining && !wv_left))
            return BAD_WAV;
        wv_index += n;
    } else {
        if (n > frames)
            n = (Word)frames;
        if (!read_data(&reader, slot(back), (n * w + 255) >> 8))
            return SD_FAIL;
    }
    frames -= n;
    buffered[back] = n;
    back = play_next(back);
    ++fill;
    return GOOD;
}
/* Share the playback header checks with Details. Only read the headers
 * and checksum records here. A full Verify remains an explicit action. */
Word describe_take(Word id)
{
    Word i, err = GOOD, fmt = audio_format, type = active_wv;
    U32 fraction = 0;
    if (mode != MONITOR || !mounted)
        return BAD_WAV;
    cancelled = 0;
    details.sectors = take_sectors(id);
    if (!details.sectors)
        return io_error ? SD_FAIL : BAD_WAV;
    active_wv = take_wv;
    details.id = id;
    details.parts = take_parts;
    details.seconds = 0;
    details.checksum = GOOD;
    for (i = 0; i < take_parts; ++i) {
        U32 hz, whole, expected;
        Word status;
        err = open_part(id, i);
        if (err)
            break;
        hz = rate(audio_format);
        fraction += frames;
        whole = divide(fraction, hz);
        fraction -= whole * hz;
        details.seconds += whole;
        status = read_checksum(id, i, active_wv, &expected);
        if (status == SD_FAIL || status == CANCELLED) {
            err = status;
            break;
        }
        if (status)
            details.checksum = status;
    }
    details.fmt = audio_format;
    details.four = play_four;
    details.wv = active_wv;
    audio_format = fmt;
    active_wv = type;
    return err;
}

/* Convert a whole-take time to a part and frame without overflowing a
 * 32-bit frame counter. Only skip complete, independently decodable groups. */
static Word locate(U32 seconds)
{
    Word i, err, w, last_part = 0;
    U32 left = seconds, carry = 0, hz, offset = 0, skip;
    for (i = 0; ; ++i) {
        U32 whole, rest;
        err = open_part(take, i);
        if (err)
            return err;
        /* Reject before prefetch or codec changes. Details and Verify
         * can still inspect recordings made in the normal profile. */
        if (stamina && (active_wv || play_four || audio_format))
            return STAMINA_LIMIT;
        hz = rate(audio_format);
        whole = divide(frames + carry, hz);
        rest = frames + carry - whole * hz;
        if (left < whole || (left == whole && rest)) {
            offset = left * hz - carry;
            break;
        }
        /* Keep the last complete second boundary. Even the final
         * part of a split take can be shorter than a second. */
        if (!carry || whole > !rest) {
            last_part = i;
            offset = (whole - !rest) * hz - carry;
        }
        if (i + 1 >= take_parts) {
            seconds = seconds - left + whole - !rest;
            if (last_part != i && (err = open_part(take, last_part)) != GOOD)
                return err;
            break;
        }
        left -= whole;
        carry = rest;
    }
    elapsed = seconds;
    w = playback_words();
    if (!active_wv) {
        skip = offset & ~255UL;
        if (!skip_sectors(&reader, (skip >> 8) * w))
            return SD_FAIL;
        frames -= skip;
        offset -= skip;
    } else if (offset) {
        /* Fixed-rate WV uses five sectors per group. Legacy blocks
         * carry their own lengths, so walk their headers instead. */
        if (wv_fixed) {
            skip = offset / WV_FRAMES;
            if (skip && !skip_sectors(&reader, skip * WV_SECTORS - 1))
                return SD_FAIL;
            wv_header = !skip;
            wv_index = skip * WV_FRAMES;
            frames -= wv_index;
            offset -= wv_index;
        } else {
            while (offset >= little(WV_IO, 20)) {
                Word n = wv_sectors(WV_IO, audio_format, wv_index);
                U32 length = little(WV_IO, 20);
                if (!n || !length || length > WV_FRAMES || !skip_sectors(&reader, n - 1) ||
                    !read_data(&reader, WV_IO, 1))
                    return BAD_WAV;
                wv_index += length;
                frames -= length;
                offset -= length;
                progress();
                if (cancelled)
                    return CANCELLED;
            }
        }
    }
    err = prefetch();
    if (err || offset >= buffered[front])
        return err ? err : BAD_WAV;
    out_words = (Word)offset * w;
    buffered[front] -= (Word)offset;
    return GOOD;
}
static Word play_from(Word id, U32 seconds, Word paused)
{
    Word err, start;
    audio_stop();
    mode = SILENT;
    reset_queue();
    take = id;
    fault = cancelled = scrubbing = overlap = tx_issue = 0;
    if (!memory_ok())
        return MEMORY_FAIL;
    if (!take_sectors(id))
        return cancelled ? CANCELLED : io_error ? SD_FAIL : BAD_WAV;
    active_wv = take_wv;
    start = ticks;
    err = locate(seconds);
    if (err)
        return cancelled ? CANCELLED : err;
    /* Read at card speed for a quarter second on open. Finish the
     * current read and always have both TX halves before enabling DMA.
     * Seeking keeps the short, count-based prefill. */
    while (!eof && fill < PLAY_SLOTS &&
           (paused ? fill < 16 : fill < 2 || TICKS(start) < 250)) {
        err = prefetch();
        if (err)
            return err;
        progress();
        if (cancelled)
            return CANCELLED;
    }
    /* A seek reuses the muted codec and clocks. Arm DMA with TX gated
     * until playback is actually resumed, even for a long paused scrub. */
    if (!paused && (!set_rate(audio_format) || !set_output(1)))
        return OUTPUT_FAIL;
    head = ready = 0;
    if (!stage(audio_half(0), &staged[0]) || !stage(audio_half(1), &staged[1]))
        return TX_UNDERRUN;
    while (!cancelled && prepare_audio())
        progress();
    if (cancelled || fault)
        return cancelled ? CANCELLED : fault;
    tx_index = 0;
    tx_time = ticks;
    audio_play(paused);
    mode = paused ? PAUSED : LISTEN;
    return GOOD;
}
Word listen(Word id)
{
    play_speed = NORMAL_SPEED;
    return play_from(id, 0, 0);
}
Word seek_playback(U32 seconds)
{
    return mode == PAUSED ? play_from(take, seconds, 1) : OUTPUT_FAIL;
}
void pause_playback(void)
{
    /* Preserve both halves and the DMA source counter across pause. */
    if (mode == LISTEN) {
        mode = PAUSED;
        if (!audio_gate(1))
            fault = OUTPUT_FAIL;
    } else if (mode == PAUSED) {
        if (!audio_gate(0)) {
            fault = OUTPUT_FAIL;
            return;
        }
        tx_time = ticks;
        mode = LISTEN;
    }
}
void end_playback(void)
{
    scrubbing = play_speed = 0;
    audio_stop();
    mode = SILENT;
    if (output_on)
        set_output(0);
}
Word capture_batch(void)
{
    return active_wv ? (WV_FRAMES / CHUNK) * FRAME_WORDS(audio_format) : BURST;
}
static Word playback_target(void)
{
    return active_wv ? 56 : 32;
}
Word scan_ready(void)
{
    if (mode == MONITOR)
        return 1;
    if (fault || disk.clusters > SCAN_CLUSTERS - 2 || scan_state >= SCAN_RECLAIM)
        return 0;
    if (mode == CAPTURE)
        return fill < capture_batch();
    return mode == PAUSED || (mode == LISTEN && ready == READY && fill >= playback_target());
}
void pump(void)
{
    service_audio();
    if (fault)
        return;
    if (mode == CAPTURE) {
        if (fill >= capture_batch()) {
            Word err = write_chunk();
            if (err)
                fault = err;
        }
        else if (fill < 10)
            lookahead();
    } else if (mode == LISTEN) {
        Word err;
        /* Give the SD wait first chance to render from earlier slots.
         * A fast card or EOF can leave all of that work for us here. */
        if (fill < PLAY_SLOTS && !eof) {
            err = prefetch();
            if (err)
                fault = err;
        }
        if (mode == LISTEN && !fault && prepare_audio())
            service_audio();
    }
}
