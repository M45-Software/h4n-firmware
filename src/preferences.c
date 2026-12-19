/* SPDX-License-Identifier: MIT */
#include "preferences.h"
#include "audio.h"

Word nor_vendor, nor_device, preferred_folder;
const char *nor_problem;
static Word failed_save;
static void import_stock(void);
static Word access_mode, active, loaded, saved_flags, saved_timing;
typedef struct {
    Word used, last, generation;
} Journal;
static Journal banks[2];
enum { RECORD = 8, SCHEMA = 3, COMMIT = 0x5341 };
#define EMPTY 0xffffu

static Word preference_flags(void)
{
    return (backlight & 1) | (profile << 1) | (checksums << 8) | (debug_info << 9) |
           (four_track << 10) | (wavpack << 11) |
           (!auto_cleanup << 13) | (!keep_pitch << 14) | (battery_saver ? 0 : 0x8000u);
}
static Word valid_flags(Word flags)
{
    Word type = (flags >> 11) & 3;
    return !(flags & 0xf0) && type <= WV_LOSSY && !(type && (flags & 0x400)) &&
           (flags & 15) <= 11;
}
static void apply_flags(Word flags)
{
    profile = (flags >> 1) & 7;
    checksums = (flags >> 8) & 1;
    debug_info = (flags >> 9) & 1;
    four_track = (flags >> 10) & 1;
    /* A retired lossless preference must never silently select lossy. */
    wavpack = ((flags >> 11) & 3) == WV_LOSSY ? WV_LOSSY : STANDARD_PCM;
    auto_cleanup = !(flags & 0x2000);
    keep_pitch = !(flags & 0x4000);
    battery_saver = !(flags & 0x8000u);
}

/* The high byte of the schema word is a CRC-covered generation.
 * 0 (including legacy records) and 2 live in the original sector,
 * 1 and 3 in the alternate. Two valid banks are always consecutive. */
static Word version_ok(Word v, Word bank)
{
    return v <= 3 ? v && !bank :
           (v & 0xfcff) == SCHEMA && ((v >> 8) & 1) == bank;
}
static Word valid_record(const Word *r, Word bank)
{
    Word minutes = r[4] & 255;
    Word folder = (r[3] >> 4) & 15, schema = r[2] & 255;
    return r[0] == 0x4834 && r[1] == 0x4e50 && version_ok(r[2], bank) &&
           (schema == SCHEMA || !(r[3] & 0xe000)) &&
           (schema == 1 ? !folder && !(r[3] & 0x1800) : folder <= LAST_FOLDER) &&
           valid_flags(r[3] & 0xff0f) &&
           minutes && minutes <= ALERT_MAX && (r[4] >> 8) <= (schema == SCHEMA ? 2 : 0) &&
           r[7] == COMMIT &&
           crc_words(0, r, 5) == (((U32)r[5] << 16) | r[6]);
}
static Word read_record(Word bank, Word pos, Word *r)
{
    Word i, used = 0;
    for (i = 0; i < RECORD; ++i) {
        r[i] = nor_read(bank, pos + i);
        if (r[i] != EMPTY)
            used = 1;
    }
    return used;
}
static void lock_layout(void)
{
    nor_problem = "NOR layout";
    access_mode = NOR_READ_ONLY;
}
static Word scan_bank(Word bank)
{
    Journal *j = &banks[bank];
    Word pos, r[RECORD], committed = 0, seen = EMPTY;
    j->last = j->used = 0;
    j->generation = EMPTY;
    for (pos = 0; pos < PREF_WORDS; pos += RECORD) {
        if (!read_record(bank, pos, r))
            continue;
        /* Skip interrupted slots, but never reclaim unknown contents. */
        if (pos != j->used || r[0] != 0x4834 || (r[1] != EMPTY && r[1] != 0x4e50) ||
            (r[2] != EMPTY && (r[1] == EMPTY || !version_ok(r[2], bank) ||
             (seen != EMPTY && seen != (r[2] >> 8)))) ||
            (r[2] == EMPTY && r[3] != EMPTY) || (r[3] == EMPTY && r[4] != EMPTY) ||
            (r[4] == EMPTY && (r[5] != EMPTY || r[6] != EMPTY || r[7] != EMPTY)))
            lock_layout();
        if (r[2] != EMPTY)
            seen = r[2] >> 8;
        j->used = pos + RECORD;
        if (r[7] == COMMIT)
            committed = 1;
        if (valid_record(r, bank)) {
            j->last = j->used;
            j->generation = r[2] >> 8;
        }
    }
    return committed;
}
static Word successor(Word generation)
{
    return (generation + 1) & 3;
}
void preferences_init(void)
{
    Word committed, r[RECORD];
    active = loaded = failed_save = preferred_folder = 0;
    auto_cleanup = keep_pitch = battery_saver = 1;
    nor_problem = 0;
    access_mode = nor_probe();
    if (!access_mode)
        return;
    committed = scan_bank(0);
    committed |= scan_bank(1);
    if (banks[1].last && (!banks[0].last ||
        successor(banks[0].generation) == banks[1].generation))
        active = 1;
    if (banks[active].last) {
        read_record(active, banks[active].last - RECORD, r);
        if (!valid_record(r, active)) {
            lock_layout();
            return;
        }
        loaded = 1;
        saved_flags = r[3];
        saved_timing = r[4];
        apply_flags(saved_flags);
        preferred_folder = (saved_flags >> 4) & 15;
        alert_minutes = saved_timing & 255;
        backlight = ((saved_timing >> 8) << 1) | (saved_flags & 1);
    } else if (!committed && access_mode == NOR_APPEND)
        import_stock();
}
Word preferences_loaded(void)
{
    return loaded;
}
const char *preferences_status(void)
{
    if (failed_save)
        return "NOR error";
    if (access_mode != NOR_APPEND)
        return nor_problem ? nor_problem : (access_mode ? "NOR locked" : "NOR offline");
    return loaded ? "NOR" : "NOR empty";
}
Word preferences_save(void)
{
    Word r[RECORD], i, pos, flags, bank = active, generation, recycle = 0;
    /* Retain the legacy Off/On flag. Store the two higher bits in the
     * unused high byte of the CRC-covered alert interval. */
    Word timing = alert_minutes | ((backlight >> 1) << 8);
    U32 crc;
    if (mode != MONITOR && mode != SILENT)
        return 0;
    if (preferred_folder > LAST_FOLDER || backlight >= LIGHT_COUNT || alert_minutes > ALERT_MAX)
        return 0;
    flags = preference_flags();
    if (wavpack == WV_LOSSLESS || !valid_flags(flags))
        return 0;
    flags |= preferred_folder << 4;
    if (loaded && saved_flags == flags && saved_timing == timing)
        return 1;
    if (failed_save || access_mode != NOR_APPEND)
        return 0;
    generation = loaded ? banks[bank].generation : 0;
    pos = banks[bank].used;
    if (pos == PREF_WORDS) {
        Word previous[RECORD];
        /* Recheck the surviving record and the target before any erase.
         * A failed first append into a fresh bank consumes its slot. */
        if (!loaded || !read_record(bank, banks[bank].last - RECORD, previous) ||
            !valid_record(previous, bank) || (previous[2] >> 8) != generation ||
            previous[3] != saved_flags || previous[4] != saved_timing)
            goto failed;
        bank ^= 1;
        scan_bank(bank);
        if (access_mode != NOR_APPEND)
            goto failed;
        if (banks[bank].last) {
            if (successor(banks[bank].generation) != generation || banks[bank].used != PREF_WORDS)
                goto failed;
            recycle = 1;
            pos = 0;
        } else {
            pos = banks[bank].used;
            if (pos == PREF_WORDS)
                goto failed;
        }
        generation = successor(generation);
    }
    r[0] = 0x4834;
    r[1] = 0x4e50;
    r[2] = SCHEMA | (generation << 8);
    r[3] = flags;
    r[4] = timing;
    crc = crc_words(0, r, 5);
    r[5] = (Word)(crc >> 16);
    r[6] = (Word)crc;
    r[7] = COMMIT;
    if (!valid_record(r, bank))
        return 0;
    if (recycle && !nor_erase(bank))
        goto failed;
    for (i = 0; i < RECORD; ++i)
        if (nor_read(bank, pos + i) != EMPTY)
            goto failed;
    for (i = 0; i < RECORD; ++i) {
        if (r[i] != EMPTY && !nor_program(bank, pos + i, r[i]))
            goto failed;
        if (nor_read(bank, pos + i) != r[i])
            goto failed;
    }
    for (i = 0; i < RECORD; ++i)
        if (nor_read(bank, pos + i) != r[i])
            goto failed;
    active = bank;
    banks[bank].used = banks[bank].last = pos + RECORD;
    banks[bank].generation = generation;
    saved_flags = r[3];
    saved_timing = r[4];
    loaded = 1;
    return 1;
failed:
    failed_save = 1;
    access_mode = NOR_READ_ONLY;
    return 0;
}

/* System 1.90 copies words 1..0xf71 to RAM at 0x6ca804. The generation
 * is written last. Select the same copy as the stock loader, including
 * the transient two-valid-copies state and the 3 -> 1 wrap. */
static void import_stock(void)
{
    Word a = stock_word(0, 0), b = stock_word(1, 0);
    Word bank, mode_id, lamp, speed, depth;
    if (a < 1 || a > 3)
        a = 0;
    if (b < 1 || b > 3)
        b = 0;
    if (!a && !b)
        return;
    bank = !a || (b && a != (b == 3 ? 1 : b + 1));
    mode_id = stock_word(bank, 2);
    lamp = stock_word(bank, 0x115);
    /* Only fixed off and on have direct equivalents. */
    if (lamp <= 1)
        backlight = lamp;
    if (mode_id == 2) {
        four_track = 1;
        speed = stock_word(bank, 0x11b);
        depth = stock_word(bank, 0x11c);
    } else if (mode_id == 1 && stock_word(bank, 0x117) == 0) {
        speed = stock_word(bank, 0x118);
        depth = stock_word(bank, 0x119);
    } else {
        return;
    }
    if (speed <= (four_track ? 1 : 2) && depth <= 1)
        profile = 2 * speed + depth;
}
