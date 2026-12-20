/* SPDX-License-Identifier: MIT */
#include "preferences.h"
#include "audio.h"

Word nor_vendor, nor_device, preferred_folder;
const char *nor_problem;
static Word failed_save, saved_header;
static Word pending, first_change, last_change;
enum { WAITING = 1, OVERDUE };
enum { QUIET_MS = 10000, MAX_WAIT_MS = 30000 };
static void import_stock(void);
static Word access_mode, active, loaded, saved_flags, saved_timing;
typedef struct {
    Word used, last, generation;
} Journal;
static Journal banks[2];
enum { RECORD = 8, SCHEMA = 4, COMMIT = 0x5341, LINK_FLAG = 0x400, CONTRAST_MASK = 0x3800 };
#define EMPTY 0xffffu
#define VERSION_MASK 0x001fu
/* Schemas 5–13 retain the existing records and pack the two jack
 * selectors in base 3 when the 4 GB compatibility option is set. */
#define SPLIT_SCHEMA_FIRST 5u
#define SPLIT_SCHEMA_LAST 13u
/* Use the extended header only for overrides. The low nibble then
 * stores two 2-bit selectors, leaving levels and generation intact. */
#define JACK_HEADER 0x10u
#define GENERATION_MASK 0x0300u
#define VOLUME_MASK 0x40f0u
/* Timing bit 15 selects a non-default clip policy. Only then is the
 * retired lossless bit in flags available to distinguish All from Off.
 * Decode before interpreting the file type, including STAMINA saves. */
#define CLIP_OVERRIDE 0x8000u
#define CLIP_ALL_FLAG 0x0800u
static Word audio_flags(Word flags, Word timing)
{
    return timing & CLIP_OVERRIDE ? flags & ~CLIP_ALL_FLAG : flags;
}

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

/* Schema 4 packs mic, input 1 and input 2 into bits 5..7, 10..12
 * and 13..15. Bits 8..9 are still the CRC-covered generation.
 * 0 (including legacy records) and 2 live in the original sector,
 * 1 and 3 in the alternate. Two valid banks are always consecutive. */
static Word version_ok(Word v, Word bank)
{
    Word version = v & VERSION_MASK;
    Word extended = version > JACK_HEADER && (version & 3) < JACK_COUNT &&
                    ((version >> 2) & 3) < JACK_COUNT;
    return ((v >> 8) & 1) == bank &&
           (extended || version == SCHEMA ||
            (version >= SPLIT_SCHEMA_FIRST && version <= SPLIT_SCHEMA_LAST) ||
            (v & ~GENERATION_MASK) == 3 || v == 1 || v == 2);
}
static Word valid_record(const Word *r, Word bank)
{
    Word folder = (r[3] >> 4) & 15, schema = r[2] & VERSION_MASK;
    /* Volume uses bits 4..7 and 14, unused in schemas 1..3. */
    Word t = schema >= SCHEMA ? r[4] & ~(VOLUME_MASK | CLIP_OVERRIDE) : r[4];
    Word minutes = t & 255;
    return r[0] == 0x4834 && r[1] == 0x4e50 && version_ok(r[2], bank) &&
           (schema >= 3 || !(r[3] & 0xe000)) &&
           (schema == 1 ? !folder && !(r[3] & 0x1800) : folder <= LAST_FOLDER) &&
           valid_flags(audio_flags(r[3], r[4]) & 0xff0f) &&
           minutes && minutes <= ALERT_MAX &&
           (schema >= 3 ? (t & ~(LINK_FLAG | CONTRAST_MASK)) < 0x300 : t < 0x100) &&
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
             (seen != EMPTY && seen != ((r[2] >> 8) & 3)))) ||
            (r[2] == EMPTY && r[3] != EMPTY) || (r[3] == EMPTY && r[4] != EMPTY) ||
            (r[4] == EMPTY && (r[5] != EMPTY || r[6] != EMPTY || r[7] != EMPTY)))
            lock_layout();
        if (r[2] != EMPTY)
            seen = (r[2] >> 8) & 3;
        j->used = pos + RECORD;
        if (r[7] == COMMIT)
            committed = 1;
        if (valid_record(r, bank)) {
            j->last = j->used;
            j->generation = (r[2] >> 8) & 3;
        }
    }
    return committed;
}
static Word successor(Word generation)
{
    return (generation + 1) & 3;
}
static void load_preferences(void)
{
    Word committed, r[RECORD];
    pending = active = loaded = failed_save = preferred_folder = 0;
    gains[SOURCE_MIC] = 5;
    gains[SOURCE_IN1] = gains[SOURCE_IN2] = 2;
    volume = 16;
    auto_cleanup = keep_pitch = battery_saver = 1;
    force_split_4gb = 0;
    clip_leds = CLIP_CHANNEL;
    link_inputs = 0;
    jack_type[0] = jack_type[1] = JACK_AUTO;
    contrast = CONTRAST_DEFAULT;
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
        saved_header = r[2];
        Word schema = saved_header & VERSION_MASK;
        if (schema >= SPLIT_SCHEMA_FIRST && schema <= SPLIT_SCHEMA_LAST) {
            Word selectors = schema - SPLIT_SCHEMA_FIRST;
            force_split_4gb = 1;
            jack_type[1] = selectors / 3;
            jack_type[0] = selectors % 3;
        } else if (saved_header & JACK_HEADER) {
            jack_type[0] = saved_header & 3;
            jack_type[1] = (saved_header >> 2) & 3;
        }
        if ((saved_header & VERSION_MASK) >= SCHEMA) {
            gains[SOURCE_MIC] = (saved_header >> 5) & 7;
            gains[SOURCE_IN1] = (saved_header >> 10) & 7;
            gains[SOURCE_IN2] = saved_header >> 13;
            volume = ((r[4] >> 4) & 15) | ((r[4] >> 10) & 16);
        }
        saved_flags = r[3];
        saved_timing = r[4];
        apply_flags(audio_flags(saved_flags, saved_timing));
        preferred_folder = (saved_flags >> 4) & 15;
        alert_minutes = saved_timing & 15;
        backlight = ((saved_timing >> 7) & 6) | (saved_flags & 1);
        link_inputs = !!(saved_timing & LINK_FLAG);
        if (saved_timing & CLIP_OVERRIDE)
            clip_leds = saved_flags & CLIP_ALL_FLAG ? CLIP_ALL : CLIP_OFF;
        contrast = 1 + (((saved_timing & CONTRAST_MASK) >> 11) ^ (CONTRAST_DEFAULT - 1));
    } else if (!committed && access_mode == NOR_APPEND)
        import_stock();
}
/* Preserve the normal recording preferences even on the first save
 * after stock import or an empty journal. No mode bit is persisted. */
static Word normal_recording;
/* Profile, checksum generation, track count and file type. */
#define STAMINA_OVERRIDES 0x1d0e
void preferences_init(void)
{
    load_preferences();
    if (stamina) {
        normal_recording = preference_flags() & STAMINA_OVERRIDES;
        profile = checksums = four_track = wavpack = 0;
    }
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
static Word write_preferences(void)
{
    Word r[RECORD], i, pos, flags, bank = active, generation, recycle = 0;
    /* Keep legacy Off/On in flags. Timing bits 8-9 extend backlight,
     * bit 10 links inputs. Encode contrast relative to the factory
     * index so zero bits 11-13 in older records retain level 5. */
    Word timing = alert_minutes | ((backlight >> 1) << 8) | (link_inputs ? LINK_FLAG : 0) |
                  (((contrast - 1u) ^ (CONTRAST_DEFAULT - 1)) << 11);
    Word version = force_split_4gb ? SPLIT_SCHEMA_FIRST + jack_type[0] + 3u * jack_type[1] :
                   (jack_type[0] || jack_type[1] ?
                    JACK_HEADER | jack_type[0] | (jack_type[1] << 2) : SCHEMA);
    Word header = version | (gains[SOURCE_MIC] << 5) |
                  (gains[SOURCE_IN1] << 10) | (gains[SOURCE_IN2] << 13);
    U32 crc;
    if (clip_leds != CLIP_CHANNEL)
        timing |= CLIP_OVERRIDE;
    timing |= ((volume & 15) << 4) | ((volume & 16) << 10);
    if (clip_leds >= CLIP_COUNT || preferred_folder > LAST_FOLDER || backlight >= LIGHT_COUNT || alert_minutes > ALERT_MAX ||
        jack_type[0] >= JACK_COUNT || jack_type[1] >= JACK_COUNT ||
        !contrast || contrast > CONTRAST_MAX || volume > 31 ||
        (gains[SOURCE_MIC] | gains[SOURCE_IN1] | gains[SOURCE_IN2]) > 7)
        return 0;
    flags = preference_flags();
    if (stamina)
        flags = (flags & ~STAMINA_OVERRIDES) | normal_recording;
    if (wavpack == WV_LOSSLESS || !valid_flags(flags))
        return 0;
    if (clip_leds == CLIP_ALL)
        flags |= CLIP_ALL_FLAG;
    flags |= preferred_folder << 4;
    if (loaded && (saved_header & ~GENERATION_MASK) == header &&
        saved_flags == flags && saved_timing == timing)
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
            !valid_record(previous, bank) || previous[2] != saved_header ||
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
    r[2] = header | (generation << 8);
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
    saved_header = r[2];
    saved_flags = r[3];
    saved_timing = r[4];
    loaded = 1;
    return 1;
failed:
    failed_save = 1;
    access_mode = NOR_READ_ONLY;
    return 0;
}

/* Only the foreground requests or commits. Keep sampling deadlines even
 * during long takes so a wrapped millisecond counter cannot undo expiry. */
void preferences_request(void)
{
    if (!pending) {
        first_change = ticks;
        pending = WAITING;
    }
    last_change = ticks;
}
Word preferences_service(Word policy)
{
    if (!pending)
        return 1;
    if (TICKS(first_change) >= MAX_WAIT_MS)
        pending = OVERDUE;
    if (policy == PREF_DEFER || (mode != MONITOR && mode != SILENT))
        return 1;
    if (policy != PREF_SHUTDOWN && pending == WAITING && TICKS(last_change) < QUIET_MS)
        return 1;
    pending = 0;
    return write_preferences();
}

/* System 1.90 copies words 1..0xf71 to RAM at 0x6ca804. The generation
 * is written last. Select the same copy as the stock loader, including
 * the transient two-valid-copies state and the 3 -> 1 wrap. */
static void import_stock(void)
{
    Word a = stock_word(0, 0), b = stock_word(1, 0);
    Word bank, mode_id, lamp, level, speed, depth;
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
    level = stock_word(bank, 0x116);
    if (level < CONTRAST_MAX)
        contrast = level + 1;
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
