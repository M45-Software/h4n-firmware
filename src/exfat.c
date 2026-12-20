/* SPDX-License-Identifier: MIT */
#include "exfat.h"
#include "audio.h"
#include "exfat_log.h"
#include "fat_internal.h"
#include <string.h>

/* exFAT uses the same packed sector representation as FAT32. */
#pragma DATA_SECTION(sector, ".media_index")
static Word sector[SECTOR];
static U32 heap, fat_start, bitmap, bitmap_length, loaded;
static U32 bitmap_cursor, bitmap_cluster;
static Word cluster_shift;
Word exfat_mounted, exfat_writes_enabled;
static U32 volume_start, volume_length;
static Word volume_dirty;
enum { MIN_JOURNAL_SECTORS = 1024 };
#define MAX_JOURNAL_SECTORS 65534UL
static const char journal_name[] = "H4NLOG  DAT";
static U32 volume_serial, install_anchor, highest_free;
static Word system_owned(U32 avoid, U32 count);
static Word check_owner_tree(const File *files, Word count, U32 window);
static Word recover_journal(void);

typedef struct {
    U32 cluster, bytes, hops, anchor, period, span;
    Word offset, contiguous, root;
} Directory;

static Word valid_cluster(U32 cluster)
{
    return cluster >= 2 && cluster - 2 < disk.clusters;
}

U32 exfat_first(U32 cluster)
{
    return heap + ((cluster - 2) << cluster_shift);
}

U32 exfat_next(U32 cluster)
{
    const Word *p;
    if (!valid_cluster(cluster))
        return 0;
    p = media_fat(fat_start + (cluster >> 7), 0, 0);
    return p ? little(p, (Word)(cluster & 127) * 4) : 0;
}

static Word metadata(U32 lba)
{
    if (!media_io(lba, sector, 1, READ_METADATA))
        return 0;
    loaded = lba;
    return 1;
}

static U32 boot_sum(U32 sum, Word value)
{
    return ((sum >> 1) | (sum << 31)) + value;
}

static Word boot_region(U32 start)
{
    U32 sum = 0;
    Word i, j, remaining = 0;
    const Word *p = 0;
    loaded = MAX32;
    for (i = 0; i < 12; ++i) {
        if (!remaining) {
            remaining = 12 - i;
            p = media_stream(start + i, &remaining, sector);
            if (!p)
                return 0;
        }
        if (i == 11)
            break;
        for (j = 0; j < 512; ++j)
            if (i || (j != 106 && j != 107 && j != 112))
                sum = boot_sum(sum, octet(p, j));
        p += SECTOR;
        --remaining;
    }
    for (j = 0; j < 512; j += 4)
        if (little(p, j) != sum)
            return 0;
    return 1;
}

static void directory_init(Directory *dir, const File *file)
{
    dir->cluster = dir->anchor = file ? file->first : disk.root;
    dir->root = !file;
    dir->bytes = file ? file->size : 0;
    dir->contiguous = file && (file->attr & FILE_CONTIGUOUS);
    dir->period = 1;
    dir->span = dir->hops = dir->offset = 0;
    loaded = MAX32;
}

/* Retain cursor state across sector and cluster boundaries. Brent's cycle
 * check prevents a corrupt chained directory from looping to the volume limit. */
static Word next_entry(Directory *dir, Word *off)
{
    U32 a;
    if (cancelled || io_error || (!dir->root && dir->bytes < 32))
        return 0;
    if ((U32)dir->offset == (U32)disk.spc * 16) {
        U32 next = dir->contiguous ? dir->cluster + 1 : exfat_next(dir->cluster);
        if (dir->root && next == MAX32)
            return 0;
        if (!valid_cluster(next) || next == dir->anchor || ++dir->hops >= disk.clusters) {
            io_error = 1;
            return 0;
        }
        if (++dir->span == dir->period) {
            dir->anchor = next;
            dir->span = 0;
            dir->period *= 2;
        }
        dir->cluster = next;
        dir->offset = 0;
    }
    a = exfat_first(dir->cluster) + (dir->offset >> 4);
    if (loaded != a) {
        progress();
        if (cancelled || !metadata(a))
            return 0;
    }
    *off = (dir->offset++ & 15) * 32;
    if (!dir->root)
        dir->bytes -= 32;
    return 1;
}

static Word find_bitmap(void)
{
    Directory dir;
    Word off, found = 0;
    directory_init(&dir, 0);
    while (next_entry(&dir, &off)) {
        Word type = octet(sector, off);
        if (!type)
            break;
        if (type != 0x81)
            continue;
        if (found || octet(sector, off + 1) || little(sector, off + 28) ||
            little(sector, off + 24) < (disk.clusters + 7) >> 3)
            return 0;
        bitmap = little(sector, off + 20);
        bitmap_length = little(sector, off + 24);
        if (!valid_cluster(bitmap))
            return 0;
        bitmap_cursor = 0;
        bitmap_cluster = bitmap;
        found = 1;
    }
    return found && !io_error && !cancelled;
}

static Word popcount(Word x)
{
    x -= (x >> 1) & 0x5555u;
    x = (x & 0x3333u) + ((x >> 2) & 0x3333u);
    x = (x + (x >> 4)) & 0x0f0fu;
    return (x + (x >> 8)) & 31;
}

static Word count_free(void)
{
    U32 left = disk.clusters, cluster = bitmap, used = 0;
    U32 anchor = bitmap, span = 0, period = 1;
    Word i = 0, remaining = 0;
    const Word *p = 0;
    loaded = MAX32;
    highest_free = 0;
    progress_begin(disk.clusters);
    while (left) {
        U32 before = used;
        Word j, bits = left > 4096 ? 4096 : (Word)left;
        if (!remaining) {
            /* A bitmap chain can fragment. Never read past its current
             * cluster, even if the next physical sector looks usable. */
            U32 pages = 1 + ((left - 1) >> 12);
            remaining = disk.spc - i;
            if (pages < remaining)
                remaining = (Word)pages;
            p = media_stream(exfat_first(cluster) + i, &remaining, sector);
            if (!p)
                return 0;
        }
        for (j = 0; j < bits / 16; ++j)
            used += popcount(p[j]);
        for (j *= 16; j < bits; ++j)
            used += (octet(p, j >> 3) >> (j & 7)) & 1;
        /* Remember the last free bit during the existing linear read.
         * Walking a fragmented bitmap backwards can be quadratic. */
        if (used - before < bits) {
            for (j = bits; j; ) {
                --j;
                if (!(octet(p, j >> 3) & (1u << (j & 7)))) {
                    highest_free = disk.clusters - left + j + 2;
                    break;
                }
            }
        }
        p += SECTOR;
        --remaining;
        left -= bits;
        progress_advance(bits);
        if (cancelled)
            return 0;
        if (++i == disk.spc && left) {
            cluster = exfat_next(cluster);
            if (!valid_cluster(cluster) || cluster == anchor)
                return 0;
            if (++span == period) {
                span = 0;
                anchor = cluster;
                period *= 2;
            }
            i = 0;
        }
    }
    /* A larger stream may reserve trailing bitmap bytes. Only require
     * end-of-chain here when all its allocated clusters were visited. */
    if (((bitmap_length - 1) >> (cluster_shift + 9)) == ((disk.clusters - 1) >> (cluster_shift + 12)) &&
        exfat_next(cluster) != MAX32)
        return 0;
    disk.available = disk.clusters - used;
    return 1;
}

Word exfat_mount(U32 base, U32 length, const Word *boot)
{
    U32 total = little(boot, 72), fo = little(boot, 80), fl = little(boot, 84);
    U32 h = little(boot, 88), clusters = little(boot, 92);
    Word s = octet(boot, 109);
    if (get16(boot, 510) != 0xaa55 || !match(boot, 3, "EXFAT   ") ||
        little(boot, 76) ||
        ((little(boot, 64) || little(boot, 68)) &&
         (little(boot, 68) || little(boot, 64) != base)) ||
        get16(boot, 104) != 0x100 || octet(boot, 108) != 9 ||
        octet(boot, 110) != 1 || (get16(boot, 106) & 1) ||
        s > 11 || total > length ||
        fo < 24 || fo >= h || fl > h - fo || h >= total ||
        !clusters || clusters > (total - h) >> s || fl <= (clusters + 1) >> 7)
        return 0;
    fat_start = base + fo;
    heap = base + h;
    cluster_shift = s;
    disk.spc = 1u << s;
    disk.clusters = clusters;
    disk.root = little(boot, 96);
    if (!valid_cluster(disk.root))
        return 0;
    volume_serial = little(boot, 100);
    install_anchor = 0;
    volume_start = base;
    volume_length = total;
    volume_dirty = !!(get16(boot, 106) & 2);
    media_volume(base, fat_start, fl, 1);
    if (!boot_region(base) || !find_bitmap() || !system_owned(0, 0))
        return 0;
    /* A dirty mount may have an installation locator. Replay can
     * change allocation bits, so count the recovered image afterwards. */
    Word dirty = volume_dirty;
    return (!dirty || count_free()) && recover_journal() &&
           (!dirty || (find_bitmap() && system_owned(0, 0))) && count_free();
}

static Word set_sum(Word sum, Word start, Word off)
{
    Word j;
    for (j = 0; j < 32; ++j)
        if (j < start || j >= start + 2)
            sum = (Word)(((sum >> 1) | (sum << 15)) + octet(sector, off + j));
    return sum;
}

/* Convert the managed ASCII names to the recorder's padded 8.3 form.
 * Ignore unrelated names. exFAT directory names are not VFAT aliases. */
static Word short_name(const char *name, Word len, char *out)
{
    Word i, pos = 0, dot = 0;
    memset(out, ' ', 11);
    for (i = 0; i < len; ++i) {
        Word ch = name[i];
        if (ch == '.' && !dot && pos && i + 1 < len) {
            dot = 1;
            pos = 8;
        } else {
            if (pos >= (dot ? 11 : 8) ||
                !((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_'))
                return 0;
            out[pos++] = (char)ch;
        }
    }
    return len != 0;
}

Word exfat_find(const File *directory, const char *name, File *file)
{
    Directory dir;
    Word off;
    directory_init(&dir, directory);
    while (next_entry(&dir, &off)) {
        Word type = octet(sector, off), attr, n, i, len, flags, checksum, sum;
        U32 start, size, high, sectors, entry_lba = loaded;
        Word entry_offset = off;
        char chars[12], short_form[11];
        if (!type)
            break;
        if (type != 0x85)
            continue;
        n = octet(sector, off + 1);
        attr = get16(sector, off + 4);
        checksum = get16(sector, off + 2);
        sum = set_sum(0, 2, off);
        if (n < 2 || !next_entry(&dir, &off) || octet(sector, off) != 0xc0)
            goto corrupt;
        sum = set_sum(sum, 32, off);
        len = octet(sector, off + 3);
        flags = octet(sector, off + 1);
        start = little(sector, off + 20);
        size = little(sector, off + 24);
        high = little(sector, off + 28);
        Word usable = len <= LEN(chars) && len;
        Word readable = high <= 511 && little(sector, off + 12) == high &&
            little(sector, off + 8) == size && (size || high) &&
            (flags & 1) && valid_cluster(start);
        Word copied = 0;
        if (n < 1 + (len + 14) / 15)
            goto corrupt;
        for (i = 1; i < n; ++i) {
            Word j;
            if (!next_entry(&dir, &off))
                goto corrupt;
            sum = set_sum(sum, 32, off);
            if (copied < len && octet(sector, off) != 0xc1)
                goto corrupt;
            for (j = 0; j < 15 && copied < len; ++j, ++copied) {
                Word c = get16(sector, off + 2 + 2 * j);
                if (!c || c > 127)
                    usable = 0;
                if (copied < LEN(chars))
                    chars[copied] = (char)(c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c);
            }
        }
        if (sum != checksum)
            goto corrupt;
        if (!usable || !short_name(chars, len, short_form))
            continue;
        /* A NULL result asks only whether the name is occupied. Empty
         * files, directories and preallocated streams still own names. */
        if (name && !file && !memcmp(name, short_form, LEN(short_form)))
            return 1;
        if (readable && high == 511 && size > MAX32 - 511)
            goto corrupt; /* A rounded length would exceed the LBA count. */
        if (readable) {
            sectors = (high << 23) + (size >> 9) + !!(size & 511);
            if (sectors > (disk.clusters << cluster_shift) ||
                ((flags & 2) && ((sectors - 1) >> cluster_shift) >= disk.clusters - (start - 2)))
                goto corrupt;
        }
        if (!name) {
            Word packed[16];
            clear_words(packed, LEN(packed));
            for (i = 0; i < LEN(short_form); ++i)
                put(packed, i, short_form[i]);
            if (!readable || (attr & 24))
                reserve_take_name(packed);
            else {
                le(packed, 28, size);
                index_audio_file(packed, 0, (Word)high);
            }
        } else if (readable && file && !memcmp(name, short_form, LEN(short_form))) {
            file->attr = (attr & 63) | (flags & 2 ? FILE_CONTIGUOUS : 0);
            file->first = start;
            file->size = size;
            file->size_high = (Word)high;
            file->entry = n == 2 ? entry_lba : 0;
            file->offset = entry_offset;
            return 1;
        }
    }
    return 0;
corrupt:
    if (!cancelled)
        io_error = 1;
    return 0;
}

/* The allocation bitmap itself may be fragmented. Cache the last
 * cluster reached while scanning; rewind for allocations behind it. */
static U32 bitmap_sector(U32 bit)
{
    U32 page = bit >> 12;
    U32 index = page >> cluster_shift;
    if (index < bitmap_cursor) {
        bitmap_cursor = 0;
        bitmap_cluster = bitmap;
    }
    while (bitmap_cursor < index) {
        U32 next = exfat_next(bitmap_cluster);
        if (!valid_cluster(next)) {
            io_error = 1;
            return MAX32;
        }
        bitmap_cluster = next;
        ++bitmap_cursor;
    }
    return exfat_first(bitmap_cluster) + (page & (disk.spc - 1));
}

Word exfat_cluster_free(U32 cluster)
{
    U32 bit = cluster - 2, lba;
    if (!valid_cluster(cluster))
        return 0;
    lba = bitmap_sector(bit);
    if (lba == MAX32 || (loaded != lba && !metadata(lba)))
        return 0;
    return !(octet(sector, ((Word)bit & 4095u) >> 3) & (1u << (bit & 7)));
}

/* Call only inside an open metadata transaction. A run is reserved from
 * already verified free clusters and committed a bitmap sector at a time. */
Word exfat_allocate_run(U32 start, Word clusters)
{
    U32 bit = start - 2;
    if (!clusters || !valid_cluster(start) || clusters > disk.clusters - bit ||
        clusters > disk.available)
        return 0;
    while (clusters) {
        U32 lba = bitmap_sector(bit);
        Word pos = (Word)bit & 4095u;
        Word n = 4096u - pos, end;
        if (lba == MAX32 || !metadata(lba))
            return 0;
        if (n > clusters)
            n = clusters;
        end = pos + n;
        for (; pos < end; ++pos) {
            Word byte = pos >> 3, mask = 1u << (pos & 7);
            Word flags = octet(sector, byte);
            if (flags & mask) {
                loaded = MAX32;
                return 0;
            }
            put(sector, byte, flags | mask);
            /* A pending run can now span 4096 clusters. Service RX at
             * the old 128-cluster granularity without starting card I/O. */
            if (!(pos & 127u) && mode == CAPTURE)
                service_audio();
        }
        if (!exfat_log_write(lba, sector)) {
            loaded = MAX32;
            return 0;
        }
        bit += n;
        clusters -= n;
        disk.available -= n;
    }
    return 1;
}

static Word set_links(U32 start, U32 clusters, U32 following, Word transaction)
{
    if (!clusters || !valid_cluster(start) || clusters > disk.clusters - (start - 2) ||
        (following != MAX32 && !valid_cluster(following)))
        return 0;
    while (clusters) {
        U32 lba = fat_start + (start >> 7);
        Word offset = (Word)start & 127u;
        if (!metadata(lba))
            return 0;
        do {
            U32 next = clusters == 1 ? following : start + 1;
            le(sector, offset * 4u, next);
            ++start;
            --clusters;
            ++offset;
        } while (offset < 128 && clusters);
        if (!(transaction ? exfat_log_write(lba, sector) :
              media_io(lba, sector, 1, WRITE_SECTORS))) {
            loaded = MAX32;
            return 0;
        }
        if (!transaction) {
            progress();
            if (cancelled)
                return 0;
        }
    }
    return 1;
}

Word exfat_set_links(U32 start, Word clusters, U32 following)
{
    return set_links(start, clusters, following, 1);
}

Word exfat_materialize_extent(U32 start, U32 last)
{
    /* While the published stream still has NoFatChain set, these FAT
     * entries are undefined. Fill them before the transaction links
     * the new fragment and publishes the format change. A rollback
     * leaves the original contiguous stream authoritative. */
    return last >= start && set_links(start, last - start + 1, MAX32, 0);
}

/* Recorder names use at most 12 ASCII characters, so the primary,
 * stream and filename entries can publish in one sector write. */
static Word recorder_name(const char *name, char *out)
{
    Word i, n = 0;
    for (i = 0; i < 11; ++i) {
        if (i == 8 && name[i] != ' ')
            out[n++] = '.';
        if (name[i] != ' ')
            out[n++] = name[i];
    }
    return n;
}

static Word pad_directory_sector(Directory *dir, Word end)
{
    U32 previous = loaded, next;
    Word off;
    /* Walk to the next sector through the directory's real chain.
     * Everything following the first end marker is logically empty. */
    dir->offset = (dir->offset + 15u) & ~15u;
    if (!dir->root) {
        Word left = 480u - end;
        if (left > dir->bytes)
            return 0;
        dir->bytes -= left;
    }
    if (!next_entry(dir, &off) || off || (!install_anchor && !exfat_log_begin()))
        return 0;
    next = loaded;
    clear_words(sector, SECTOR);
    if (!exfat_log_write(next, sector) || !metadata(previous))
        return 0;
    for (off = end; off < 512; off += 32) {
        clear_words(sector + (off >> 1), 16);
        put(sector, off, 5); /* An unused, non-terminal directory entry. */
    }
    if (!exfat_log_write(previous, sector) ||
        (!install_anchor && !exfat_log_commit()) || !metadata(next))
        return 0;
    return 1;
}

static Word entry_slots(const File *dirfile, File *entry, Word needed)
{
    Directory dir;
    Word off, available = 0;
    directory_init(&dir, dirfile);
    entry->entry = 0;
    while (next_entry(&dir, &off)) {
        Word type = octet(sector, off);
        if (!off)
            available = 0;
        if (!type) {
            if (off + (needed - available) * 32u < 512) {
                entry->entry = loaded;
                entry->offset = off - available * 32u;
                return 1;
            }
            if (!pad_directory_sector(&dir, off))
                return 0;
            entry->entry = loaded;
            entry->offset = 0;
            return 1;
        }
        if (!(type & 128))
            ++available;
        else
            available = 0;
        if (available == needed) {
            entry->entry = loaded;
            entry->offset = off - (needed - 1) * 32u;
            return 1;
        }
    }
    return 0;
}

Word exfat_entry_slot(const File *dirfile, File *entry)
{
    return entry_slots(dirfile, entry, 3);
}

static Word write_entry(const File *entry, const char *name, U32 length, Word high,
                        Word flags)
{
    Word i, off = entry->offset, new_entry, saw_end = 0;
    Word sum, hash = 0;
    char chars[12];
    Word len = recorder_name(name, chars);
    if (!entry->entry || off > 416 || (off & 31) || !len || (!length && !high) ||
        !valid_cluster(entry->first) || !metadata(entry->entry))
        return 0;
    new_entry = octet(sector, off) != 0x85;
    if (!new_entry) {
        if (octet(sector, off + 1) != 2 || octet(sector, off + 32) != 0xc0 ||
            octet(sector, off + 64) != 0xc1 ||
            little(sector, off + 52) != entry->first ||
            octet(sector, off + 35) != len)
            return 0;
        for (i = 0; i < len; ++i)
            if (get16(sector, off + 66 + 2 * i) != (Word)chars[i])
                return 0;
    } else {
        for (i = 0; i < 96; i += 32) {
            Word type = octet(sector, off + i);
            if (!type)
                saw_end = 1;
            if (!saw_end && (type & 128))
                return 0;
        }
        if (saw_end) {
            if (off + 96 == 512)
                return 0;
            put(sector, off + 96, 0);
        }
    }

    clear_words(sector + (off >> 1), 48);
    put(sector, off, 0x85);
    put(sector, off + 1, 2);
    set16(sector, off + 4, entry->attr & 63);
    /* Jan 1, 1980 with unknown UTC offset. The H4n does not need a
     * configured clock to make a directory entry with a valid date. */
    le(sector, off + 8, 0x00210000UL);
    le(sector, off + 12, 0x00210000UL);
    le(sector, off + 16, 0x00210000UL);
    put(sector, off + 32, 0xc0);
    put(sector, off + 33, flags);
    put(sector, off + 35, len);
    le(sector, off + 40, length);
    le(sector, off + 44, high);
    le(sector, off + 52, entry->first);
    le(sector, off + 56, length);
    le(sector, off + 60, high);
    put(sector, off + 64, 0xc1);
    for (i = 0; i < len; ++i) {
        Word ch = chars[i];
        set16(sector, off + 66 + 2 * i, ch);
        hash = (Word)(((hash >> 1) | (hash << 15)) + ch);
        hash = (Word)((hash >> 1) | (hash << 15));
    }
    set16(sector, off + 36, hash);
    sum = set_sum(0, 2, off);
    sum = set_sum(sum, 32, off + 32);
    set16(sector, off + 2, set_sum(sum, 32, off + 64));
    if (!exfat_log_write(entry->entry, sector)) {
        loaded = MAX32;
        return 0;
    }
    return 1;
}

Word exfat_publish_entry(const File *entry, const char *name, U32 length, Word flags)
{
    return write_entry(entry, name, length, 0, flags);
}

Word exfat_publish_stream(const File *entry, const char *name, U32 length, Word high, Word flags)
{
    return write_entry(entry, name, length, high, flags);
}

void exfat_stop_writes(void)
{
    exfat_writes_enabled = 0;
}

/* The bitmap cannot grant space already in use by the root, the bitmap
 * itself, or the up-case table. Check linked system streams even when
 * the directory has an early end marker. Never replay from these LBAs. */
static Word chain_owned(U32 c, U32 length, U32 avoid, U32 count)
{
    U32 anchor = c, span = 0, period = 1;
    U32 i = 0, expected = length ? 1 + ((length - 1) >> (9 + cluster_shift)) : 0;
    do {
        if (!valid_cluster(c) || c - avoid < count || ++i > disk.clusters ||
            exfat_cluster_free(c) || io_error)
            return 0;
        c = exfat_next(c);
        if (c == anchor || (expected && i == expected && c != MAX32))
            return 0;
        if (++span == period) {
            anchor = c;
            span = 0;
            period *= 2;
        }
        if (!(i & 127))
            progress();
        if (cancelled || io_error)
            return 0;
    } while (c != MAX32);
    return !expected || expected == i;
}

static Word system_owned(U32 avoid, U32 count)
{
    Directory dir;
    Word off, upcase = 0;
    if (!chain_owned(disk.root, 0, avoid, count) ||
        !chain_owned(bitmap, bitmap_length, avoid, count))
        return 0;
    directory_init(&dir, 0);
    while (next_entry(&dir, &off)) {
        Word type = octet(sector, off);
        if (!type)
            break;
        if (type == 0x82) {
            U32 start = little(sector, off + 20), bytes = little(sector, off + 24);
            if (upcase || !bytes || little(sector, off + 28) ||
                !chain_owned(start, bytes, avoid, count))
                return 0;
            upcase = 1;
        }
    }
    return upcase && !io_error && !cancelled;
}

static Word journal_size(const File *file)
{
    U32 sectors = file->size >> 9;
    return file->attr == (FILE_CONTIGUOUS | 6) && !file->size_high &&
           !(file->size & 1023) && sectors >= MIN_JOURNAL_SECTORS &&
           sectors <= MAX_JOURNAL_SECTORS ? (Word)sectors : 0;
}

static Word open_journal(U32 c, Word sectors, Word bootstrap)
{
    U32 i, need = 1 + (((U32)sectors - 1) >> cluster_shift);
    Word status;
    if (!valid_cluster(c) || need > disk.clusters - (c - 2) || !system_owned(c, need))
        return LOG_INVALID;
    for (i = 0; !bootstrap && i < need; ++i)
        if (exfat_cluster_free(c + i) || io_error)
            return LOG_INVALID;
    status = exfat_log_open(exfat_first(c), sectors, volume_start, volume_length);
    if (status == LOG_VALID)
        exfat_log_manage_dirty();
    return status;
}

/* Before the journal has a name we still need a way to find its undo
 * records. Reserve the highest free cluster as a temporary locator. It
 * stays free throughout installation, including growth of a packed root.
 * Only a dirty volume with a matching installation transaction can use it. */
#define INSTALL_MAGIC 0x484C4931UL
static Word save_locator(U32 c, Word sectors)
{
    loaded = MAX32;
    clear_words(sector, SECTOR);
    le(sector, 0, INSTALL_MAGIC);
    le(sector, 4, volume_serial);
    le(sector, 8, install_anchor);
    le(sector, 12, c);
    set16(sector, 16, sectors);
    le(sector, 508, crc_words(0, sector, SECTOR - 2));
    return media_io(exfat_first(install_anchor), sector, 1, WRITE_SECTORS);
}

static Word recover_install(void)
{
    U32 anchor = highest_free, c;
    Word sectors;
    if (!anchor)
        return !io_error && !cancelled;
    if (!metadata(exfat_first(anchor)))
        return 0;
    if (little(sector, 0) != INSTALL_MAGIC || little(sector, 4) != volume_serial ||
        little(sector, 8) != anchor || little(sector, 508) != crc_words(0, sector, SECTOR - 2))
        return 1;
    c = little(sector, 12);
    sectors = get16(sector, 16);
    if (sectors < MIN_JOURNAL_SECTORS || sectors > MAX_JOURNAL_SECTORS ||
        c >= anchor || (((U32)sectors - 1) >> cluster_shift) >= anchor - c ||
        open_journal(c, sectors, 1) != LOG_VALID || !exfat_log_installing() ||
        !exfat_log_pending())
        return !io_error && !cancelled;
    return exfat_log_recover();
}

static Word recover_journal(void)
{
    File log;
    Word sectors, status;
    if (volume_dirty && !recover_install())
        return 0;
    if (exfat_find(0, journal_name, &log) && (sectors = journal_size(&log))) {
        status = open_journal(log.first, sectors, 0);
        if (status == LOG_INVALID || (status == LOG_VALID && !exfat_log_recover()))
            return 0;
    }
    if (io_error || cancelled || !metadata(volume_start))
        return 0;
    volume_dirty = !!(get16(sector, 106) & 2);
    return 1;
}

static U32 free_extent(Word need)
{
    U32 c, start = 0;
    Word count = 0;
    for (c = 2; c - 2 < disk.clusters; ++c) {
        if (c != install_anchor && exfat_cluster_free(c)) {
            if (!count)
                start = c;
            if (++count == need)
                return start;
        } else {
            count = 0;
        }
        if (!(c & 127)) {
            progress();
            if (io_error || cancelled)
                return 0;
        }
    }
    full = 1;
    return 0;
}

Word exfat_prepare_write(void)
{
    File log;
    Word sectors, need;
    if (exfat_writes_enabled)
        return 1;
    if (volume_dirty || cancelled || io_error)
        return 0;
    if (exfat_find(0, journal_name, &log)) {
        sectors = journal_size(&log);
        if (!sectors || open_journal(log.first, sectors, 0) != LOG_VALID ||
            !exfat_log_recover())
            return 0;
    } else {
        if (io_error || cancelled || exfat_find(0, journal_name, 0) || io_error || cancelled)
            return 0;
        /* Two log sectors per bitmap page, plus directory entries and
         * a second pass at each ownership-window boundary. */
        U32 length = 2 + 2 * (404UL + ((disk.clusters + 4095) >> 12) +
                            (disk.clusters >> 24));
        if (length < MIN_JOURNAL_SECTORS)
            length = MIN_JOURNAL_SECTORS;
        if (length > MAX_JOURNAL_SECTORS)
            length = MAX_JOURNAL_SECTORS;
        sectors = (Word)length;
        need = (Word)((length + disk.spc - 1) >> cluster_shift);
        /* Only on initial creation, check live allocations before
         * using free space for either the log or its temporary locator. */
        if (disk.available <= need) {
            full = 1;
            return 0;
        }
        if (!check_owner_tree(0, 0, 0) || !same_medium())
            return 0;
        install_anchor = highest_free;
        if (!install_anchor || !exfat_cluster_free(install_anchor) ||
            !(log.first = free_extent(need)))
            goto failed;
        log.attr = 6;
        log.size = (U32)sectors * 512;
        exfat_writes_enabled = 1;
        if (!exfat_log_create(exfat_first(log.first), sectors, volume_start, volume_length) ||
            !save_locator(log.first, sectors))
            goto failed;
        exfat_log_manage_dirty();
        /* Allocate before publishing. Directory growth and padding must
         * join this transaction, never commit the reservation early. */
        if (!exfat_log_begin() || !exfat_allocate_run(log.first, need) ||
            (!exfat_entry_slot(0, &log) &&
             (!exfat_grow_directory(0) || !exfat_entry_slot(0, &log))) ||
            !exfat_publish_entry(&log, journal_name, log.size, 3) || !exfat_log_commit())
            goto failed;
        install_anchor = 0;
    }
    exfat_writes_enabled = 1;
    return 1;
failed:
    install_anchor = 0;
    if (exfat_log_pending())
        volume_dirty = 1; /* Re-mount before attempting any more writes. */
    exfat_stop_writes();
    return 0;
}

static Word zero_directory_cluster(U32 cluster)
{
    loaded = MAX32;
    return media_zero_directory(exfat_first(cluster), sector);
}

static Word resize_directory(const File *dir, U32 length, Word contiguous)
{
    Word i, off = dir->offset, n, sum, stream;
    if (off > 416 || !metadata(dir->entry) || octet(sector, off) != 0x85)
        return 0;
    n = octet(sector, off + 1);
    stream = off + 32;
    if (n < 2 || n > (480 - off) / 32 || octet(sector, stream) != 0xc0 ||
        little(sector, stream + 20) != dir->first ||
        little(sector, stream + 24) != dir->size)
        return 0;
    sum = set_sum(0, 2, off);
    for (i = 1; i <= n; ++i)
        sum = set_sum(sum, 32, off + i * 32);
    if (sum != get16(sector, off + 2))
        return 0;
    put(sector, stream + 1, contiguous ? 3 : 1);
    le(sector, stream + 8, length);
    le(sector, stream + 24, length);
    sum = set_sum(0, 2, off);
    for (i = 1; i <= n; ++i)
        sum = set_sum(sum, 32, off + i * 32);
    set16(sector, off + 2, sum);
    return exfat_log_write(dir->entry, sector);
}

Word exfat_grow_directory(File *dir)
{
    U32 last = dir ? dir->first : disk.root, fresh, i, on_disk;
    U32 cluster_bytes = (U32)disk.spc * 512;
    Word contiguous = dir && (dir->attr & FILE_CONTIGUOUS);
    if (io_error || cancelled || (dir &&
        (!dir->entry || dir->size > MAX32 - cluster_bytes || dir->size % cluster_bytes)))
        return 0;
    if (contiguous) {
        last += (dir->size - 1) >> (cluster_shift + 9);
    } else {
        for (i = 0; i < disk.clusters; ++i) {
            on_disk = exfat_next(last);
            if (on_disk == MAX32)
                break;
            if (!valid_cluster(on_disk) || on_disk == last)
                return 0;
            last = on_disk;
            if (!(i & 63)) {
                progress();
                if (cancelled)
                    return 0;
            }
        }
        if (i == disk.clusters)
            return 0;
    }
    fresh = last + 1 != install_anchor && exfat_cluster_free(last + 1) ? last + 1 : free_extent(1);
    if (!fresh || !zero_directory_cluster(fresh) || (!install_anchor && !exfat_log_begin()) ||
        !exfat_allocate_run(fresh, 1))
        return 0;
    if (!contiguous || fresh != last + 1) {
        if (!exfat_set_links(fresh, 1, MAX32))
            return 0;
        if (contiguous) {
            U32 pos = dir->first;
            while (pos <= last) {
                Word n = last - pos >= 127 ? 128 : (Word)(last - pos + 1);
                U32 following = pos + n;
                if (!exfat_set_links(pos, n, following > last ? fresh : following))
                    return 0;
                pos = following;
            }
        } else if (!exfat_set_links(last, 1, fresh)) {
            return 0;
        }
        contiguous = 0;
    }
    if (dir && !resize_directory(dir, dir->size + cluster_bytes, contiguous))
        return 0;
    if (!install_anchor && !exfat_log_commit())
        return 0;
    if (dir) {
        dir->size += cluster_bytes;
        if (!contiguous)
            dir->attr &= ~FILE_CONTIGUOUS;
    }
    return 1;
}

Word exfat_create_take_directory(const char *name, File *file)
{
    if (!exfat_entry_slot(0, file) &&
        (!exfat_grow_directory(0) || !exfat_entry_slot(0, file)))
        return 0;
    file->first = free_extent(1);
    if (!file->first || !zero_directory_cluster(file->first))
        return 0;
    file->size = (U32)disk.spc * 512;
    file->attr = FILE_CONTIGUOUS | 16;
    return exfat_log_begin() && exfat_allocate_run(file->first, 1) &&
        exfat_publish_entry(file, name, file->size, 3) && exfat_log_commit();
}

/* Deletion borrows the stopped recorder's scan workspace. Process the
 * same 16-million-cluster windows used by the FAT32 ownership scan. */
#define EXFAT_DELETE_WINDOW (1UL << 24)
#define EXFAT_DELETE_DEPTH 128

typedef struct {
    U32 start, clusters;
    Word contiguous;
} Allocation;

static Word *delete_bit_word(U32 bit)
{
    return slot(3 + (Word)(bit >> 18)) + ((Word)(bit >> 4) & 0x3fff);
}

static Word delete_bit(U32 cluster, U32 window, Word mark)
{
    U32 bit = cluster - window;
    if (bit < EXFAT_DELETE_WINDOW) {
        Word *p = delete_bit_word(bit);
        Word mask = 1u << (bit & 15);
        if (*p & mask)
            return 0;
        if (mark) {
            if (exfat_cluster_free(cluster))
                return 0;
            *p |= mask;
        }
    }
    return !io_error;
}

static Word allocation_size(Allocation *s, U32 size_lo, U32 size_hi)
{
    Word bits = 9 + cluster_shift;
    U32 mask = (1UL << bits) - 1;
    if (size_hi > mask)
        return 0;
    s->clusters = ((size_hi << (32 - bits)) | (size_lo >> bits)) +
        !!(size_lo & mask);
    if (!s->clusters)
        return !s->start && !size_hi && !size_lo;
    return valid_cluster(s->start) && s->clusters <= disk.clusters &&
        (!s->contiguous || s->clusters <= disk.clusters - (s->start - 2));
}

/* During installation, compare live extents against the allocation
 * bitmap. Deletion instead checks overlap with the selected files. */
static Word allocated_run(U32 c, U32 n)
{
    while (n) {
        U32 bit = c - 2, lba = bitmap_sector(bit);
        Word i = (Word)bit & 4095u;
        if (lba == MAX32 || (loaded != lba && !metadata(lba)))
            return 0;
        while (n && i < 4096) {
            if (!(i & 15) && n >= 16) {
                if (sector[i >> 4] != 0xffffu)
                    return 0;
                i += 16;
                n -= 16;
                c += 16;
            } else {
                if (!(octet(sector, i >> 3) & (1u << (i & 7))))
                    return 0;
                ++i;
                --n;
                ++c;
            }
        }
        if (n)
            progress();
        if (cancelled || io_error)
            return 0;
    }
    return 1;
}

enum { CHECK_OVERLAP, MARK_DELETE, CHECK_ALLOCATED };
static Word check_allocation(Allocation s, U32 window, Word mark)
{
    U32 c = s.start, n;
    if (!s.clusters)
        return !s.start;
    if (s.contiguous) {
        U32 end = s.start + s.clusters;
        if (mark == CHECK_ALLOCATED)
            return allocated_run(c, s.clusters);
        if (c < window)
            c = window;
        if (end > window + EXFAT_DELETE_WINDOW)
            end = window + EXFAT_DELETE_WINDOW;
        for (; c < end; ++c) {
            if (!delete_bit(c, window, mark))
                return 0;
            if (!(c & 4095) && !cancelled)
                progress();
            if (cancelled)
                return 0;
        }
        return 1;
    }
    for (n = 0; n < s.clusters; ++n) {
        if (!valid_cluster(c) || (mark == CHECK_ALLOCATED ?
            exfat_cluster_free(c) : !delete_bit(c, window, mark)))
            return 0;
        c = exfat_next(c);
        if (!(n & 127))
            progress();
        if (cancelled || io_error)
            return 0;
    }
    return c == MAX32;
}

static Word selected_entry(const File *files, Word count, U32 lba, Word offset)
{
    Word i;
    for (i = 0; i < count; ++i)
        if (files[i].entry == lba && files[i].offset == offset)
            return 1;
    return 0;
}

static Word system_allocation(Word off, Allocation *s)
{
    s->start = little(sector, off + 20);
    s->contiguous = 0;
    return allocation_size(s, little(sector, off + 24), little(sector, off + 28));
}

/* Parse the whole entry set. Large and non-ASCII names still own space.
 * Critical entry types and vendor allocation entries that we cannot
 * account for make deletion unsafe, so reject the operation. */
static Word directory_allocation(Directory *dir, Word off, Allocation *s, File *child)
{
    Word n = octet(sector, off + 1), sum = set_sum(0, 2, off);
    Word check = get16(sector, off + 2), i;
    U32 low, high;
    child->attr = get16(sector, off + 4);
    if (n < 2 || !next_entry(dir, &off) || octet(sector, off) != 0xc0)
        return 0;
    sum = set_sum(sum, 32, off);
    s->start = little(sector, off + 20);
    s->contiguous = !!(octet(sector, off + 1) & 2);
    low = little(sector, off + 24);
    high = little(sector, off + 28);
    for (i = 1; i < n; ++i) {
        Word type;
        if (!next_entry(dir, &off))
            return 0;
        type = octet(sector, off);
        if (type != 0xc1 && (type != 0xe0 || (octet(sector, off + 1) & 1)))
            return 0;
        sum = set_sum(sum, 32, off);
    }
    if (sum != check || !allocation_size(s, low, high))
        return 0;
    if (child->attr & 16) {
        if (high || !low || (low & (((U32)disk.spc << 9) - 1)))
            return 0;
        child->first = s->start;
        child->size = low;
        if (s->contiguous)
            child->attr |= FILE_CONTIGUOUS;
    }
    return 1;
}

static Word check_owner_tree(const File *files, Word count, U32 window)
{
    Directory *tree = (Directory *)slot(1);
    Directory *dir = tree;
    U32 c = disk.root, hops = 0;
    Word off;
    Word check = files ? CHECK_OVERLAP : CHECK_ALLOCATED;
    /* Root is always linked through FAT and has no stream length. */
    do {
        if (!valid_cluster(c) || (files && !delete_bit(c, window, 0)) || ++hops > disk.clusters)
            return 0;
        c = exfat_next(c);
        if (!(hops & 127))
            progress();
        if (cancelled)
            return 0;
    } while (c != MAX32);
    directory_init(dir, 0);
    do {
        while (next_entry(dir, &off)) {
            Word type = octet(sector, off);
            Allocation stream;
            if (!type)
                break;
            if (!(type & 128) || type == 0x83)
                continue;
            if (type == 0x81 || type == 0x82) {
                if (!dir->root || !system_allocation(off, &stream) ||
                    !check_allocation(stream, window, check))
                    return 0;
            } else if (type == 0x85) {
                File child;
                Word selected = selected_entry(files, count, loaded, off);
                if (!directory_allocation(dir, off, &stream, &child) ||
                    (!selected && !check_allocation(stream, window, check)))
                    return 0;
                if (child.attr & 16) {
                    if (selected || dir - tree == EXFAT_DELETE_DEPTH - 1)
                        return 0;
                    directory_init(++dir, &child);
                }
            } else {
                return 0;
            }
            /* Allocation checks may have loaded bitmap sectors. The
             * directory cursor will reload its own sector when needed. */
        }
        if (io_error || cancelled)
            return 0;
        if (dir == tree)
            return 1;
        --dir;
    } while (1);
}

static Word mark_delete_window(const File *files, Word count, U32 window, U32 width)
{
    U32 j;
    Word i;
    for (j = 0; j < width; j += 1UL << 18) {
        clear_words(delete_bit_word(j), 16384);
        progress();
        if (cancelled)
            return 0;
    }
    for (i = 0; i < count; ++i) {
        Allocation stream;
        stream.start = files[i].first;
        stream.contiguous = !!(files[i].attr & FILE_CONTIGUOUS);
        if (!files[i].entry || (files[i].attr & 16) ||
            !allocation_size(&stream, files[i].size, files[i].size_high) ||
            !check_allocation(stream, window, MARK_DELETE))
            return 0;
    }
    return 1;
}

static U32 delete_window_width(U32 window)
{
    U32 width = disk.clusters + 2 - window;
    return width < EXFAT_DELETE_WINDOW ? width : EXFAT_DELETE_WINDOW;
}

/* Count or clear each affected bitmap sector once per scan window.
 * The FAT is irrelevant for unallocated clusters and is overwritten
 * before a new chained stream references these clusters. */
static Word delete_bitmap(U32 window, U32 width, Word write, U32 *pages)
{
    U32 c = window < 2 ? 2 : window, end = window + width;
    U32 current = MAX32, lba = MAX32, freed = 0;
    while (c < end) {
        U32 bit = c - window, offset = c - 2, page = offset >> 12;
        Word word = *delete_bit_word(bit);
        if (word & (1u << (bit & 15))) {
            if (page != current) {
                if (write) {
                    if (current != MAX32 && !exfat_log_write(lba, sector))
                        return 0;
                    lba = bitmap_sector(offset);
                    if (lba == MAX32 || !metadata(lba))
                        return 0;
                }
                current = page;
                ++*pages;
            }
            if (write) {
                Word byte = ((Word)offset & 4095u) >> 3;
                Word mask = 1u << (offset & 7), flags = octet(sector, byte);
                if (!(flags & mask))
                    return 0;
                put(sector, byte, flags & ~mask);
                ++freed;
            }
        }
        if (!(c & 16383)) {
            progress();
            if (cancelled)
                return 0;
        }
        c += word ? 1 : 16 - (Word)(bit & 15);
    }
    if (write && current != MAX32 && !exfat_log_write(lba, sector))
        return 0;
    disk.available += freed;
    loaded = MAX32;
    return 1;
}

static Word detach_entry(const File *folder, const File *file)
{
    Directory dir;
    Word off, offsets[5], i, n;
    U32 positions[5];
    directory_init(&dir, folder);
    while (next_entry(&dir, &off)) {
        Word type = octet(sector, off);
        if (!type)
            return 0;
        if (loaded != file->entry || off != file->offset)
            continue;
        n = octet(sector, off + 1) + 1;
        if (type != 0x85 || n < 3 || n > LEN(positions))
            return 0;
        offsets[0] = off;
        positions[0] = loaded;
        for (i = 1; i < n; ++i) {
            if (!next_entry(&dir, &off))
                return 0;
            type = octet(sector, off);
            if ((i == 1 && (type != 0xc0 || little(sector, off + 20) != file->first)) ||
                (i > 1 && type != 0xc1 && type != 0xe0))
                return 0;
            offsets[i] = off;
            positions[i] = loaded;
        }
        for (i = 0; i < n;) {
            U32 lba = positions[i];
            if (!metadata(lba))
                return 0;
            do {
                put(sector, offsets[i], octet(sector, offsets[i]) & 127u);
                ++i;
            } while (i < n && positions[i] == lba);
            if (!exfat_log_write(lba, sector))
                return 0;
        }
        return 1;
    }
    return 0;
}

Word exfat_delete_files(const File *folder, const File *files, Word count)
{
    U32 window, pages = 0;
    Word i;
    if (!count || mode != MONITOR)
        return 0;
    for (i = 0; i < count; ++i)
        pages += files[i].offset > 416 ? 2 : 1;
    for (window = 0; window < disk.clusters + 2; window += EXFAT_DELETE_WINDOW) {
        U32 width = delete_window_width(window);
        if (!mark_delete_window(files, count, window, width) ||
            !check_owner_tree(files, count, window) ||
            !delete_bitmap(window, width, 0, &pages))
            return 0;
    }
    if (!same_medium() || !exfat_prepare_write() ||
        pages > exfat_log_headroom() || !exfat_log_begin())
        return 0;
    for (i = 0; i < count; ++i)
        if (!detach_entry(folder, &files[i]))
            goto failed;
    for (window = 0; window < disk.clusters + 2; window += EXFAT_DELETE_WINDOW) {
        U32 width = delete_window_width(window);
        if (!mark_delete_window(files, count, window, width) ||
            !delete_bitmap(window, width, 1, &pages))
            goto failed;
    }
    if (exfat_log_commit())
        return 1;
failed:
    /* Leave the opened transaction for the same mount-time rollback used
     * by checkpoint writes. No extra file recovery operation is needed. */
    io_error = 1;
    return 0;
}

typedef struct {
    File file;
    Word editable;
    char name[EXFAT_FOLDER_NAME_MAX + 1];
} Folder;

#pragma DATA_SECTION(folders, ".media_index")
static Folder folders[LAST_FOLDER + 1];

/* Directory names are standard exFAT entry sets. A small, ordinary
 * hidden file records the device's slot numbers without vendor entries
 * that older filesystem checkers might reject. */
static const char folder_map_name[] = "H4NFOLD DAT";
#define FOLDER_MAP_MAGIC 0x48344631UL
enum { FOLDER_MAP_HEADER = 8, FOLDER_MAP_RECORD = 26 };
#pragma DATA_SECTION(folder_map, ".media_index")
static Word folder_map[SECTOR];
static U32 folder_map_lba;

static Word load_folder_map(void)
{
    File file;
    folder_map_lba = 0;
    clear_words(folder_map, SECTOR);
    if (!exfat_find(0, folder_map_name, &file))
        return !io_error && !cancelled;
    if (file.attr != (FILE_CONTIGUOUS | 6) || file.size_high || file.size != 512)
        return 1; /* An unrelated file must not be overwritten. */
    if (!media_io(exfat_first(file.first), folder_map, 1, READ_METADATA))
        return 0;
    if (little(folder_map, 0) != FOLDER_MAP_MAGIC ||
        little(folder_map, 508) != crc_words(0, folder_map, SECTOR - 2))
        return 0;
    folder_map_lba = exfat_first(file.first);
    return 1;
}

static Word mapped_slot(U32 cluster, const char *name)
{
    Word i;
    if (!folder_map_lba)
        return LAST_FOLDER + 1;
    for (i = 0; i <= LAST_FOLDER; ++i) {
        Word off = FOLDER_MAP_HEADER + i * FOLDER_MAP_RECORD;
        Word n = (Word)strlen(name);
        if (little(folder_map, off) == cluster && octet(folder_map, off + 4) == n &&
            match(folder_map, off + 5, name))
            return i;
    }
    return LAST_FOLDER + 1;
}

static Word alias_slot(const char *name)
{
    Word i;
    char alias[9];
    for (i = 0; i <= LAST_FOLDER; ++i) {
        folder_name(alias, i);
        if (!strcmp(name, alias))
            return i;
    }
    return LAST_FOLDER + 1;
}

static Word root_catalog(const char *wanted, Word ignore, Word *conflict)
{
    Directory dir;
    Word off;
    memset(folders, 0, sizeof folders);
    if (!load_folder_map())
        return 0;
    if (conflict)
        *conflict = 0;
    directory_init(&dir, 0);
    while (next_entry(&dir, &off)) {
        Word type = octet(sector, off), count, sum, expected, flags, length, i;
        Word folder = LAST_FOLDER + 1, chars = 0, usable, editable = 1;
        U32 high;
        File f;
        char name[EXFAT_FOLDER_NAME_MAX + 1];
        if (!type)
            break;
        if (type != 0x85)
            continue;
        f.entry = loaded;
        f.offset = off;
        f.attr = get16(sector, off + 4);
        count = octet(sector, off + 1);
        sum = set_sum(0, 2, off);
        expected = get16(sector, off + 2);
        if (count < 2 || !next_entry(&dir, &off) || octet(sector, off) != 0xc0)
            return 0;
        sum = set_sum(sum, 32, off);
        length = octet(sector, off + 3);
        flags = octet(sector, off + 1);
        high = little(sector, off + 28);
        f.first = little(sector, off + 20);
        f.size = little(sector, off + 24);
        f.size_high = 0;
        usable = length && length <= EXFAT_FOLDER_NAME_MAX;
        for (i = 1; i < count; ++i) {
            Word j;
            if (!next_entry(&dir, &off))
                return 0;
            sum = set_sum(sum, 32, off);
            if (chars < length) {
                if (octet(sector, off) != 0xc1)
                    return 0;
                for (j = 0; j < 15 && chars < length; ++j, ++chars) {
                    Word c = get16(sector, off + 2 + 2 * j);
                    if (!c || c > 127)
                        usable = 0;
                    if (chars < EXFAT_FOLDER_NAME_MAX)
                        name[chars] = (char)(c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c);
                }
            } else {
                editable = 0;
            }
        }
        if (sum != expected || chars != length)
            return 0;
        if (!usable)
            continue;
        name[length] = 0;
        folder = mapped_slot(f.first, name);
        if (folder > LAST_FOLDER)
            folder = alias_slot(name);
        if ((f.attr & 24) != 16 || !valid_cluster(f.first) || f.first == disk.root ||
            high || !f.size || (f.size & (((U32)disk.spc << 9) - 1))) {
            if (wanted && !strcmp(wanted, name))
                *conflict = 1;
            continue;
        }
        if (wanted && !strcmp(wanted, name) && (folder > LAST_FOLDER || folder != ignore))
            *conflict = 1;
        if (folder > LAST_FOLDER)
            continue;
        if (folders[folder].file.first)
            return 0; /* Two on-disk entries claim the same slot. */
        if (flags & 2)
            f.attr |= FILE_CONTIGUOUS;
        folders[folder].file = f;
        folders[folder].editable = editable;
        strcpy(folders[folder].name, name);
    }
    return !io_error && !cancelled;
}

Word exfat_scan_folders(void)
{
    return root_catalog(0, LAST_FOLDER + 1, 0);
}

Word exfat_load_folder(Word folder, File *file)
{
    if (folder > LAST_FOLDER || !folders[folder].file.first)
        return 0;
    *file = folders[folder].file;
    return 1;
}

Word exfat_folder_title(Word folder, char *name)
{
    if (folder > LAST_FOLDER || !folders[folder].file.first)
        return 0;
    strcpy(name, folders[folder].name);
    return 1;
}

static Word publish_named_folder(File *file, const char *name, const Word *original)
{
    Word length = (Word)strlen(name), off = file->offset;
    Word names = (length + 14) / 15, n = names + 2, i;
    Word stream = off + 32;
    Word hash = 0, sum;
    if (!file->entry || !length || length > EXFAT_FOLDER_NAME_MAX ||
        off + n * 32 > 512 || !metadata(file->entry))
        return 0;
    for (i = 0; i < n; ++i) {
        Word type = octet(sector, off + i * 32);
        if (!type) {
            if (off + n * 32 == 512)
                return 0;
            put(sector, off + n * 32, 0);
            break;
        }
        if (type & 128)
            return 0;
    }
    clear_words(sector + (off >> 1), n * 16);
    if (original)
        copy_words(sector + (off >> 1), original, 16);
    else {
        le(sector, off + 8, 0x00210000UL);
        le(sector, off + 12, 0x00210000UL);
        le(sector, off + 16, 0x00210000UL);
    }
    put(sector, off, 0x85);
    put(sector, off + 1, n - 1);
    set16(sector, off + 4, file->attr & 63);
    put(sector, stream, 0xc0);
    put(sector, stream + 1, file->attr & FILE_CONTIGUOUS ? 3 : 1);
    put(sector, stream + 3, length);
    le(sector, stream + 8, file->size);
    le(sector, stream + 20, file->first);
    le(sector, stream + 24, file->size);
    for (i = 0; i < names; ++i)
        put(sector, off + (i + 2) * 32, 0xc1);
    for (i = 0; i < length; ++i) {
        Word ch = name[i];
        Word pos = off + (2 + i / 15) * 32 + 2 + (i % 15) * 2;
        set16(sector, pos, ch);
        hash = (Word)(((hash >> 1) | (hash << 15)) + ch);
        hash = (Word)((hash >> 1) | (hash << 15));
    }
    set16(sector, stream + 4, hash);
    sum = set_sum(0, 2, off);
    for (i = 1; i < n; ++i)
        sum = set_sum(sum, 32, off + i * 32);
    set16(sector, off + 2, sum);
    return exfat_log_write(file->entry, sector);
}

static Word ensure_folder_map(void)
{
    File file;
    U32 lba;
    if (folder_map_lba)
        return 1;
    if (exfat_find(0, folder_map_name, 0) || io_error || cancelled)
        return 0;
    if (!exfat_entry_slot(0, &file) &&
        (!exfat_grow_directory(0) || !exfat_entry_slot(0, &file)))
        return 0;
    file.first = free_extent(1);
    if (!file.first)
        return 0;
    file.attr = FILE_CONTIGUOUS | 6;
    file.size = 512;
    lba = exfat_first(file.first);
    clear_words(folder_map, SECTOR);
    le(folder_map, 0, FOLDER_MAP_MAGIC);
    le(folder_map, 508, crc_words(0, folder_map, SECTOR - 2));
    if (!media_io(lba, folder_map, 1, WRITE_SECTORS) || !exfat_log_begin() ||
        !exfat_allocate_run(file.first, 1) ||
        !exfat_publish_entry(&file, folder_map_name, file.size, 3) || !exfat_log_commit())
        return 0;
    folder_map_lba = lba;
    return 1;
}

static Word set_folder_map(Word number, U32 first, const char *name)
{
    Word off = FOLDER_MAP_HEADER + number * FOLDER_MAP_RECORD;
    clear_words(folder_map + (off >> 1), FOLDER_MAP_RECORD / 2);
    le(folder_map, off, first);
    put(folder_map, off + 4, (Word)strlen(name));
    string_at(folder_map, off + 5, name);
    le(folder_map, 508, crc_words(0, folder_map, SECTOR - 2));
    return exfat_log_write(folder_map_lba, folder_map);
}

Word exfat_edit_folder(const char *name, Word creating, Word current, Word *selected)
{
    Word conflict, number, needed, original[16];
    Word alias = alias_slot(name);
    File old, fresh;
    if (!root_catalog(name, creating ? LAST_FOLDER + 1 : current, &conflict))
        return NAME_IO;
    if (conflict || (alias <= LAST_FOLDER && (creating ? !alias : alias != current)))
        return NAME_TAKEN;
    if (creating) {
        number = alias;
        if (number > LAST_FOLDER)
            for (number = 1; number <= LAST_FOLDER && folders[number].file.first; ++number) {
            }
        if (number > LAST_FOLDER)
            return NAME_NO_SLOT;
        if (folders[number].file.first)
            return NAME_TAKEN;
    } else {
        number = current;
    }
    old = folders[number].file;
    if (old.first && !folders[number].editable)
        return NAME_BLOCKED;
    if (old.first && !strcmp(name, folders[number].name)) {
        *selected = number;
        return NAME_OK;
    }
    if (!exfat_prepare_write() || !ensure_folder_map())
        return NAME_IO;
    needed = (Word)((strlen(name) + 14) / 15) + 2;
    fresh = old;
    if (!entry_slots(0, &fresh, needed) &&
        (!exfat_grow_directory(0) || !entry_slots(0, &fresh, needed)))
        return io_error ? NAME_IO : NAME_NO_ROOM;
    if (old.first) {
        if (!metadata(old.entry))
            return NAME_IO;
        copy_words(original, sector + (old.offset >> 1), 16);
    } else {
        fresh.first = free_extent(1);
        if (!fresh.first)
            return io_error ? NAME_IO : NAME_NO_ROOM;
        if (!zero_directory_cluster(fresh.first))
            return NAME_IO;
        fresh.size = (U32)disk.spc * 512;
        fresh.attr = FILE_CONTIGUOUS | 16;
    }
    if (!exfat_log_begin() ||
        (!old.first && !exfat_allocate_run(fresh.first, 1)) ||
        (old.first && !detach_entry(0, &old)) ||
        !publish_named_folder(&fresh, name, old.first ? original : 0) ||
        !set_folder_map(number, fresh.first, name) || !exfat_log_commit() || !exfat_scan_folders()) {
        io_error = 1;
        return NAME_IO;
    }
    *selected = number;
    return NAME_OK;
}
