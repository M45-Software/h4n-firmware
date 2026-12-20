/* SPDX-License-Identifier: MIT */
#include "exfat.h"
#include "fat_internal.h"
#include "record_stats.h"
#include <string.h>

/* One SD gateway and one primary FAT cache. No dirty data. A foreground
 * caller passes NULL for budget. A scan gets one device request per slice.
 * A null page with no error means the scan must yield. */
enum { BURST_FAT = 32, BANKS = 60, TAGS = BANKS * 128 / BURST_FAT, RECENT = 32 };
typedef char cache_fits[3584 + TAGS <= 4096 && 4096 + (2 * BURST_FAT + RECENT) * SECTOR <= INDEX_WORD &&
                        128UL * SECTOR <= WORD_ADDRESS(SLOT_BYTES) ? 1 : -1];
static U32 boot, first_fat, fat_length, span, base, foreground;
static U32 recent[RECENT];
static Word hand, recording, buffered;
enum { EMPTY, PRIMARY, MATCHED };
static Word wide, retain, pages, *line;
/* Like the metadata buffer, filled before use. */
#pragma DATA_SECTION(single, ".media_index")
#pragma DATA_ALIGN(single, 2)
static Word single[SECTOR];
static Word scratch, *tag;
static Word *tags(void) { return slot(2) + 3584; }
static Word *mirror_page(void) { return slot(2) + 4096 + BURST_FAT * SECTOR; }
static Word *recent_page(Word i) { return slot(2) + 4096 + (2 * BURST_FAT + i) * SECTOR; }

void scan_release(void)
{
    pages = wide = retain = 0;
    foreground = 0;
    hand = 0;
    memset(recent, 0, sizeof recent);
    if (scan_state < SCAN_DONE)
        scan_state = SCAN_PENDING;
}

Word media_volume(U32 start, U32 first, U32 length, Word copies)
{
    scan_release();
    recording = 0;
    boot = start;
    first_fat = first;
    fat_length = length;
    span = copies == 2 ? 2 * length : length;
    /* Slot 2 is reserved even on exFAT and with FAT32 cleanup off.
     * Only the idle FAT cache needs the rest of the audio queue. */
    buffered = length && memory_ok();
    return buffered;
}

/* Includes final checkpoints and sidecars after the ADC stops. */
void media_recording(Word active)
{
    recording = active;
}

/* The recorder borrows idle PCM slots only while monitoring. When a
 * very large cleanup plan spills into bank 7, release the retained
 * blocks before a plan can overwrite them. */
void media_expand(void)
{
    if (!wide) {
        pages = 0;
        wide = 1;
        retain = disk.clusters <= SCAN_CLUSTERS - 2;
        clear_words(tags(), TAGS);
    } else if (mode == MONITOR && !retain && disk.clusters <= SCAN_CLUSTERS - 2) {
        pages = foreground = 0;
        retain = 1;
        clear_words(tags(), TAGS);
    }
}
void media_trim(void)
{
    if (retain) {
        retain = 0;
        pages = 0;
    }
}

static Word transfer(U32 a, Word *p, Word n, Word write)
{
    if (io_error || absent || !card_range(a, n) ||
        n > sd_limit(write) || (n > BURST && p != slot(0) && p != slot(VERIFY_SECOND)) ||
        !(write && mode == CAPTURE ? stats_write(a, p, n) : sd_transfer(a, p, n, write))) {
        scan_release();
        io_error = 1;
        return 0;
    }
    return 1;
}

/* The FAT starts at an arbitrary LBA. Align relative to that start so
 * bursts cannot cross banks or run into the second copy. */
static Word *bank(U32 off)
{
    return slot(7 + (Word)(off >> 7)) + ((Word)off & 127) * SECTOR;
}

const Word *media_fat(U32 a, Word *used, Word check)
{
    U32 off = a - first_fat;
    if (off >= fat_length || absent || io_error) {
        io_error = 1;
        return 0;
    }
    /* Keep the writer/reader's current FAT sector hot without evicting
     * the scan burst between its primary and mirror reads. */
    if (wide && !retain && !used && a - base >= pages) {
        if (a != foreground && !transfer(a, single, 1, 0))
            return 0;
        foreground = a;
        return single;
    }
    if (a - base >= pages) {
        Word n = 1;
        Word *next = &scratch;
        Word *dst = single;
        if (wide) {
            U32 left;
            off &= ~(BURST_FAT - 1UL);
            left = fat_length - off;
            n = left < BURST_FAT ? (Word)left : BURST_FAT;
            if (retain && off < BANKS * 128UL) {
                next = tags() + (Word)off / BURST_FAT;
                dst = bank(off);
            } else
                dst = slot(2) + 4096;
        }
        if (next == &scratch || *next == EMPTY) {
            if (used && *used)
                return 0;
            if (!transfer(first_fat + off, dst, n, 0))
                return 0;
            *next = PRIMARY;
            if (used)
                *used = 1;
        }
        base = first_fat + off;
        pages = n;
        line = dst;
        tag = next;
    }
    if (check && *tag != MATCHED) {
        Word *mirror = mirror_page();
        if (*used)
            return 0;
        *used = 1;
        if (!transfer(base + fat_length, mirror, pages, 0) ||
            memcmp(line, mirror, pages * SECTOR * sizeof *line)) {
            scan_release();
            io_error = 1;
            return 0;
        }
        *tag = MATCHED;
    }
    return line + (Word)(a - base) * SECTOR;
}

/* A matching mirror needs no separate payload in RAM. A write to
 * either copy revokes just that block's equivalence. */
static Word *cached(U32 off, Word writing)
{
    U32 i = first_fat + off - base;
    Word *state, *p;
    if (i < pages) {
        state = tag;
        p = line + (Word)i * SECTOR;
    } else if (retain && off < BANKS * 128UL) {
        state = tags() + (Word)off / BURST_FAT;
        p = bank(off);
    } else
        return 0;
    if (*state == EMPTY || (!writing && *state != MATCHED))
        return 0;
    if (writing)
        *state = PRIMARY;
    return p;
}

Word media_io(U32 a, Word *p, Word n, MediaOp op)
{
    U32 off;
    Word i, write = op == WRITE_SECTORS;
    if (write && exfat_mounted && !exfat_writes_enabled)
        return 0;
    /* Bypass the metadata cache even for a one-sector header or SFV. */
    if (op == READ_FILE_DATA)
        return transfer(a, p, n, 0);
    if (!write && op != READ_METADATA)
        return 0;
    off = a - first_fat;
    if (!write && n && n <= BURST && off < span && n <= span - off && !absent && !io_error) {
        while (n--) {
            const Word *src = off < fat_length ? media_fat(a, 0, 0) : cached(off - fat_length, 0);
            if (!src) {
                if (io_error || !transfer(a, p, 1, 0))
                    return 0;
            } else
                copy_words(p, src, SECTOR);
            ++a;
            ++off;
            p += SECTOR;
        }
        return 1;
    }
    /* Keep recent directory and FSInfo pages too. Never satisfy a
     * physical identity check (MBR or volume boot sector) from RAM. */
    if (buffered && !write && n == 1 && a > boot && !absent && !io_error) {
        for (i = 0; i < RECENT; ++i)
            if (recent[i] == a)
                break;
        if (i == RECENT) {
            if (!transfer(a, p, 1, 0))
                return 0;
            i = hand;
            hand = (hand + 1) % RECENT;
            recent[i] = a;
            copy_words(recent_page(i), p, SECTOR);
        } else
            copy_words(p, recent_page(i), SECTOR);
        return 1;
    }
    if (!transfer(a, p, n, write))
        return 0;
    if (write) {
        if (!recording && !exfat_mounted)
            scan_state = SCAN_PENDING;
        if (buffered)
            for (i = 0; i < RECENT; ++i)
                if (recent[i] && recent[i] - a < n)
                    copy_words(recent_page(i),
                               p + (Word)(recent[i] - a) * SECTOR, SECTOR);
        if (a >= first_fat + span || a + n <= first_fat)
            return 1;
        /* Publish only after success. The busy audio path skips this loop. */
        while (n--) {
            if (off < span) {
                Word *dst = cached(off < fat_length ? off : off - fat_length, 1);
                if (off < fat_length) {
                    Word hit = first_fat + off == foreground;
                    if (recording && !exfat_mounted)
                        scan_fat_write(off, hit ? single : dst, p);
                    if (hit)
                        copy_words(single, p, SECTOR);
                    if (dst)
                        copy_words(dst, p, SECTOR);
                }
            }
            ++off;
            p += SECTOR;
        }
    }
    return 1;
}

/* The mirror comparison is synchronous and holds no pointer between
 * calls. Reuse its staging space for streaming metadata without evicting
 * the FAT line or the recent directory and bitmap sectors. */
const Word *media_stream(U32 lba, Word *n, Word *fallback)
{
    Word *dst = buffered ? mirror_page() : fallback;
    Word limit = buffered ? BURST_FAT : 1;
    if (*n > limit)
        *n = limit;
    return *n && media_io(lba, dst, *n, READ_METADATA) ? dst : 0;
}

Word media_zero_directory(U32 lba, Word *fallback)
{
    Word *zeros = buffered ? mirror_page() : fallback;
    Word left = disk.spc, n = buffered ? BURST_FAT : 1;
    if (n > left)
        n = left;
    clear_words(zeros, n * SECTOR);
    while (left) {
        if (n > left)
            n = left;
        if (!media_io(lba, zeros, n, WRITE_SECTORS))
            return 0;
        left -= n;
        lba += n;
        progress();
        if (cancelled)
            return 0;
    }
    return 1;
}
