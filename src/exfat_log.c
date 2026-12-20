/* SPDX-License-Identifier: MIT */
#include "exfat_log.h"
#include "fat_internal.h"
#include "record_stats.h"

/* The inactive control sector is always written first. The prior valid
 * control record still describes a recoverable state if that write fails. */
#define LOG_CONTROL 0x484c4731UL
#define LOG_RECORD  0x484c5231UL
#define LOG_OPEN 1u
#define LOG_CLEAN 0u

#pragma DATA_SECTION(log_page, ".media_index")
#pragma DATA_ALIGN(log_page, 2)
static Word log_page[2 * SECTOR];
static U32 log_first, volume_first, volume_size, generation;
static Word capacity, control, pending, active, ready;
static Word manages_dirty, restore_clean, installing;

typedef struct {
    U32 generation, first, start, size;
    Word count, active, restore_clean, installing;
} Control;

static Word read_page(U32 lba)
{
    /* Journal control records, undo records and VolumeFlags always come
     * from the physical card, including during recovery. */
    return media_io(lba, log_page, 1, READ_FILE_DATA);
}

static Word write_page(U32 lba)
{
    return media_io(lba, log_page, 1, WRITE_SECTORS);
}

static U32 page_crc(void)
{
    return crc_words(0, log_page, SECTOR - 2);
}

static Word target_valid(U32 lba)
{
    U32 offset = lba - volume_first;
    U32 log_offset = lba - log_first;
    return offset < volume_size && log_offset >= 2UL + 2UL * capacity;
}

static Word control_read(Word bank, Control *out, Word *recognized)
{
    if (!read_page(log_first + bank) || little(log_page, 0) != LOG_CONTROL)
        return 0;
    *recognized = 1;
    if (little(log_page, 508) != page_crc())
        return 0;
    out->first = little(log_page, 12);
    out->start = little(log_page, 16);
    out->size = little(log_page, 20);
    out->installing = get16(log_page, 26);
    out->generation = little(log_page, 4);
    out->count = get16(log_page, 8);
    out->active = get16(log_page, 10);
    out->restore_clean = get16(log_page, 24);
    return out->installing <= 1 && out->restore_clean <= 1 && out->active <= LOG_OPEN && out->count <= capacity &&
           (out->active || !out->count);
}

static Word control_write(Word state, Word count)
{
    Word next = control ^ 1u;
    clear_words(log_page, SECTOR);
    le(log_page, 0, LOG_CONTROL);
    le(log_page, 4, generation + 1);
    set16(log_page, 8, count);
    set16(log_page, 10, state);
    le(log_page, 12, log_first);
    le(log_page, 16, volume_first);
    le(log_page, 20, volume_size);
    set16(log_page, 24, restore_clean);
    set16(log_page, 26, installing);
    le(log_page, 508, page_crc());
    if (!write_page(log_first + next)) {
        ready = 0;
        return 0;
    }
    generation++;
    control = next;
    pending = count;
    active = state;
    return 1;
}

static Word configure(U32 first, Word length, U32 start, U32 sectors)
{
    ready = manages_dirty = restore_clean = installing = 0;
    if (length < 4 || (length & 1) || first - start >= sectors || length > sectors - (first - start))
        return 0;
    log_first = first;
    volume_first = start;
    volume_size = sectors;
    capacity = (length - 2) / 2;
    return 1;
}

Word exfat_log_create(U32 first, Word length, U32 start, U32 sectors)
{
    if (!configure(first, length, start, sectors))
        return 0;
    generation = control = pending = active = 0;
    installing = 1;
    /* Replace both banks, even if free space contains a prior journal. */
    ready = control_write(LOG_CLEAN, 0) && control_write(LOG_CLEAN, 0);
    return ready;
}

Word exfat_log_open(U32 first, Word length, U32 start, U32 sectors)
{
    Control a, b, *last;
    Word good_a, good_b, recognized = 0;
    if (!configure(first, length, start, sectors))
        return LOG_INVALID;
    good_a = control_read(0, &a, &recognized);
    good_b = control_read(1, &b, &recognized);
    if (io_error)
        return LOG_INVALID;
    if (!good_a && !good_b)
        return recognized ? LOG_INVALID : LOG_FOREIGN;

    control = !good_a || (good_b && (S32)(b.generation - a.generation) > 0);
    last = control ? &b : &a;
    if (last->first != first || last->start != start || last->size != sectors) {
        /* A copied or defragmented clean journal carries no undo work.
         * Require both generations to agree on its origin. Never replay
         * physical sector addresses from another location or volume. */
        if (!good_a || !good_b || last->active || last->restore_clean || last->installing ||
            a.first != b.first || a.start != b.start || a.size != b.size ||
            last->generation != (U32)((control ? a.generation : b.generation) + 1))
            return LOG_INVALID;
    }
    generation = last->generation;
    active = last->active;
    pending = last->count;
    restore_clean = last->restore_clean;
    installing = last->installing;
    ready = 1;
    return LOG_VALID;
}

Word exfat_log_installing(void)
{
    return ready && installing;
}

void exfat_log_manage_dirty(void)
{
    manages_dirty = 1;
}

static Word volume_dirty(Word dirty)
{
    Word flags;
    if (!read_page(volume_first))
        return 0;
    flags = get16(log_page, 106);
    if (!!(flags & 2) == dirty)
        return 1;
    /* exFAT excludes VolumeFlags from the boot checksum. The main
     * boot sector is authoritative for this flag. */
    set16(log_page, 106, dirty ? flags | 2u : flags & ~2u);
    return write_page(volume_first);
}

static Word do_begin(void)
{
    if (!ready || active || restore_clean)
        return 0;
    if (manages_dirty) {
        if (!read_page(volume_first))
            return 0;
        restore_clean = !(get16(log_page, 106) & 2);
    }
    if (!control_write(LOG_OPEN, 0) ||
        (restore_clean && !volume_dirty(1))) {
        ready = 0;
        return 0;
    }
    return 1;
}

Word exfat_log_begin(void)
{
    stats_enter(IN_JOURNAL);
    return stats_leave(IN_JOURNAL, do_begin());
}

Word exfat_log_ensure(void)
{
    return ready && (active || exfat_log_begin());
}

static Word do_write(U32 target, Word *replacement, MediaOp source)
{
    U32 entry, before_crc;
    Word *record = log_page + SECTOR;
    if (!ready || !active || pending == capacity || !target_valid(target))
        return 0;
    entry = log_first + 2UL + 2UL * pending;
    if (!media_io(target, log_page, 1, source))
        goto failed;
    before_crc = crc_words(0, log_page, SECTOR);
    /* The pair is invisible until the separate control write succeeds.
     * A torn two-sector request therefore needs no atomicity guarantee. */
    clear_words(record, SECTOR);
    le(record, 0, LOG_RECORD);
    le(record, 4, target);
    le(record, 8, before_crc);
    le(record, 508, crc_words(0, record, SECTOR - 2));
    if (!media_io(entry, log_page, 2, WRITE_SECTORS) ||
        !control_write(LOG_OPEN, pending + 1) ||
        !media_io(target, replacement, 1, WRITE_SECTORS))
        goto failed;
    return 1;
failed:
    ready = 0;
    return 0;
}

Word exfat_log_write(U32 target, Word *replacement)
{
    stats_enter(IN_JOURNAL);
    return stats_leave(IN_JOURNAL, do_write(target, replacement, READ_METADATA));
}

Word exfat_log_file(U32 target, Word *replacement)
{
    stats_enter(IN_JOURNAL);
    return stats_leave(IN_JOURNAL, do_write(target, replacement, READ_FILE_DATA));
}

static Word clear_owned_dirty(void)
{
    if (!restore_clean)
        return 1;
    if (!manages_dirty || !volume_dirty(0)) {
        ready = 0;
        return 0;
    }
    restore_clean = installing = 0;
    return control_write(LOG_CLEAN, 0);
}

static Word do_commit(void)
{
    /* Commit changes before clearing the flag. If power fails in the
     * gap, the clean control record remembers to clear our flag. */
    if (!ready || !active)
        return 0;
    if (!restore_clean)
        installing = 0;
    return control_write(LOG_CLEAN, 0) && clear_owned_dirty();
}

Word exfat_log_commit(void)
{
    stats_enter(IN_JOURNAL);
    return stats_leave(IN_JOURNAL, do_commit());
}

Word exfat_log_pending(void)
{
    return active || restore_clean;
}

Word exfat_log_headroom(void)
{
    return ready ? capacity - pending : 0;
}

Word exfat_log_recover(void)
{
    Word remaining = pending;
    if (!ready)
        return 0;
    if (!active)
        return clear_owned_dirty();
    /* Reverse order also restores the original value when a sector was
     * changed more than once. Leave the log intact until every undo
     * succeeds, so an interrupted recovery may replay it again. */
    while (remaining) {
        U32 entry = log_first + 2UL + 2UL * --remaining;
        U32 target, before_crc;
        if (!read_page(entry + 1) || little(log_page, 0) != LOG_RECORD ||
            little(log_page, 508) != page_crc())
            goto failed;
        target = little(log_page, 4);
        before_crc = little(log_page, 8);
        if (!target_valid(target) || !read_page(entry) ||
            crc_words(0, log_page, SECTOR) != before_crc || !write_page(target))
            goto failed;
    }
    /* An installation rollback may have removed the directory entry.
     * Keep the locator usable until the dirty flag is actually clear. */
    if (!restore_clean)
        installing = 0;
    return control_write(LOG_CLEAN, 0) && clear_owned_dirty();
failed:
    ready = 0;
    return 0;
}
