/* SPDX-License-Identifier: MIT */
#include "fixed.h"
#include "acoustic.h"
#include "system.h"
#pragma DATA_SECTION(window, ".voice_tables")
#include "tables.h"
#include <string.h>

Word state, best[4], check_word, calibration;
static int16_t last_in, last_out;
static U32 noise; /* Q8 so quiet backgrounds do not stick at ten counts. */
static Word carry, rapid;
static Word phase, head, filled, hot, quiet, used, frames, clipped;
enum { IDLE_HOPS = 300 }; /* Three seconds of 10 ms mic frames. */
static Word idle_hops;
enum { UNITY_Q12 = 4096, PEAK_LIMIT = 28672 };
static Word mic_shift, limit_q12;
/* Reuse the same PCM and network scratch for both proposed halves. */
enum { WHOLE, PREFIX, SUFFIX, SECOND_READY,
       FIND_EDGE, FIND_DIP, ALIGN_LEFT, ALIGN_RIGHT, TRY_LEFT, TRY_RIGHT, PAD_VOWEL, RECHECK };
typedef struct {
    Word choices[4], uncertain, nearby;
    int16_t strength;
    Word promote;
} Guess;
Word near_count;
static Guess whole, prefix;
static Word split_stage, whole_start, whole_end;

/* Keep the recognizer in the first blocks of the idle PCM area. */
typedef struct {
    Acoustic net;
    /* Minimum normalized DTW cost for each prefix and suffix length. */
    Word ends[2][MAX_FRAME+1];
    U32 rows[2][MAX_FRAME+1];
    int16_t block[HOP];
    Word levels[MAX_FRAME+1], peaks[MAX_FRAME+1], envelope[MAX_FRAME+1];
    int16_t features[MAX_FRAME][ORDER], reference[MAX_FRAME][ORDER];
    int16_t speech[(MAX_FRAME+1)*HOP];
} Workspace;
typedef char fits_slot[sizeof(Workspace) <= WORD_ADDRESS(SLOT_BYTES)*sizeof(Word) ? 1 : -1];
Word voice_workspace_blocks(void)
{
    /* The recognizer fits in slot 0. Skip past slot 2 as well, which
     * holds live allocation and take indexes even after scan_release(). */
    return 3 * WORD_ADDRESS(SLOT_BYTES) / CHUNK;
}
/* The ring wraps only between pairs. The active taps plus the original
 * delay and the earlier output's six samples must fit at once. */
enum { FIR_STEP = 6, FIR_PAIR_INPUT = 2 * FIR_STEP, FIR_HISTORY = 240 };
typedef char valid_pair[HOP % 2 == 0 && FIR_HISTORY % FIR_PAIR_INPUT == 0 &&
                        LEN(fir) + FIR_DELAY + FIR_STEP <= FIR_HISTORY ? 1 : -1];
#pragma DATA_SECTION(windowed, ".voice_fast")
static int16_t history[2*FIR_HISTORY];
static int16_t windowed[160];
static int32_t prepared[160];
static Workspace *work;
static int16_t *pcm;

static U32 first, second;
static Word symbol, index, offset, feature_frame;

/* Neither the LPCC calculation nor DTW uses floating point. */
static int16_t sat(int32_t v)
{
    return v > 32767 ? 32767 : v < -32768L ? -32768L : v;
}
static int16_t q5(int32_t v)
{
    v = (v + 64) >> 7;
    return v > 127 ? 127 : v < -128 ? -128 : v;
}
static Word window_input(const int16_t *s, Word continuation)
{
    Word i, shift=0;
    int32_t v, peak=0, prev=s[0];
    if (continuation)
        prev = s[-1];
    for (i = 0; i < 160; ++i) {
        v = (int32_t)s[i] * 1024 - prev * 993;
        prev = s[i];
        prepared[i] = v;
        if (v < 0)
            v = -v;
        if (v > peak)
            peak = v;
    }
    while (peak > 2047) {
        peak >>= 1;
        ++shift;
    }
    for (i = 0; i < 160; ++i) {
        int16_t normalized = (int16_t)(prepared[i] >> shift);
        windowed[i] = ((int32_t)normalized * window[i] + 2048) >> 12;
    }
    return shift;
}

static void frame(const int16_t *s, int16_t *out)
{
    static int32_t corr[11];
    static int16_t a[11], old[11], cep[11];
    Word i, j, shift;
    int32_t energy, v, sum, k;
    shift=window_input(s,feature_frame);
    acoustic_frame(work->net.bands[feature_frame],windowed,shift);
    for (j = 0; j <= ORDER; ++j) {
        /* Keep both streams contiguous so the DSP can repeat one MAC. */
        const int16_t *x = windowed+j, *lag = windowed;
        sum = 0;
        for (i = j; i < 160; ++i)
            sum += (int32_t)*x++ * *lag++;
        corr[j] = sum;
    }
    shift = 0;
    for (v = corr[0]; v > 32767; v >>= 1)
        ++shift;
    for (i = 0; i <= ORDER; ++i)
        corr[i] >>= shift;
    energy = corr[0] + (corr[0] >> 10) + 1;
    /* Q12 Levinson recursion, Q8 residual sums with 32-bit headroom. */
    for (i = 1; i <= ORDER; ++i) {
        sum = corr[i] * 256;
        for (j = 1; j < i; ++j) {
            old[j] = a[j];
            sum -= (corr[i-j] * a[j]) >> 4;
        }
        if (sum > energy * 256)
            sum = energy * 256;
        if (sum < -energy * 256)
            sum = -energy * 256;
        k = sum * 16 / energy;
        if (k > 4092)
            k = 4092;
        if (k < -4092)
            k = -4092;
        a[i] = k;
        for (j = 1; j < i; ++j)
            a[j] = sat(old[j] - ((k * old[i-j] + 2048) >> 12));
        energy -= (((k * k + 2048) >> 12) * energy) >> 12;
        if (energy < 1)
            energy = 1;
    }
    for (i = 1; i <= ORDER; ++i) {
        sum = 0;
        for (j = 1; j < i; ++j)
            sum += (((int32_t)cep[j] * a[i-j]) >> 8) * j;
        cep[i] = sat(a[i] + sum / (16L * i));
        out[i-1] = q5(cep[i]);
    }
}

void reset_voice(void)
{
    idle_hops = 0;
    rapid = carry = head = filled = phase = hot = quiet = used = noise = clipped = 0;
    last_in = last_out = 0;
    mic_shift = 0;
    limit_q12 = UNITY_Q12;
    split_stage = WHOLE;
    calibration = 35;
    state = WAITING;
    work = (Workspace *)slot(0);
    pcm = work->speech;
    work->net.leading=0;
    memset(history, 0, sizeof history);
}

/* Integer RMS of first differences, weighted as in the desktop detector.
 * Shift large inputs before squaring so even full-scale noise fits. */
static Word level(Word *envelope)
{
    Word i, n = 0, root = 0, bit;
    const int16_t *samples = work->block;
    int32_t prev = samples[0], sum = 0;
    U32 power = 0, magnitude = 0;
    for (i = 0; i < HOP; ++i)
        if (samples[i] > 2047 || samples[i] < -2047) {
            n = 4;
            break;
        }
    for (i = 0; i < HOP; ++i) {
        /* With the shift even a full-scale transition fits +/-3892. */
        int16_t v = (int16_t)(((int32_t)*samples - ((prev * 29491 + 16384) >> 15)) >> n);
        prev = *samples++;
        magnitude += prev<0 ? -prev : prev;
        sum += v;
        power += (int32_t)v * v;
    }
    *envelope = (Word)(magnitude / HOP);
    sum /= HOP;
    power /= HOP;
    if (power <= (U32)(sum * sum))
        return 0;
    power -= sum * sum;
    for (bit = 4096; bit; bit >>= 1)
        if ((U32)(root + bit) * (root + bit) <= power)
            root += bit;
    return (Word)(root << n);
}

static Word above(Word rms, Word floor_value, Word ratio)
{
    /* Scale the absolute gate down for low-gain mics. Noise is Q8.
     * Compare against the rounded threshold without a long division.
     * Even after digital silence, ignore the bottom three counts. */
    if (noise < 6 * 256)
        return rms > 3 && (U32)rms * 1536 > noise * floor_value + 768
            && (U32)rms * 2560 > noise * ratio;
    return rms > floor_value && (U32)rms * 2560 > noise * ratio;
}
/* Compare the plain envelope with the high-frequency weighted RMS. A
 * hiss can be loud on the latter even when the vowel has already ended. */
static Word hiss(Word i)
{
    return (U32)work->envelope[i]*4 < (U32)work->levels[i]*3;
}

/* In a rapid run two vowels may touch. Require a local minimum over
 * two hops, with clear vowel energy rising on both sides. */
static Word vowel_dip(Word k)
{
    Word i, left=0, right=0;
    const Word *amp = work->envelope;
    U32 dip = ((U32)amp[k-1]+amp[k])/2;
    if (amp[k]>amp[k-2] || amp[k-1]>amp[k+1])
        return 0;
    /* A short vowel can follow a consonant by only five voiced hops. */
    i=k-5;
    for (; i<k+8; ++i) {
        if (amp[i]<(U32)work->levels[i]*3/2 || !above(work->levels[i],18,19))
            return 0;
        if (i+1<k && amp[i]>dip*6/5)
            ++left;
        if (i>k && amp[i]>dip*21/20)
            ++right;
    }
    /* A one-hop rebound needs support from the weighted level too. */
    if (right==1 && work->levels[k+1]<=work->levels[k])
        return 0;
    return left>=3 && right;
}

/* A soft gap can sit above the ambient floor. Require a sustained dip on
 * both sides of a fresh onset, and voiced energy in the following sound.
 * Delay this rule until the first sound has had at least 300 ms. */
static Word soft_gap(Word start, Word k)
{
    const Word *vol=work->levels;
    Word i, valley=0, left=0, right=0, loud=0, voiced=0;
    U32 gate;
    if (k<start+30 || !above(vol[k],25,27))
        return 0;
    for (i=k-4; i<k; ++i)
        if (vol[i]>valley)
            valley=vol[i];
    gate=(U32)valley*3;
    if ((U32)vol[k]*2<=gate)
        return 0;
    for (i=start; i+4<=k; ++i)
        if (vol[i]>=gate && above(vol[i],25,27))
            ++left;
    for (i=k; i<used; ++i) {
        if (vol[i]>=gate)
            ++right;
        if (above(vol[i],25,27))
            ++loud;
        if (above(vol[i],18,19) && work->envelope[i]>vol[i])
            ++voiced;
    }
    return left>=2 && right>=2 && loud>=7 && voiced>=3;
}

/* For closely spaced characters test one possible boundary per
 * 10 ms hop, with 240 ms of evidence
 * from the next sound. A brief stop inside X or six is common. */
static Word split_point(void)
{
    enum { LOOKAHEAD=24 };
    Word i, k, start, gap=0, active=0, vowels=0, before=0, fricatives=0;
    const Word *vol = work->levels, *amp = work->envelope;
    if (used < LOOKAHEAD+12)
        return 0;
    k = used-LOOKAHEAD;
    if (!above(vol[k],18,19))
        return 0;
    while (gap<12 && !above(vol[k-gap-1],18,19))
        ++gap;
    for (start=0; start+1<k; ++start)
        if (above(vol[start],12,16) && above(vol[start+1],12,16))
            break;
    if (start+gap+16>k && !(rapid && gap>=3 && start+gap+9<=k)) {
        if (rapid && !gap && start+14<=k && !hiss(k-1) && vowel_dip(k))
            return k;
        return 0;
    }

    if (soft_gap(start,k))
        return k-2;
    /* Check for a weak voiced tail leading into a new consonant. */
    if (!gap && !above(vol[k-1],25,27) && amp[k-1]>vol[k-1] && amp[k+1]<vol[k+1])
        gap=1;
    if (!gap) {
        if (!hiss(k-1))
            return rapid && k-start<=28 && vowel_dip(k) ? k : 0;
        /* A sustained trailing hiss can run directly into the next vowel. */
        for (i=k; i>start && i+12>k && above(vol[i-1],18,19) && hiss(i-1); --i)
            ;
        if (i+8>k || i<start+12 || hiss(k) || amp[k+1]<vol[k+1] || !above(vol[k+1],18,19))
            return 0;
    }
    for (i=k; i<used; ++i) {
        if (above(vol[i],25,27))
            ++active;
        if (above(vol[i],18,19)) {
            if ((U32)amp[i]*5>(U32)vol[i]*6)
                ++vowels;
            if ((U32)amp[i]*3<(U32)vol[i]*2)
                ++fricatives;
        }
    }
    /* A short dip before a sustained hiss can be inside a character.
     * Leave that consonant attached if a fresh vowel follows the hiss. */
    if (gap && gap<3 && fricatives>=10 && !hiss(k-gap-1)) {
        Word h = k;
        if (!hiss(h))
            ++h;
        while (h<used && hiss(h))
            ++h;
        if (h>=k+10 && h+2<used && above(vol[h+1],25,27) && amp[h+1]>vol[h+1])
            return h;
        /* If the hiss dies into quiet, wait for the actual pause
         * instead of cutting the final consonant off this character. */
        if (h>=k+10 && h+2<used && !above(vol[h+2],18,19))
            return 0;
    }
    if (gap>=7)
        return active>=6 && vowels ? k-gap/2 : 0;
    if (active<11 || vowels<4 || (gap && gap<3 && fricatives<8))
        return 0;
    if (gap && fricatives<7) {
        for (i=start; i<k-gap; ++i)
            if (above(vol[i],18,19) && amp[i]>vol[i])
                ++before;
        if (before<9)
            return 0;
    }
    return k-gap/2;
}

Word voice_idle(void)
{
    return idle_hops >= IDLE_HOPS && state == WAITING && !hot;
}

/* A short vowel may have ended before split_point had enough lookahead.
 * Revisit a weak match using the complete sound. Seek an energy gap or
 * a new consonant, keeping enough audio to recognize both sides. */
static Word second_onset(Word start, Word end)
{
    const Word *amp = work->envelope, *vol = work->levels;
    Word i, k, gap=0, voiced=0, hisses=0;
    for (k=start; k+9<=end; ++k) {
        if (!above(vol[k],18,19)) {
            ++gap;
            continue;
        }
        if (k>=start+10 && voiced>=3 && (gap>=2 || (hiss(k) && !hiss(k-1)))) {
            Word right_vowels=0, right_hisses=0, prev=k-gap-1;
            for (i=k; i<end && i<k+30; ++i) {
                if (!above(vol[i],18,19))
                    continue;
                if (hiss(i))
                    ++right_hisses;
                if ((U32)amp[i]*5 > (U32)vol[i]*6)
                    ++right_vowels;
            }
            if (gap>=2 && k-(gap+1)/2>=start+9 && right_vowels>=4 && voiced>=4 &&
                amp[k]>vol[k] && amp[prev]>vol[prev])
                return k-(gap+1)/2;
            if (gap>=2 && right_hisses>=2 && right_vowels>=3 && hiss(k))
                return k;
            if (hisses>=2 && right_hisses>=4 && hiss(k) && !hiss(prev) &&
                (gap>=2 || (rapid && right_vowels>=3)))
                return k;
        }
        gap=0;
        if (hiss(k))
            ++hisses;
        if ((U32)amp[k]*5 > (U32)vol[k]*6)
            ++voiced;
    }
    return 0;
}

static void save_guess(Guess *guess)
{
    memcpy(guess->choices, best, sizeof best);
    guess->uncertain = check_word;
    guess->nearby = near_count;
    guess->promote = work->net.promote;
    guess->strength = work->net.logits[best[0]];
}

static void show_guess(const Guess *guess)
{
    memcpy(best, guess->choices, sizeof best);
    check_word = guess->uncertain;
    near_count = guess->nearby;
    work->net.promote = guess->promote;
    state = RESULT;
}


static void begin_match(Word start, Word end)
{
    offset = start;
    frames = end - start - 1;
    symbol = index = feature_frame = 0;
    state = MATCHING;
}

/* Compare plausible cuts with the unsplit sound. Only retry a weak
 * or long match after the normal splitter declines it. Reuse the PCM,
 * levels and matcher so input servicing stays incremental. */
static Word scan_at, retry_end, boundary, attempt, overlap;
static Word alternate;
static U32 dip_score, alternate_score, best_path;
static int32_t whole_margin, left_margin, pair_score;
static Guess pair_left, pair_right;

static int32_t margin(void)
{
    return (int32_t)work->net.logits[best[0]] - work->net.logits[best[1]];
}

static void restore_whole(void)
{
    offset = whole_start;
    frames = whole_end - whole_start - 1;
    split_stage = WHOLE;
    show_guess(&whole);
}

/* Trimming can discard the quiet tail of a short, rapidly spoken vowel.
 * Include a little surrounding sound only if it belongs to this segment. */
static void retry_vowel(void)
{
    Word k, hissed=0, voiced=0, end;
    if (carry || !rapid || frames<11 || frames>35 ||
        whole_margin>=150 || whole.strength>=410)
        return;
    for (k=whole_start; k<whole_end; ++k) {
        hissed += hiss(k);
        voiced += work->envelope[k] > work->levels[k];
    }
    if (hissed<=1 && voiced*3>=(frames+1)*2) {
        end = whole_end+6 < used ? whole_end+6 : used;
        split_stage = PAD_VOWEL;
        begin_match(whole_start ? whole_start-1 : 0, end);
    }
}

static void reconsider(void)
{
    overlap = 0;
    retry_end = carry ? carry : used;
    /* A strong syllable can mask the next character even when the
     * single-character classifier is confident. Check long runs too. */
    if ((whole.strength<420 || whole_end>=whole_start+60) && retry_end>=whole_start+36) {
        split_stage = FIND_EDGE;
        scan_at = whole_start+11;
        state = MATCHING;
    } else
        retry_vowel();
}

/* Assign the first 40 ms of the consonant to either side. Keep at
 * least nine hops per match and never cross into the next character. */
static Word pair_end(void)
{
    return retry_end>=whole_end+5 ? retry_end-1 : whole_end;
}

/* A joined character pair can have a shallow valley without any silence
 * or distinct hiss. Search once, only after the cheaper splits failed. */
static void search_dip(void)
{
    if (overlap || whole_end<whole_start+46) {
        retry_vowel();
        return;
    }
    overlap = 1;
    scan_at = whole_start+15;
    boundary = alternate = 0;
    alternate_score = 0;
    dip_score = 24; /* Both peaks must exceed the dip by 1.5x in Q4. */
    split_stage = FIND_DIP;
    state = MATCHING;
}

static int32_t pair_threshold(void)
{
    /* Shorter sounds are more likely to be a single long character. */
    int32_t threshold = 2L*whole.strength + whole_margin/4;
    if (!overlap)
        return threshold;
    if (whole_end<whole_start+50)
        return threshold+280;
    if (whole_end<whole_start+57)
        return threshold+200;
    /* For a long continuous sound let two independently plausible
     * matches win even against a confident single-character score. */
    if (whole_end>=whole_start+60 && threshold>550)
        return 550;
    return threshold;
}

static void try_cut(void)
{
    /* A deep valley can be inside a character. Keep the best pair
     * while checking one distinct alternative, at most six cuts total. */
    if (overlap && attempt==3 && alternate && pair_score<pair_threshold()+1200) {
        boundary = alternate;
        alternate = 0;
        attempt = 0;
    }
    if (overlap && attempt<3) {
        /* Center first, then 20 ms earlier and later. Share 10 ms
         * on each side of the cut and keep the original outer limits. */
        Word at = boundary;
        if (attempt==1)
            at -= 2;
        if (attempt==2)
            at += 2;
        ++attempt;
        split_stage = TRY_LEFT;
        begin_match(whole_start, at+1);
        return;
    }
    while (attempt<2) {
        Word at = boundary + 4*attempt++;
        if (at+9<=pair_end()) {
            split_stage = TRY_LEFT;
            begin_match(whole_start, at);
            return;
        }
    }
    restore_whole();
    if (pair_score >= pair_threshold()) {
        whole = pair_right;
        split_stage = SECOND_READY;
        show_guess(&pair_left);
    } else
        search_dip();
}

/* Combine the raw envelope with the level weighted toward consonants. */
static U32 activity(Word i)
{
    return (U32)work->envelope[i] + work->levels[i];
}

/* Examine one 20 ms valley per step. Compare to the weaker peak so a
 * loud first syllable alone cannot cause a split. Exclude edge frames
 * from the peak search and require voiced energy on both sides. */
static void find_dip(void)
{
    Word i, k=scan_at++, left=0, right=0;
    U32 before=0, after=0, dip, peak, value;
    if (k+15>whole_end) {
        /* The earlier prefix/suffix attempts can overwrite spectral
         * frames. Rebuild the uninterrupted sequence for both passes. */
        if (!boundary && whole_end<whole_start+60) {
            restore_whole();
            return;
        }
        split_stage = ALIGN_LEFT;
        begin_match(whole_start, whole_end);
        return;
    }
    if (activity(k-2)<activity(k) || activity(k+1)<=activity(k-1))
        return;
    for (i=whole_start; i+2<whole_end; ++i) {
        if (work->envelope[i]>work->levels[i] && above(work->levels[i],12,16)) {
            if (i<k)
                ++left;
            else
                ++right;
        }
        peak = activity(i)+activity(i+1);
        if (i+3<k && peak>before)
            before=peak;
        if (i>k+1 && peak>after)
            after=peak;
    }
    if (left<3 || right<3)
        return;
    dip = activity(k-1)+activity(k)+1;
    value = (before<after ? before : after)*16/dip;
    if (value>dip_score) {
        /* The search walks forward. Adjacent dips belong to the
         * same group of overlapping cuts. Keep centers 60 ms apart. */
        if (boundary && k>=boundary+6) {
            alternate_score = dip_score;
            alternate = boundary;
        }
        dip_score = value;
        boundary = k;
    } else if (boundary && k>=boundary+6 && value>alternate_score && value>24) {
        alternate_score = value;
        alternate = k;
    }
}

/* Inspect one possible transition per step. Require a voiced peak
 * falling into a fresh sustained hiss and a second voiced region. */
static void find_edge(void)
{
    Word k=scan_at++, i, voiced=0, prior=0, after=0, right=0, peak=0;
    if (k+12>=retry_end) {
        restore_whole();
        search_dip();
        return;
    }
    if (!hiss(k) || !above(work->levels[k],12,16) ||
        (hiss(k-1) && above(work->levels[k-1],12,16)))
        return;
    for (i=whole_start; i<k; ++i) {
        Word amp=work->envelope[i], rms=work->levels[i];
        if (i+13>=k && amp>peak)
            peak=amp;
        if (!above(rms,12,16))
            continue;
        if (i+13>=k && (U32)amp*5>(U32)rms*6)
            ++voiced;
        prior += hiss(i);
    }
    if (voiced<4 || prior<2 || peak<=2UL*work->envelope[k])
        return;
    for (; i<retry_end && i<k+21; ++i) {
        if (!above(work->levels[i],12,16))
            continue;
        if (i<k+11 && hiss(i))
            ++after;
        if ((U32)work->envelope[i]*5>(U32)work->levels[i]*6)
            ++right;
    }
    if (after>=3 && right>=2) {
        pair_score = -100000L;
        boundary = k;
        attempt = 0;
        try_cut();
    }
}

static void assess_cut(int16_t strength)
{
    if (split_stage==TRY_LEFT) {
        /* A weak half disqualifies this cut regardless of its partner. */
        if (strength<128) {
            try_cut();
            return;
        }
        save_guess(&prefix);
        left_margin = margin();
        split_stage = TRY_RIGHT;
        if (overlap)
            begin_match(offset+frames-1, whole_end);
        else
            begin_match(offset+frames+1, pair_end());
    } else {
        /* Prefer two well-separated winners over two ambiguous ones.
         * Save the alternatives and uncertainty for each independently. */
        int32_t value = (int32_t)prefix.strength + strength +
                        (left_margin + margin())/4;
        /* Prefer a split supported by the templates. Cap the influence
         * of a poor alignment so the acoustic score can override it. */
        if (overlap && best_path!=MAX32) {
            Word k=offset+1-whole_start;
            U32 path=(U32)work->ends[0][k] + work->ends[1][whole_end-whole_start-k];
            if (path>best_path) {
                U32 delta=path-best_path;
                value -= (int32_t)(delta>100 ? 100 : delta);
            }
        }
        if (strength>=128 && value>pair_score) {
            pair_left = prefix;
            save_guess(&pair_right);
            pair_score = value;
            /* Skip adjacent cuts if both halves win decisively. */
            if (overlap && left_margin>=100 && margin()>=100 &&
                value>=pair_threshold()+100)
                attempt = 3;
        }
        try_cut();
    }
}

/* Try the first plausible boundary using cached features. Both
 * halves must be plausible and their average score must come within
 * 16 network logit units of the original. Keep each set of wheel choices. */
static void resolve_match(void)
{
    int16_t strength = work->net.logits[best[0]];
    acoustic_review(&work->net,best);
    if (split_stage==WHOLE) {
        Word end = offset+frames+1;
        Word cut = strength<512 ? second_onset(offset,end) : 0;
        whole_start = offset;
        whole_end = end;
        whole_margin = margin();
        save_guess(&whole);
        if (!cut) {
            state = RESULT;
            reconsider();
            return;
        }
        split_stage = PREFIX;
        begin_match(offset,cut);
        /* Same starting sample, so every prefix feature is still valid. */
        feature_frame = frames;
    } else if (split_stage==TRY_LEFT || split_stage==TRY_RIGHT) {
        assess_cut(strength);
    } else if (split_stage==RECHECK) {
        /* The extension needs a decisive winner with no loss of strength.
         * Always restore the original boundaries for the next sound. */
        if (margin()>=96 && strength>=whole.strength)
            save_guess(&whole);
        restore_whole();
    } else if (split_stage==PAD_VOWEL) {
        if (margin()>=20 || strength>whole.strength)
            save_guess(&whole);
        restore_whole();
    } else if (split_stage==PREFIX) {
        save_guess(&prefix);
        split_stage = SUFFIX;
        begin_match(offset+frames+1,whole_end);
    } else {
        offset = whole_start;
        frames = whole_end-whole_start-1;
        if (prefix.strength>=128 && strength>=128 &&
            (int32_t)prefix.strength+strength > 2L*whole.strength-32) {
            /* Reuse the losing whole guess's slot for the second result. */
            save_guess(&whole);
            split_stage = SECOND_READY;
            show_guess(&prefix);
        } else {
            split_stage = WHOLE;
            show_guess(&whole);
            reconsider();
        }
    }
}

static void detect(void)
{
    Word i, end, loud, envelope, rms = level(&envelope);
    static U32 baseline;
    if (calibration) {
        if (calibration == 35)
            baseline = 0;
        baseline += rms;
        if (!--calibration) {
            noise = baseline * 256 / 35;
            /* Pick a fixed digital gain once per listening session.
             * A zero reading gives no useful evidence about mic level.
             * Compensate for truncation of the integer noise readings. */
            if (noise && noise < 5 * 256) {
                mic_shift = noise < 5 * 128 ? 2 : 1;
                noise = ((noise + 128) << mic_shift) - 128;
                last_in = sat((int32_t)last_in * (1 << mic_shift));
                last_out = sat((int32_t)last_out * (1 << mic_shift));
            }
        }
        return;
    }
    /* Count audio time after calibration. Don't let a single noisy
     * frame restart the clock before the onset has been confirmed. */
    if (idle_hops < IDLE_HOPS)
        ++idle_hops;
    loud = above(rms, 25, 27);
    if (state == WAITING) {
        if (!loud)
            noise = (noise * 19 + (U32)rms * 256 + 10) / 20;
        if (used == 14) {
            for (i = 0; i < 13; ++i) {
                copy_words((Word *)(pcm+i*HOP), (Word *)(pcm+(i+1)*HOP), HOP);
                work->levels[i] = work->levels[i+1];
                work->peaks[i] = work->peaks[i+1];
                work->envelope[i] = work->envelope[i+1];
            }
            --used;
        }
        hot = loud ? hot + 1 : 0;
        /* Require one extra 10 ms block when the absolute gate is reduced. */
        if (hot >= (noise < 6 * 256 ? 3 : 2))
            state = HEARING;
    }
    if (used < MAX_FRAME + 1) {
        work->levels[used] = rms;
        work->peaks[used] = clipped;
        work->envelope[used] = envelope;
        copy_words((Word *)(pcm + used * HOP), (Word *)work->block, HOP);
        ++used;
    } else if (loud) {
        state = TOO_LONG;
        return;
    }
    if (state == WAITING)
        return;
    quiet = above(rms, 18, 19) ? 0 : quiet + 1;
    if (!quiet)
        idle_hops = 0;
    /* Short sounds may contain a pause before a final consonant. Allow
     * a faster ending after 250 ms beyond the 14-block pre-roll, but
     * keep a fading vowel while it remains above the local noise floor. */
    if (quiet>=6 && used<MAX_FRAME && used>=14+25+quiet &&
        envelope>rms && above(rms,7,11))
        quiet=5;
    if (quiet < (used >= 14 + 25 + quiet ? 6 : 13)) {
        carry = split_point();
        if (!carry)
            return;
    }
    offset = 0;
    end = carry ? carry : used;
    while (offset+1 < end && (!above(work->levels[offset],12,16) || !above(work->levels[offset+1],12,16)))
        offset++;
    while (end > offset+1 && (!above(work->levels[end-1],12,16) || !above(work->levels[end-2],12,16)))
        --end;
    for (i = offset, clipped = 0; i < end; ++i)
        clipped += work->peaks[i];
    if (end - offset < 9 || clipped > 8) {
        state = clipped > 8 ? TOO_LOUD : TOO_SHORT;
        return;
    }
    begin_match(offset,end);
}

static int16_t high_pass(int16_t sample)
{
    int32_t sum = ((int32_t)sample - last_in) * 15529 + (int32_t)last_out * 14674;
    last_in = sample;
    last_out = sat((sum + 8192) >> 14);
    return last_out;
}

/* Use the complete 10 ms detector block for peak lookahead. The matcher
 * runs only between blocks, so its 32-bit scratch space is free here.
 * Attack within this block and restore at most 1/16 gain per block. */
static void limit_block(void)
{
    Word i, limit = UNITY_Q12;
    int32_t peak = 0;
    for (i = 0; i < HOP; ++i) {
        int32_t v = prepared[i];
        if (v < 0)
            v = -v;
        if (v > peak)
            peak = v;
    }
    if (peak > PEAK_LIMIT)
        limit = (Word)((U32)PEAK_LIMIT * UNITY_Q12 / (U32)peak);
    if (limit > limit_q12 + UNITY_Q12 / 16)
        limit = limit_q12 + UNITY_Q12 / 16;
    limit_q12 = limit;
    for (i = 0; i < HOP; ++i) {
        int32_t v = prepared[i];
        if (limit < UNITY_Q12)
            v = (v * limit + 2048) >> 12;
        work->block[i] = high_pass((int16_t)v);
    }
}

static void decimated_sample(int32_t sum)
{
    /* Detect input overload before gain. Keep boost headroom until
     * the block is full. Only the recognizer sees these samples. */
    if (sum >= 32760L * 16384 || sum <= -32760L * 16384)
        ++clipped;
    prepared[filled++] = (sum + (8192 >> mic_shift)) >> (14 - mic_shift);
}

static void decimate_pair(void)
{
    int32_t a = 0, b = 0;
    Word i, start;
    const int16_t *x, *y;
    const __onchip int16_t *w = fir;
    /* Two consecutive 8 kHz outputs share each tap on the two MACs.
     * HOP is even, so detection runs at exactly the same sample. */
    start = head + FIR_HISTORY - FIR_DELAY - LEN(fir) - FIR_STEP;
    if (start >= FIR_HISTORY)
        start -= FIR_HISTORY;
    x = history + start;
    y = x + FIR_STEP;
    for (i = 0; i < LEN(fir); ++i) {
        a += (int32_t)*x++ * *w;
        b += (int32_t)*y++ * *w++;
    }
    decimated_sample(a);
    decimated_sample(b);
    if (filled == HOP) {
        limit_block();
        filled = 0;
        detect();
        clipped = 0;
    }
}

/* A half DMA block can end mid-pair, and a match can start mid-block.
 * Keep the remainder of the pair and return the exact number consumed.
 * Mirror the 240-sample ring for contiguous access across wrap. */
Word feed_48k(const int16_t *mono, Word count)
{
    Word done = 0;
    while (done < count) {
        Word i, n = FIR_PAIR_INPUT - phase;
        int16_t *dst = history + head, *mirror = dst + FIR_HISTORY;
        if (n > count - done)
            n = count - done;
        if (mono) {
            for (i = 0; i < n; ++i)
                *dst++ = *mirror++ = *mono++;
        } else {
            for (i = 0; i < n; ++i)
                *dst++ = *mirror++ = 0;
        }
        done += n;
        head += n;
        if (head == FIR_HISTORY)
            head = 0;
        phase += n;
        if (phase == FIR_PAIR_INPUT) {
            phase = 0;
            decimate_pair();
            if (state >= MATCHING)
                break;
        }
    }
    return done;
}

void next_voice(void)
{
    Word i;
    if (split_stage==SECOND_READY) {
        state = MATCHING;
        return;
    }
    /* Preserve the lookahead and its trailing quiet count while the
     * completed prefix is matched. FIR and noise state stay continuous. */
    /* A normal pause following a longer sound should not turn on the
     * more aggressive joined-vowel splitter for the next character. */
    rapid = carry && state==RESULT && (frames<=30 || carry<=offset+frames+3);
    if (carry) {
        /* Adjacent vowels have no clean break. Retain the last 10 ms
         * at a voiced dip as context for the next character too. */
        if (rapid && carry>=8 && carry+8<=used && vowel_dip(carry))
            --carry;
        used -= carry;
        for (i=0; i<used; ++i) {
            copy_words((Word *)(pcm+i*HOP), (Word *)(pcm+(carry+i)*HOP), HOP);
            work->levels[i] = work->levels[carry+i];
            work->peaks[i] = work->peaks[carry+i];
            work->envelope[i] = work->envelope[carry+i];
            if (!(i & 7))
                service_audio();
        }
        carry = 0;
        state = HEARING;
        return;
    }
    hot = quiet = used = clipped = 0;
    state = WAITING;
}

static U32 distance(Word m)
{
    Word i, j, k, n = frames;
    U32 *prev = work->rows[0], *curr = work->rows[1], *swap;
    /* MAX_FRAME squared is 14,400. Keep drift in a native DSP word
     * and stream neighboring costs through the two rows. */
    int16_t width = (int16_t)(((int32_t)n * m * 22) / 100 + n + m);
    Word *ends = 0;
    if (split_stage==ALIGN_LEFT || split_stage==ALIGN_RIGHT) {
        ends = work->ends[split_stage==ALIGN_RIGHT];
        /* Unknown endpoint. Do not force the alignment to follow the
         * diagonal of the full utterance. Limit stretches to 2:1. */
        width = 32767;
        if (n>2*m)
            n=2*m;
    }
    prev[0] = 0;
    for (j = 1; j <= m; ++j)
        prev[j] = MAX32;
    for (i = 1; i <= n; ++i) {
        int16_t drift = (int16_t)(i*m);
        const int16_t *sample = work->features[i-1];
        int16_t (*ref)[ORDER] = work->reference;
        U32 *dst = curr, *src = prev;
        U32 left = MAX32;
        if (split_stage==ALIGN_RIGHT)
            sample = work->features[frames-i];
        *dst++ = left;
        for (j = 1; j <= m; ++j) {
            U32 cost = 0, path;
            drift -= (int16_t)n;
            if (drift > width || drift < -width) {
                left = MAX32;
            } else {
                const int16_t *x = sample, *r = *ref;
                for (k = 0; k < ORDER; ++k) {
                    int16_t d = *x++ - *r++;
                    cost += (int32_t)d*d;
                }
                path = src[1] < left ? src[1] : left;
                if (*src < path && *src + cost < path)
                    path = *src + cost;
                left = path == MAX32 ? MAX32 : path + cost;
            }
            ++ref;
            ++src;
        *dst++ = left;
        }
        swap = prev;
        prev = curr;
        curr = swap;
        /* One frame spans two 10 ms hops. Each half needs at least
         * 15 frames, so the other side has frames+1-i available. */
        if (ends && i*2>=m && i>=15 && i+14<=frames &&
            prev[m] < (U32)ends[i]*(i+m))
            ends[i] = (Word)(prev[m]/(i+m));
        if (!(i & 1))
            service_audio();
    }
    return prev[m] / (n+m);
}

/* Match the beginning and end of the same utterance, keeping the best
 * path to each possible endpoint. The left and right windows share
 * one spectral frame, or 20 ms of PCM. No silence is required. */
static void choose_join(void)
{
    Word k, cut=0;
    U32 score=MAX32;
    for (k=15; k+15<=frames+1; ++k) {
        Word a=work->ends[0][k], b=work->ends[1][frames+1-k];
        if (a!=0xffff && b!=0xffff && (U32)a+b<score) {
            score=(U32)a+b;
            cut=whole_start+k;
        }
    }
    best_path = score;
    /* Try the template boundary first. Retain the strongest energy
     * dip as an independent alternative when the two disagree. */
    if (cut && cut!=boundary) {
        alternate = boundary;
        boundary = cut;
    }
    if (!boundary) {
        restore_whole();
        return;
    }
    pair_score = -100000L;
    attempt = 0;
    try_cut();
}

/* LP64 stores 10 Q5 coefficients in four words. Each pair stores two
 * 7-bit and three 6-bit differences from per-column minima. */
enum { LP_TAG = 2 + SYMBOL_COUNT, LP_BASE = LP_TAG + 2, TEMPLATE_WORDS = 4 };
static void unpack_frame(const Word *p, int16_t *dst)
{
    const Word *base = voice_model + LP_BASE;
    Word i;
    for (i=0; i<2; ++i, p+=2) {
        Word hi=p[0], lo=p[1], a=2*i, b=4+3*i;
        dst[a]   = (int16_t)(base[a]   + (hi >> 9)) - 128;
        dst[a+1] = (int16_t)(base[a+1] + ((hi >> 2) & 127)) - 128;
        dst[b]   = (int16_t)(base[b]   + (((hi & 3) << 4) | (lo >> 12))) - 128;
        dst[b+1] = (int16_t)(base[b+1] + ((lo >> 6) & 63)) - 128;
        dst[b+2] = (int16_t)(base[b+2] + (lo & 63)) - 128;
    }
}

/* Bound foreground work to one frame or one template before servicing keys. */
static void advance_match(void)
{
    Word i, m;
    U32 d;
    if (work->net.leading) {
        Acoustic *net=&work->net;
        Word n=net->leading-1;
        if (n<4) {
            Word shift=window_input(pcm+(offset-4+n)*HOP,0);
            acoustic_frame(net->lead[n],windowed,shift);
            ++net->leading;
            return;
        }
        acoustic_lead_vote(net,best);
        resolve_match();
        return;
    }
    if (split_stage==FIND_DIP) {
        find_dip();
        return;
    }
    if (split_stage==FIND_EDGE) {
        /* Skip up to eight non-hissing hops without another UI cycle. */
        for (i=0; i<8 && scan_at+12<retry_end && !hiss(scan_at); ++i)
            ++scan_at;
        find_edge();
        return;
    }
    if (split_stage==SECOND_READY) {
        split_stage = WHOLE;
        show_guess(&whole);
        return;
    }
    if (feature_frame < frames) {
        if (split_stage==SUFFIX && feature_frame) {
            /* Only the suffix's first frame has a new pre-emphasis seed.
             * Copy forward from the untouched rows of the whole match. */
            Word src = offset - whole_start + feature_frame;
            memcpy(work->features[feature_frame], work->features[src],
                   sizeof work->features[0]);
            memcpy(work->net.bands[feature_frame], work->net.bands[src],
                   sizeof work->net.bands[0]);
        } else
            frame(pcm + (offset+feature_frame)*HOP, work->features[feature_frame]);
        ++feature_frame;
        if (split_stage==ALIGN_LEFT)
            work->ends[0][feature_frame]=work->ends[1][feature_frame]=0xffff;
        return;
    }
    /* Alignment considers the whole vocabulary. Only the subsequent
     * character matches use the neural shortlist. */
    if (feature_frame==frames && split_stage!=ALIGN_LEFT &&
        split_stage!=ALIGN_RIGHT) {
        acoustic_start(&work->net, frames);
        ++feature_frame;
        return;
    }
    if (feature_frame==frames+1) {
        if (acoustic_step(&work->net)) {
            symbol=work->net.choice[0];
            ++feature_frame;
        }
        return;
    }
    if (!index) {
        index = voice_model[symbol+2];
        first = second = MAX32;
    }
    m = voice_model[index++];
    if (m) {
        for (i = 0; i < m; ++i) {
            Word row=i;
            if (split_stage==ALIGN_RIGHT)
                row=m-1-i;
            unpack_frame(voice_model+index, work->reference[row]);
            index += TEMPLATE_WORDS;
        }
        d = distance(m);
        if (split_stage==ALIGN_LEFT || split_stage==ALIGN_RIGHT) {
            /* Yield after each template, even between directions. */
            if (voice_model[index])
                return;
            index = 0;
            if (++symbol==SYMBOL_COUNT) {
                symbol = 0;
                if (split_stage==ALIGN_LEFT)
                    split_stage = ALIGN_RIGHT;
                else
                    choose_join();
            }
            return;
        }
        if (d < first) {
            second = first;
            first = d;
        } else if (d < second)
            second = d;
        return;
    }
    index = 0;
    d = second == MAX32 ? first : (first+second)/2;
    work->net.cost[work->net.current++]=d;
    if (work->net.current==PICKS) {
        near_count=acoustic_rank(&work->net,best,&check_word);
        /* Only use pre-roll from an intact sound, never the preceding
         * member of a split pair. Leave the usual vote if unavailable. */
        if (work->net.leading && offset>=4 &&
            (split_stage==WHOLE || split_stage==RECHECK || split_stage==PAD_VOWEL)) {
            /* A muted or missing lead-in can mimic a stop consonant.
             * Require four measurable detector blocks before voting. */
            for (i=offset-4; i<offset && work->levels[i]; ++i) {}
            if (i==offset)
                return;
        }
        work->net.leading=0;
        resolve_match();
    } else
        symbol=work->net.choice[work->net.current];
}

static void match_and_retry(void)
{
    Word previous=split_stage, end;
    advance_match();
    /* Recheck a single uncertain result once. Recover up to 30 ms of
     * its trailing consonant, never crossing into the next sound.
     * The existing vowel retry and both halves of a pair are final. */
    if (state!=RESULT || split_stage!=WHOLE || !check_word ||
        previous==RECHECK || previous==PAD_VOWEL || previous==SECOND_READY ||
        (!rapid && !carry) || whole_end>=retry_end)
        return;
    end=whole_end+3;
    split_stage=RECHECK;
    begin_match(whole_start, end<retry_end ? end : retry_end);
}

void match_step(void)
{
    match_and_retry();
    if (state==RESULT && work->net.promote) {
        Word at=work->net.promote, id=best[at];
        while (at) {
            best[at]=best[at-1];
            --at;
        }
        best[0]=id;
        check_word=1;
        if (near_count<2)
            near_count=2;
    }
}

Word valid_model(void)
{
    Word i, k, n, end = voice_model[1];
    Word count = voice_model[0];
    U32 at = 2u + count;
    if (count!=SYMBOL_COUNT || end < LP_BASE+ORDER ||
        voice_model[LP_TAG]!=0x4c50 || voice_model[LP_TAG+1]!=0x3634)
        return 0;
    for (i=0; i<ORDER; ++i)
        if (voice_model[LP_BASE+i] > 255)
            return 0;
    at = LP_BASE+ORDER;
    if ((count != SYMBOL_COUNT && count != DIGIT_COUNT) || end > 0xf000)
        return 0;
    for (i = 0; i < count; ++i) {
        if (voice_model[2+i] != at)
            return 0;
        for (k = 0; ; ++k) {
            if (at >= end)
                return 0;
            n = voice_model[at++];
            if (!n)
                break;
            if (k >= 5 || n < 8 || n > MAX_FRAME)
                return 0;
            at += n*TEMPLATE_WORDS;
        }
        if (!k)
            return 0;
    }
    return at == end;
}
