/* SPDX-License-Identifier: MIT */
#include "fat_internal.h"

/* Only scan_takes uses reserved, after encoding or speech has finished.
 * The live background walk never enumerates take numbers. */
#pragma DATA_SECTION(reserved, ".take_scratch")
static Word reserved[625];
#pragma DATA_SECTION(takes, ".media_index")
static Word takes[625];
static Word requested, parts[7], duplicates;
static U32 part_sectors;
Word take_wv, take_parts;

static void index_part(const Word *buf, Word off, Word size_high)
{
    char stem[12];
    Word k, d, wv = match(buf, off + 8, "WV ");
    U32 size;
    name_take(stem, requested, 0, "WAV");
    stem[5] = 0;
    if (!match(buf, off, stem) || (!wv && !match(buf, off + 8, "WAV")))
        return;
    k = 0;
    if (octet(buf, off + 5) == '_') {
        k = octet(buf, off + 6) - '0';
        d = octet(buf, off + 7);
        if (!k || k > 9)
            return;
        if (d != ' ') {
            if (d < '0' || d > '9')
                return;
            k = k * 10 + d - '0';
        }
    } else if (!match(buf, off + 5, "   "))
        return;
    if (take_wv != 2 && take_wv != wv)
        duplicates = 1;
    take_wv = wv;
    if (parts[k >> 4] & (1u << (k & 15)))
        duplicates = 1;
    parts[k >> 4] |= 1u << (k & 15);
    size = little(buf, off + 28);
    U32 sectors = ((U32)size_high << 23) + (size >> 9) + !!(size & 511);
    if (sectors > MAX32 - part_sectors)
        duplicates = 1;
    else
        part_sectors += sectors;
}
static void index_take(const Word *buf, Word off, Word playable)
{
    Word i, d, id = 0;
    if (octet(buf, off) != 'T')
        return;
    for (i = 1; i <= 4; i++) {
        d = octet(buf, off + i);
        if (d < '0' || d > '9')
            return;
        id = id * 10 + d - '0';
    }
    if (!id)
        return;
    reserved[id >> 4] |= 1u << (id & 15);
    if (playable && (match(buf, off + 5, "   WAV") || match(buf, off + 5, "   WV ")) &&
        !(takes[id >> 4] & (1u << (id & 15)))) {
        takes[id >> 4] |= 1u << (id & 15);
        if (id > disk.last)
            disk.last = id;
        ++count;
    }
}
void reserve_take_name(const Word *buf)
{
    if (!requested)
        index_take(buf, 0, 0);
}
void index_audio_file(const Word *buf, Word off, Word size_high)
{
    if (requested)
        index_part(buf, off, size_high);
    else {
        index_take(buf, off, 1);
        if (disk.files < 65535u)
            ++disk.files;
    }
}
U32 take_sectors(Word id)
{
    Word i, gap = 0;
    if (!id || !disk.dir)
        return 0;
    take_parts = 0;
    requested = id;
    take_wv = 2;
    part_sectors = 0;
    duplicates = 0;
    clear_words(parts, LEN(parts));
    enumerate_takes();
    requested = 0;
    for (i = 0; i < 100; i++) {
        if (parts[i >> 4] & (1u << (i & 15))) {
            ++take_parts;
            if (gap)
                return 0;
        } else
            gap = 1;
    }
    return !io_error && !cancelled && !duplicates && (parts[0] & 1) ? part_sectors : 0;
}
/* Resolve reserved numbers once per directory scan, outside the LCD loop. */
static Word next_take(void)
{
    Word i = disk.last, n;
    for (n = 0; n < 9999; n++) {
        i = i == 9999 ? 1 : i + 1;
        if (!(reserved[i >> 4] & (1u << (i & 15))))
            return i;
    }
    return 0;
}
Word scan_takes(void)
{
    count = disk.last = disk.files = 0;
    clear_words(takes, LEN(takes));
    clear_words(reserved, LEN(reserved));
    if (disk.dir)
        enumerate_takes();
    disk.next_take = io_error || cancelled ? 0 : next_take();
    return !io_error && !cancelled;
}
Word take_at(Word index)
{
    Word i;
    for (i = 1; i <= 9999; i++)
        if (takes[i >> 4] & (1u << (i & 15))) {
            if (!index)
                return i;
            --index;
        }
    return 0;
}
void name_take(char *s, Word id, Word part, const char *ext)
{
    Word i;
    s[0] = 'T';
    decimal_field(s + 1, 4, id);
    s[5] = s[6] = s[7] = ' ';
    if (part) {
        s[5] = '_';
        i = 6;
        if (part >= 10) {
            Word q = (Word)divide(part, 10);
            s[i++] = '0' + q;
            part -= q * 10;
        }
        s[i] = '0' + part;
    }
    for (i = 0; i < 3; i++)
        s[8 + i] = ext[i];
    s[11] = 0;
}
void name_audio(char *s, Word id, Word part, Word wv)
{
    name_take(s, id, part, wv ? "WV " : "WAV");
}
