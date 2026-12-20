/* SPDX-License-Identifier: MIT */
#include "system.h"
#include <string.h>
volatile Word backlight, checksums, debug_info, four_track, wavpack;
volatile Word jack_type[2];
volatile Word auto_cleanup, keep_pitch, battery_saver, link_inputs, clip_leds, force_split_4gb;
volatile Word focus, choice, choice_four, choice_wv;
volatile Word browser, cursor, count, absent, mounted, unsupported;
volatile Word volume, output_on, ticks;
Word alert_minutes, contrast, stamina, stamina_position;
Word profile, source, gains[SOURCE_COUNT], battery, power_key;
Word sd_status, sd_command, sd_reply, sd_retries;
U32 sd_lba, last_lba;

Word card_range(U32 lba, U32 count)
{
    /* Zero means identification has not completed. Never add past the end. */
    return last_lba && count && lba <= last_lba && count - 1 <= last_lba - lba;
}

U32 divide(U32 n, U32 d)
{
    /* Preserve saturation for zero divisors, including 0/0. */
    return d ? n / d : MAX32;
}
/* NOR keeps the rate and the user's WAV depth in profile. Only the
 * recording path overrides that low bit. Playback uses the file header. */
Word recording_profile(void)
{
    return !four_track && wavpack == WV_LOSSY ? profile | 1 : profile;
}
U32 rate(Word fmt)
{
    if (fmt < 2)
        return 44100UL;
    if (fmt < 4)
        return 48000UL;
    return 96000UL;
}
/* Fill an exact-width decimal field without touching its suffix.
 * The returned pointer skips leading zeroes but always keeps one digit. */
char *decimal_field(char *out, Word width, Word value)
{
    Word i = width;
    while (i) {
        Word q = value / 10;
        out[--i] = '0' + (value - q * 10);
        value = q;
    }
    while (width > 1 && *out == '0') {
        ++out;
        --width;
    }
    return out;
}
/* Display and report writers consume these ten digits from the end. */
Word decimal_reversed(char *digits, U32 value, Word minimum)
{
    Word n = 0;
    do {
        U32 q = divide(value, 10);
        digits[n++] = '0' + (Word)(value - q * 10);
        value = q;
    } while (value || n < minimum);
    return n;
}
void clear_words(Word *p, Word n)
{
    memset(p, 0, n * sizeof *p);
}
void copy_words(Word *p, const Word *q, Word n)
{
    memcpy(p, q, n * sizeof *p);
}

/* Called only while the PCM queue is idle. Probe a different location
 * per bank and check for both missing RAM and aliased address lines. */
Word memory_ok(void)
{
    Word i, saved[SLOTS], ok = 1;
    for (i = 0; i < SLOTS; i++)
        saved[i] = *(volatile Word *)slot(i);
    for (i = 0; i < SLOTS; i++)
        *(volatile Word *)slot(i) = 0xa500 + i;
    for (i = 0; i < SLOTS; i++)
        if (*(volatile Word *)slot(i) != 0xa500 + i)
            ok = 0;
    for (i = 0; i < SLOTS; i++)
        *(volatile Word *)slot(i) = saved[i];
    return ok;
}
