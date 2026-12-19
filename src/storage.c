/* SPDX-License-Identifier: MIT */
#include "wv.h"
#include "preferences.h"
#include "fat_internal.h"
#include <string.h>
#include "entry.h"
Media disk;
Word io_error, full, cancelled;
/* Shared sector scratch. Like buf, every user fills it before reading. */
#pragma DATA_SECTION(block, ".media_index")
#pragma DATA_ALIGN(block, 2)
Word block[SECTOR];
static U32 fat, data, fat_size, info, backup_info, boot_lba, boot_hash;
/* A 512-byte FAT32 sector holds 128 four-byte links. */
enum { FAT_SHIFT = 7, FAT_ENTRIES = 1 << FAT_SHIFT };
static Word copies, shift, dirty;
/* Metadata sector scratch is read from the card or cleared before use. */
#pragma DATA_SECTION(buf, ".media_index")
static Word buf[SECTOR];
/* Filled at mount, used only for card identity checks. */
#pragma DATA_SECTION(signature, ".media_index")
static Word signature[SECTOR];
static Word identified, run_length;
Word scan_state;
U32 orphan_clusters, freed_clusters;

static Word rd(U32 a)
{
    return media_io(a, buf, 1, READ_METADATA);
}
static Word wr(U32 a)
{
    return media_io(a, buf, 1, WRITE_SECTORS);
}
static Word valid(U32 c)
{
    return c >= 2 && c - 2 < disk.clusters;
}
static U32 first(U32 c)
{
    return data + ((c - 2) << shift);
}
static Word index_of(U32 c)
{
    return (Word)(c & (FAT_ENTRIES - 1)) * 4;
}
static U32 fat_value(const Word *p, Word k)
{
    return little(p, k) & MASK;
}
/* FAT32 reserves the high nibble. Preserve it on allocation and release. */
static void set_link(Word offset, U32 next)
{
    le(buf, offset, (little(buf, offset) & ~MASK) | next);
}
static Word write_mirrors(U32 a)
{
    return (copies != 2 || wr(a + fat_size)) && wr(a);
}
static U32 link_of(U32 c)
{
    U32 a = fat + (c >> FAT_SHIFT);
    if (!valid(c)) {
        io_error = 1;
        return 1;
    }
    {
        const Word *p = media_fat(a, 0, 0);
        return p ? fat_value(p, index_of(c)) : 1;
    }
}
static Word info_ok(void)
{
    return little(buf, 0) == 0x41615252UL && little(buf, 484) == 0x61417272UL &&
           little(buf, 508) == 0xaa550000UL;
}
static Word update_info(U32 sector, U32 free_count)
{
    if (!rd(sector))
        return 0;
    if (!info_ok())
        return sector != info; /* An invalid backup is optional. */
    le(buf, 488, free_count);
    le(buf, 492, disk.next);
    return wr(sector);
}
static Word write_info(U32 free_count)
{
    return !info || ((!backup_info || update_info(backup_info, free_count)) &&
                     update_info(info, free_count));
}
Word sync_info(void)
{
    if (dirty && !write_info(disk.available))
        return 0;
    dirty = 0;
    return !io_error;
}
/* A run never spans FAT sectors. Write the destination chain and both
 * copies before linking its predecessor. Preserve all reserved high bits. */
static Word chain(U32 c, Word n, U32 next, Word fresh)
{
    Word i, j, k;
    if (!valid(c) || !n || (c >> FAT_SHIFT) != ((c + n - 1) >> FAT_SHIFT) || !valid(c + n - 1))
        return 0;
    if (!dirty && !write_info(MAX32))
        return 0;
    dirty = 1;
    for (i = copies; i; i--) {
        U32 a = fat + (c >> FAT_SHIFT) + (i == 2 ? fat_size : 0);
        if (!rd(a))
            return 0;
        for (j = 0; j < n; j++) {
            U32 old;
            k = index_of(c + j);
            old = fat_value(buf, k);
            if (fresh ? (old & MASK) != 0 : (old & MASK) < END)
                return 0;
            set_link(k, j + 1 < n ? c + j + 1 : next);
        }
        if (!wr(a))
            return 0;
    }
    if (fresh) {
        if (disk.available != MAX32)
            disk.available = disk.available >= n ? disk.available - n : MAX32;
        disk.next = valid(c + n) ? c + n : 2;
    }
    return 1;
}

typedef struct {
    U32 start;
    Word n;
} Run;
#pragma DATA_SECTION(runs, ".media_index")
static Run runs[128];
static Word head, queued, planned;
static U32 scan, left;
static void reset_runs(void)
{
    head = queued = planned = 0;
    scan = disk.next;
    left = disk.clusters;
    full = 0;
}
/* Speculation is read-only. A foreground scan visits at most one FAT page. */
void lookahead(void)
{
    U32 page = scan >> FAT_SHIFT;
    if (io_error || !mounted)
        return;
    while (left && queued < LEN(runs) && (scan >> FAT_SHIFT) == page) {
        Run *r = &runs[(head + queued) & 127];
        r->start = scan;
        r->n = 0;
        while (left && valid(scan) && (scan >> FAT_SHIFT) == page && !link_of(scan)) {
            ++r->n;
            ++scan;
            --left;
        }
        if (r->n) {
            ++queued;
            planned += r->n;
        }
        if (io_error)
            return;
        if (left && (scan >> FAT_SHIFT) == page) {
            ++scan;
            --left;
        }
        if (!valid(scan)) {
            scan = 2;
            break;
        }
    }
}
static U32 reserve_run(Word *n)
{
    Run *r;
    U32 c;
    while (!queued && left && !io_error && mounted) {
        lookahead();
        progress();
        if (cancelled)
            return 0;
    }
    if (!queued) {
        full = !io_error;
        return 0;
    }
    r = &runs[head];
    c = r->start;
    if (*n > r->n)
        *n = r->n;
    planned -= *n;
    r->start += *n;
    r->n -= *n;
    if (!r->n) {
        head = (head + 1) & 127;
        --queued;
    }
    return c;
}
static U32 cluster_at(const Word *p, Word i)
{
    return (((U32)get16(p, i + 20) << 16) | get16(p, i + 26)) & MASK;
}
static U32 entry_cluster(Word i)
{
    return cluster_at(buf, i);
}

/* Slot 2 holds a directory sector,
 * 1024 three-word cursors, cache flags and two FAT transfer buffers.
 * Slots 3..66 each hold 2^18 bits when needed. Repeat the walk in
 * windows for unusually small clusters. All offsets are in words. */
#if SLOTS < 67 || BURST * SECTOR < 28672
#error Orphan bitmap does not fit the idle queue
#endif
#define WINDOW (1UL << 24)
#define CHAIN_ONLY 0xffffu
static U32 window, limit, current, visited, lost, dir_page, free_count;
static Word depth, item, plans, planned_page, reclaim_index;
static Word delete_check, found_lfn;
static Word presence_confirmed, reclaim_checked, scan_changed;

/* Slots 3..6 survive audio queue wrap. Larger bitmaps and overflow
 * plans use audio memory and must be rebuilt with the transport idle. */
#define LIVE_PLANS ((SCAN_SLOTS - 1) * 512)
void scan_audio(void)
{
    media_trim();
    if (scan_state < SCAN_DONE && (disk.clusters > SCAN_CLUSTERS - 2 || plans >= LIVE_PLANS))
        scan_state = SCAN_PENDING;
}

/* A missed poll leaves the read cursor and cache intact. Withhold writes
 * until GPA3 confirms presence and the mounted CID and capacity match. */
void scan_card_detect(Word present)
{
    presence_confirmed = present;
    if (!present)
        reclaim_checked = 0;
}

/* In the unused upper half of each bitmap bank, keep a mask per affected
 * FAT sector. The checksum covers the address, mask and original sector.
 * No plan can be applied until the entire volume has passed validation. */
enum { PLAN_MASK_WORDS = FAT_ENTRIES / 16, PLAN_HEADER = 2 + PLAN_MASK_WORDS,
       PLAN_WORDS = PLAN_HEADER + 2 };
static Word *plan_at(Word n)
{
    return slot(3 + (n >> 9)) + 16384 + (n & 511) * PLAN_WORDS;
}
static U32 plan_crc(const Word *p, const Word *sector)
{
    return crc_words(crc_words(0, p, PLAN_HEADER), sector, SECTOR);
}

/* Commit a single FAT page per idle slice. Invalidate FSInfo before the
 * first write. An interruption leaves an unknown count until rescan. */
static Word reclaim_page(void)
{
    Word *p = plan_at(reclaim_index), *mirror = slot(2);
    U32 a = little(p, 0);
    Word i, n = 0;
    if (!reclaim_checked && (!identified || !sd_identity()))
        return 0;
    reclaim_checked = 1;
    if (a < fat || a - fat >= fat_size || !rd(a) || plan_crc(p, buf) != little(p, 2 * PLAN_HEADER))
        return 0;
    for (i = 0; i < FAT_ENTRIES; ++i) {
        if (!(p[2 + (i >> 4)] & (1u << (i & 15))))
            continue;
        set_link(i * 4, 0);
        ++n;
    }
    if (!reclaim_index) {
        /* write_info uses buf too. Save the prepared sector first. */
        copy_words(mirror, buf, SECTOR);
        if (!write_info(MAX32))
            return 0;
        copy_words(buf, mirror, SECTOR);
        dirty = 1;
    }
    if (!write_mirrors(a))
        return 0;
    freed_clusters += n;
    disk.available = free_count + freed_clusters;
    reset_runs();
    if (++reclaim_index == plans) {
        if (!sync_info())
            return 0;
        orphan_clusters = 0;
        scan_state = SCAN_DONE;
    } else
        scan_state = SCAN_RECLAIM;
    return 1;
}

static Word *bitmap_word(U32 bit)
{
    return slot(3 + (Word)(bit >> 18)) + ((Word)(bit >> 4) & 0x3fff);
}

/* Called once per successful primary FAT write, before cache publication.
 * A new allocation behind the cursor was counted free. Ahead of it, the
 * chain is live even if its directory entry has yet to be published. */
void scan_fat_write(U32 offset, const Word *before, const Word *after)
{
    U32 c = offset << FAT_SHIFT;
    Word i;
    scan_changed = 1;
    if (scan_state != SCAN_FAT)
        return;
    if (!before || disk.clusters > SCAN_CLUSTERS - 2) {
        scan_state = SCAN_PENDING;
        return;
    }
    for (i = 0; i < 512 && c < limit; i += 4, ++c) {
        if (c < 2 || fat_value(before, i) || !fat_value(after, i))
            continue;
        if (c < current)
            --free_count;
        else
            *bitmap_word(c) |= 1u << (c & 15);
    }
}

static Word visit(U32 c)
{
    U32 bit = c - window;
    if (!valid(c) || ++visited > disk.clusters)
        return 0;
    if (bit < WINDOW) {
        Word *p = bitmap_word(bit);
        Word mask = 1u << (bit & 15);
        if (*p & mask)
            return 0; /* Cycle or cross-link. Never publish partial results. */
        *p |= mask;
    }
    current = c;
    return 1;
}

void scan_slice(void)
{
    Word *dir = slot(2), *stack = dir + SECTOR;
    Word budget = 1024, read = 0, start = ticks;
    Word live = mode == CAPTURE || mode == LISTEN || mode == PAUSED;
    if ((!auto_cleanup && !delete_check) || scan_state >= SCAN_DONE || !mounted || absent || io_error)
        return;
    if (live && (disk.clusters > SCAN_CLUSTERS - 2 || scan_state == SCAN_RECLAIM))
        return;
    if (scan_state == SCAN_RECLAIM) {
        /* A scan that overlapped an allocation can refresh the count,
         * but only a stable directory walk may authorize cleanup. */
        if (scan_changed) {
            scan_state = SCAN_PENDING;
            return;
        }
        if (mode == MONITOR && presence_confirmed && !reclaim_page()) {
            /* Do not use cached extents after a possible partial write
             * or a medium change. Require a fresh mount. */
            unmount();
            io_error = 1;
            goto failed;
        }
        return;
    }
    if (scan_state == SCAN_PENDING) {
        /* Audio startup already probed the slots before filling them. */
        if (!live && !memory_ok())
            goto failed;
        media_expand();
        if (live)
            media_trim();
        scan_changed = mode == CAPTURE;
        window = 0;
        plans = planned_page = reclaim_index = reclaim_checked = 0;
        free_count = lost = orphan_clusters = freed_clusters = 0;
        scan_state = SCAN_CLEAR;
        current = window;
    }
    if (scan_state == SCAN_CLEAR) {
        U32 bit = current - window;
        clear_words(bitmap_word(bit), 1024);
        current += 16384;
        if (current < disk.clusters + 2 && current - window < WINDOW)
            return;
        limit = disk.clusters + 2;
        if (limit > window + WINDOW)
            limit = window + WINDOW;
        depth = item = 0;
        visited = dir_page = current = 0;
        if (!visit(disk.root))
            goto failed;
        scan_state = SCAN_TREE;
        return;
    }
    while (budget--) {
        U32 a, next;
        const Word *links;
        if (!(budget & 63) && TICKS(start) >= 2)
            return;
        if (scan_state == SCAN_TREE && item < disk.spc * 16u) {
            Word off = (item & 15) * 32, name, attr;
            a = first(current) + (item >> 4);
            if (dir_page != a) {
                if (read)
                    return;
                if (!media_io(a, dir, 1, READ_METADATA))
                    goto failed;
                dir_page = a;
                read = 1;
            }
            ++item;
            name = octet(dir, off);
            attr = octet(dir, off + 11);
            if (!name)
                item = CHAIN_ONLY; /* Mark the rest of this directory's chain too. */
            if (!name || name == 0xe5 || attr == 15 || attr == 8)
                continue; /* Deleted, volume labels and long-name slots. */
            if (attr & 8)
                goto failed;
            if (name == '.' && (attr & 16) && depth &&
                (match(dir, off, ".          ") || match(dir, off, "..         ")))
                continue;
            next = cluster_at(dir, off);
            if (!next && !(attr & 16) && !little(dir, off + 28))
                continue;
            if (depth >= 3 * 1024)
                goto failed;
            stack[depth++] = (Word)(current >> 16);
            stack[depth++] = (Word)current;
            stack[depth++] = item;
            item = attr & 16 ? 0 : CHAIN_ONLY;
            if (!visit(next))
                goto failed;
            continue;
        }
        a = fat + (current >> FAT_SHIFT);
        links = media_fat(a, &read, scan_state == SCAN_FAT && copies == 2);
        if (!links) {
            if (io_error)
                goto failed;
            return;
        }
        next = fat_value(links, index_of(current));
        if (scan_state == SCAN_FAT) {
            U32 bit = current - window;
            /* Unallocated, reserved and bad entries don't represent lost
             * storage. A pointer outside the volume invalidates the walk. */
            if (next && next < 0x0ffffff0UL && !valid(next))
                goto failed;
            if (!next)
                ++free_count;
            if ((next >= END || valid(next)) && !(*bitmap_word(bit) & (1u << (bit & 15)))) {
                Word pos = (Word)current & (FAT_ENTRIES - 1);
                Word *p;
                /* Leave the cursor on this cluster until audio releases
                 * the overflow banks. No partial plan can be applied. */
                if (plans == LIVE_PLANS && live)
                    return;
                ++lost;
                if (plans == 32768u)
                    goto failed;
                if (plans == LIVE_PLANS)
                    media_trim();
                p = plan_at(plans);
                if (!planned_page) {
                    le(p, 0, a);
                    clear_words(p + 2, PLAN_MASK_WORDS);
                    planned_page = 1;
                }
                p[2 + (pos >> 4)] |= 1u << (pos & 15);
            }
            ++current;
            if (planned_page && (current == limit || !index_of(current))) {
                Word *p = plan_at(plans++);
                le(p, 2 * PLAN_HEADER, plan_crc(p, links));
                planned_page = 0;
            }
            if (current == limit) {
                if (limit < disk.clusters + 2) {
                    window = limit;
                    scan_state = SCAN_CLEAR;
                    return;
                }
                orphan_clusters = lost;
                /* Replace even a plausible but stale FSInfo hint in RAM. */
                disk.available = free_count;
                scan_state = plans ? SCAN_RECLAIM : SCAN_DONE;
                return;
            }
        } else if (next < END) {
            if (!visit(next))
                goto failed;
            if (item != CHAIN_ONLY)
                item = 0;
        } else if (depth) {
            item = stack[--depth];
            current = stack[--depth];
            current |= (U32)stack[--depth] << 16;
        } else {
            current = window ? window : 2;
            scan_state = SCAN_FAT;
        }
    }
    return;
failed:
    /* A read-only scan error is local. A failed commit already unmounted. */
    if (mounted)
        io_error = 0;
    scan_release();
    scan_state = SCAN_FAILED;
}
/* Initialize a directory cluster before exposing it through a link. */
static U32 directory_cluster(U32 tail)
{
    Word i, one = 1;
    U32 c = reserve_run(&one);
    if (!c || !chain(c, 1, MASK, 1))
        return 0;
    clear_words(buf, SECTOR);
    for (i = 0; i < disk.spc; i++)
        if (!wr(first(c) + i))
            return 0;
    if (tail && !chain(tail, 1, c, 0))
        return 0;
    return c;
}
/* Create a root child, leaving the parent sector ready for publication.
 * A VFAT caller adds the long entries before committing that sector. */
static U32 new_folder(U32 page, Word offset, const char *alias)
{
    U32 c = directory_cluster(0);
    if (!c)
        return 0;
    dir_entry(buf, 0, ".          ", 16, c, 0);
    dir_entry(buf, 32, "..         ", 16, 0, 0);
    if (!wr(first(c)) || !rd(page))
        return 0;
    dir_entry(buf, offset, alias, 16, c, 0);
    return c;
}
/* With name == NULL, enumerate this directory. Otherwise return 1 on
 * match, 0 on absence, with an optional free entry for creation. */
static Word lookup(U32 c, const char *name, File *f, Word create)
{
    U32 hops = 0;
    Word i, j;
    f->entry = f->first = f->size = 0;
    f->attr = f->offset = 0;
    Word lfn = 0;
    while (valid(c) && hops++ < disk.clusters) {
        U32 next;
        for (i = 0; i < disk.spc; i++) {
            U32 a = first(c) + i;
            if (!rd(a))
                return 0;
            for (j = 0; j < 512; j += 32) {
                Word ch = octet(buf, j), attr = octet(buf, j + 11);
                if (!ch || ch == 229) {
                    lfn = 0;
                    if (create && !f->entry) {
                        f->entry = a;
                        f->offset = j;
                    }
                    if (!ch) {
                        /* A zero entry ends the directory. Do not expose stale
                         * entries past it when consuming the final slot. */
                        if (create && f->entry == a && f->offset == j && j == 480) {
                            U32 after = 0;
                            if (i + 1 < disk.spc)
                                after = a + 1;
                            else {
                                U32 following = link_of(c);
                                if (valid(following))
                                    after = first(following);
                                else if (following < END)
                                    io_error = 1;
                            }
                            if (after && rd(after) && octet(buf, 0)) {
                                put(buf, 0, 0);
                                wr(after);
                            }
                        }
                        return 0;
                    }
                    continue;
                }
                if (attr == 15) {
                    lfn = 1;
                    continue;
                }
                found_lfn = lfn;
                lfn = 0;
                if (!name) {
                    if (!(attr & 24))
                        index_audio_file(buf, j);
                } else if (match(buf, j, name)) {
                    f->entry = a;
                    f->offset = j;
                    f->first = entry_cluster(j);
                    f->size = little(buf, j + 28);
                    f->attr = attr;
                    return 1;
                }
            }
            progress();
            if (cancelled)
                return 0;
        }
        next = link_of(c);
        if (next >= END) {
            if (create && !f->entry) {
                U32 fresh = directory_cluster(c);
                if (!fresh)
                    return 0;
                f->entry = first(fresh);
            }
            return 0;
        }
        c = next;
    }
    io_error = 1;
    return 0;
}
void enumerate_takes(void)
{
    File f;
    lookup(disk.dir, 0, &f, 0);
}
void unmount(void)
{
    media_volume(0, 0, 0, 0);
    scan_state = SCAN_PENDING;
    freed_clusters = orphan_clusters = 0;
    mounted = unsupported = identified = dirty = queued = run_length = 0;
    count = 0;
    disk.dir = disk.last = disk.next_take = disk.files = disk.folder = 0;
    disk.available = MAX32;
}
static Word geometry(U32 base, U32 length)
{
    U32 total, offset, res;
    Word flags;
    if (get16(buf, 510) != 0xaa55 || get16(buf, 11) != 512)
        return 0;
    disk.spc = octet(buf, 13);
    copies = octet(buf, 16);
    if (!disk.spc || disk.spc > 128 || (disk.spc & (disk.spc - 1)) || !copies || copies > 2)
        return 0;
    for (shift = 0; (1u << shift) != disk.spc; shift++) {
    }
    res = get16(buf, 14);
    /* Reject legacy fixed-root and 16-bit size fields, even if the
     * partition table claims FAT32. */
    if (get16(buf, 17) || get16(buf, 19) || get16(buf, 22) || get16(buf, 42))
        return 0;
    total = little(buf, 32);
    fat_size = little(buf, 36);
    /* Check even damaged BPBs without wrapping a 32-bit sector sum. */
    if (!res || total > length || res >= total || !fat_size || fat_size > (total - res) / 2)
        return 0;
    offset = res + fat_size + (copies == 2 ? fat_size : 0);
    disk.clusters = (total - offset) >> shift;
    if (disk.clusters < 65525UL || disk.clusters > 0x0fffffedUL ||
        fat_size <= ((disk.clusters + 1) >> FAT_SHIFT))
        return 0;
    data = base + offset;
    fat = base + res;
    disk.root = little(buf, 44);
    if (!valid(disk.root))
        return 0;
    flags = get16(buf, 40);
    if (flags & 128) {
        if ((flags & 15) >= copies)
            return 0;
        if (flags & 1)
            fat += fat_size;
        copies = 1;
    }
    info = get16(buf, 48);
    if (info && info < res) {
        Word backup = get16(buf, 50);
        if (backup && backup < res - info)
            backup_info = base + info + backup;
        info += base;
    } else
        info = 0;
    return 1;
}
/* The original folder is slot zero. The same eight bytes appear on the
 * LCD and in the FAT short name, padded with a blank extension on disk. */
void folder_name(char *name, Word folder)
{
    const char *stem = folder ? "FOLDER00" : "H4NTAKES";
    Word i;
    for (i = 0; i < 8; ++i)
        name[i] = stem[i];
    if (folder)
        decimal_field(name + 6, 2, folder);
    name[8] = 0;
}
static void folder_entry(char *name, Word folder)
{
    folder_name(name, folder);
    name[8] = name[9] = name[10] = ' ';
    name[11] = 0;
}
/* Keep the original short aliases so older firmware and the numbered
 * folder preference still resolve the exact same directories. */
/* Two ASCII characters per DSP word. An empty cache entry uses its alias. */
static Word titles[LAST_FOLDER+1][(VOICE_WIDTH+2)/2];
static void cache_title(Word folder, const char *s)
{
    string_at(titles[folder],0,s);
    put(titles[folder],(Word)strlen(s),0);
}
void folder_title(char *s, Word folder)
{
    Word i;
    if (!octet(titles[folder],0)) {
        folder_name(s,folder);
        return;
    }
    for (i=0; i<=VOICE_WIDTH; ++i)
        if (!(s[i]=(char)octet(titles[folder],i)))
            break;
}
static Word name_sum(Word pos)
{
    Word i, sum=0;
    for (i=0; i<11; ++i)
        sum = (((sum & 1)<<7) + (sum>>1) + octet(buf,pos+i)) & 255;
    return sum;
}
static Word name_unit(Word i)
{
    return i<5 ? 1+2*i : i<11 ? 14+2*(i-5) : 28+2*(i-11);
}
static Word allowed_char(Word ch)
{
    return (ch>='A' && ch<='Z') || (ch>='0' && ch<='9') || ch==' ' || ch=='-';
}
static Word folder_index(Word pos)
{
    Word a, b;
    if (match(buf,pos,"H4NTAKES   "))
        return 0;
    if (!match(buf,pos,"FOLDER") || !match(buf,pos+8,"   "))
        return LAST_FOLDER+1;
    a=octet(buf,pos+6);
    b=octet(buf,pos+7);
    if (a=='0' && b>='1' && b<='9')
        return b-'0';
    return a=='1' && b=='0' ? 10 : LAST_FOLDER+1;
}
typedef struct {
    U32 page, empty, following, tail;
    Word marker;
    Word offset, prefix, conflict, blocked, creating, folder, occupied;
} Rename;

/* Only one or two VFAT entries can represent our 20-character subset.
 * An unrecognised chain is never discarded to make room for a new name. */
static Word inspect_names(const char *wanted, Rename *r)
{
    U32 c=disk.root, hops=0;
    Word i, j, k, n=0, seq=0, sum=0, invalid=0, pending=0;
    char text[27];
    if (!wanted)
        memset(titles,0,sizeof titles);
    while (valid(c) && hops++<disk.clusters) {
        for (i=0; i<disk.spc; ++i) {
            U32 page=first(c)+i;
            if (!rd(page))
                return 0;
            for (j=0; j<512; j+=32) {
                Word ch=octet(buf,j), attr=octet(buf,j+11), id, good;
                if (!ch) {
                    if (wanted && !pending) {
                        r->empty=page;
                        r->marker=j;
                        if (i+1 < disk.spc)
                            r->following=page+1;
                        else
                            r->tail=c;
                    }
                    return 1;
                }
                if (ch==229) {
                    pending=0;
                    continue;
                }
                if (attr==15) {
                    if (!pending) {
                        n=seq=ch & 63;
                        sum=octet(buf,j+13);
                        invalid=(ch!=65 && ch!=66);
                        text[0]=text[26]=0;
                    }
                    pending=1;
                    if (!seq || (ch&63)!=seq || (seq!=n && ch!=seq) ||
                        octet(buf,j+13)!=sum || octet(buf,j+12) || get16(buf,j+26))
                        invalid=1;
                    if (invalid)
                        continue;
                    --seq;
                    for (k=0; k<13; ++k) {
                        Word v=get16(buf,j+name_unit(k));
                        if (v>='a' && v<='z')
                            v-='a'-'A';
                        if (v && v!=65535u && !allowed_char(v))
                            invalid=1;
                        text[13*seq+k]=v==65535u ? 0 : (char)v;
                    }
                    if (n==1)
                        text[13]=0;
                    continue;
                }
                good=pending && !invalid && !seq && sum==name_sum(j) &&
                     text[0] && strlen(text)<=VOICE_WIDTH;
                id=folder_index(j);
                if (!wanted) {
                    if (good && id<=LAST_FOLDER && (attr&24)==16)
                        cache_title(id,text);
                } else if (!r->creating && id==disk.folder) {
                    if (r->page || !disk.dir || entry_cluster(j)!=disk.dir ||
                        (attr&25)!=16 || (pending && (!good || j<32*n)))
                        r->blocked=1;
                    r->page=page;
                    r->offset=j;
                    r->prefix=pending ? n : 0;
                } else {
                    if (id<=LAST_FOLDER)
                        r->occupied |= 1u << id;
                    if (good && !strcmp(wanted,text))
                        r->conflict=1;
                    if (match(buf,j+8,"   ")) {
                        for (k=0; k<8; ++k) {
                            ch=octet(buf,j+k);
                            text[k]=(char)(ch>='a' && ch<='z' ? ch-32 : ch);
                        }
                        while (k && text[k-1]==' ')
                            --k;
                        text[k]=0;
                        if (!strcmp(wanted,text))
                            r->conflict=1;
                    }
                }
                pending=0;
            }
            progress();
            if (io_error || cancelled)
                return 0;
        }
        if (wanted && !pending)
            r->tail=c;
        c=link_of(c);
        if (c>=END)
            return 1;
        if (wanted)
            r->tail=0;
    }
    return 0;
}

/* Start a new name on a fresh sector if its alias, long entries and end
 * marker don't fit. Establish the new end before retiring the old one.
 * A failure between writes leaves an empty tail, never visible stale data. */
static Word extend_names(Rename *r)
{
    U32 page=r->following;
    Word j;
    if (!page) {
        if (!r->tail)
            return NAME_NO_ROOM;
        /* Do not overwrite an unexpected or cyclic cluster link. */
        if (link_of(r->tail)<END)
            return io_error ? NAME_IO : NAME_BLOCKED;
        U32 fresh = directory_cluster(r->tail);
        if (!fresh)
            return NAME_IO;
        page=first(fresh);
    } else {
        if (!rd(page))
            return NAME_IO;
        put(buf,0,0);
        if (!wr(page))
            return NAME_IO;
    }
    if (r->empty) {
        if (!rd(r->empty) || octet(buf,r->marker))
            return NAME_IO;
        for (j=r->marker; j<512; j+=32)
            put(buf,j,229);
        if (!wr(r->empty))
            return NAME_IO;
    }
    r->empty=page;
    return NAME_OK;
}

/* Use a single root-sector update. Never expose a second live alias or
 * touch the take files. Leave an end marker if we consume the old one. */
static Word place_name(const char *s, Word length, Rename *r, U32 page)
{
    Word saved[16], entries=(length+12)/13, j, k, start=0, free_slots=0, end=512;
    Word sum, one=1, old=r->offset, first_old=old-32*r->prefix;
    U32 dir=r->creating ? 0 : disk.dir;
    char alias[12];
    folder_entry(alias,r->folder);
    if (!rd(page))
        return NAME_IO;
    if (dir) {
        if (!match(buf,old,alias) || entry_cluster(old)!=dir)
            return NAME_IO;
        copy_words(saved,buf+old/2,16);
    }
    for (j=0; j<512; j+=32) {
        Word ch=octet(buf,j);
        if (!ch && j<end)
            end=j;
        if (j>=end || ch==229 || (dir && j>=first_old && j<=old)) {
            if (free_slots++==0)
                start=j;
            if (free_slots==entries+1)
                break;
        } else
            free_slots=0;
    }
    if (j>=512 || (j>=end && j==480))
        return NAME_NO_ROOM;
    if (!dir) {
        dir = new_folder(page, j, alias);
        if (!dir)
            return NAME_IO;
    } else {
        for (k=first_old; k<=old; k+=32)
            put(buf,k,229);
        copy_words(buf+j/2,saved,16);
    }
    if (j>=end)
        put(buf,j+32,0);
    sum=name_sum(j);
    for (one=1; j>start; ++one) {
        j-=32;
        clear_words(buf+j/2,16);
        put(buf,j,one | (one==entries ? 64 : 0));
        put(buf,j+11,15);
        put(buf,j+13,sum);
        for (k=0; k<13; ++k) {
            Word at=13*(one-1)+k;
            set16(buf,j+name_unit(k),at<length ? (Word)s[at] : at==length ? 0 : 65535u);
        }
    }
    if (!wr(page))
        return NAME_IO;
    if (!sync_info())
        return NAME_IO;
    disk.dir=dir;
    disk.folder=r->folder;
    cache_title(r->folder,s);
    return !r->creating || scan_takes() ? NAME_OK : NAME_IO;
}

static Word save_folder_name(const char *s, Word creating)
{
    Rename r;
    char alias[9];
    Word i, len=(Word)strlen(s);
    if (!mounted || absent || io_error || cancelled || run_length || mode!=MONITOR)
        return NAME_IO;
    if (!len || len>VOICE_WIDTH || *s==' ' || s[len-1]==' ')
        return NAME_INVALID;
    for (i=0; i<len; ++i)
        if (!allowed_char(s[i]))
            return NAME_INVALID;
    if (!strcmp(s,"CON") || !strcmp(s,"PRN") || !strcmp(s,"AUX") || !strcmp(s,"NUL") ||
        (len==4 && s[3]>='1' && s[3]<='9' && (!strncmp(s,"COM",3) || !strncmp(s,"LPT",3))))
        return NAME_INVALID;
    memset(&r,0,sizeof r);
    r.creating=creating;
    r.folder=creating ? 0 : disk.folder;
    for (i=0; i<=LAST_FOLDER; ++i) {
        folder_name(alias,i);
        if (!strcmp(alias,s)) {
            if (creating && i)
                r.folder=i;
            else if (creating || i!=disk.folder)
                return NAME_TAKEN;
            len=0; /* Restore the original alias without a redundant long name. */
        }
    }
    if (!same_medium() || !inspect_names(s,&r) || io_error || cancelled)
        return NAME_IO;
    if (r.conflict)
        return NAME_TAKEN;
    if (creating) {
        /* Never reuse an occupied alias, even for an empty directory.
         * Choose only at SAVE, leaving the current take list alone on cancel. */
        if (!r.folder) {
            for (i=1; i<=LAST_FOLDER; ++i)
                if (!(r.occupied & (1u << i))) {
                    r.folder=i;
                    break;
                }
            if (!r.folder)
                return NAME_NO_SLOT;
        }
        if (r.occupied & (1u << r.folder))
            return NAME_TAKEN;
    } else if (r.blocked || (disk.dir && !r.page))
        return NAME_BLOCKED;
    if (!r.page && (!r.empty || r.marker+32*((len+12)/13+2)>512)) {
        Word status=extend_names(&r);
        if (status!=NAME_OK)
            return status;
    }
    return place_name(s,len,&r,r.page ? r.page : r.empty);
}
Word rename_folder(const char *s) { return save_folder_name(s,0); }
Word create_folder(const char *s) { return save_folder_name(s,1); }
static Word load_folder(Word folder)
{
    File f;
    char name[12];
    U32 dir = 0;
    folder_entry(name, folder);
    if (lookup(disk.root, name, &f, 0)) {
        U32 next;
        if ((f.attr & 24) != 16 || !valid(f.first) || f.first == disk.root)
            return 0;
        next = link_of(f.first);
        if (next == f.first || (next < END && !valid(next)))
            return 0;
        dir = f.first;
    }
    if (io_error || cancelled)
        return 0;
    disk.dir = dir;
    disk.folder = folder;
    return scan_takes();
}
Word select_folder(Word folder)
{
    if (!mounted || folder > LAST_FOLDER || run_length || mode == CAPTURE ||
        mode == LISTEN || mode == PAUSED)
        return 0;
    return load_folder(folder);
}
Word mount_card(void)
{
    Word i, ok;
    unmount();
    io_error = cancelled = full = 0;
    if (absent || !sd_init() || !rd(0))
        return 0;
    copy_words(signature, buf, SECTOR);
    identified = 1;
    boot_lba = backup_info = 0;
    /* BPB_TotSec32 can describe at most MAX32 sectors. */
    ok = geometry(0, last_lba == MAX32 ? MAX32 : last_lba + 1);
    /* Accept an unpartitioned volume or the first valid FAT32 primary. */
    if (!ok && get16(signature, 510) == 0xaa55) {
        for (i = 446; i < 510; i += 16) {
            Word type = octet(signature, i + 4);
            U32 base, len;
            if (type != 11 && type != 12)
                continue;
            base = little(signature, i + 8);
            len = little(signature, i + 12);
            if (!base || !card_range(base, len))
                continue;
            if (!rd(base))
                return 0;
            if (geometry(base, len)) {
                boot_lba = base;
                ok = 1;
                break;
            }
        }
    }
    if (!ok) {
        unsupported = 1;
        return 0;
    }
    media_volume(boot_lba, fat, fat_size, copies);
    if (auto_cleanup && memory_ok())
        media_expand();
    boot_hash = crc_words(0, buf, SECTOR);
    disk.next = 2;
    if (info) {
        if (!rd(info))
            return 0;
        if (!info_ok())
            info = 0;
        else {
            U32 n = little(buf, 488), hint = little(buf, 492);
            if (n <= disk.clusters)
                disk.available = n;
            if (valid(hint))
                disk.next = hint;
        }
    }
    /* Count free clusters when FSInfo has no valid free count. */
    if (disk.available == MAX32) {
        U32 c;
        disk.available = 0;
        progress_begin(disk.clusters);
        for (c = 2; valid(c); c++) {
            if (!link_of(c)) {
                if (!disk.available)
                    disk.next = c;
                ++disk.available;
            }
            /* IDs start at 2, so cluster 257 completes the first group. */
            if ((c & 255) == 1)
                progress_advance(256);
            if (io_error || cancelled)
                return 0;
        }
        if (disk.clusters & 255) {
            progress_advance((Word)(disk.clusters & 255));
            if (cancelled)
                return 0;
        }
    }
    if (!inspect_names(0,0))
        return 0;
    mounted = 1;
    if (io_error || !load_folder(preferred_folder)) {
        mounted = 0;
        return 0;
    }
    reset_runs();
    return 1;
}
Word same_medium(void)
{
    Word i;
    if (!identified || absent || !sd_identity() || !rd(0))
        goto changed;
    for (i = 0; i < SECTOR; i++)
        if (signature[i] != buf[i])
            goto changed;
    if (mounted && boot_lba && (!rd(boot_lba) || crc_words(0, buf, SECTOR) != boot_hash))
        goto changed;
    return 1;
changed:
    unmount();
    return 0;
}
Word create_take_dir(void)
{
    File f;
    char name[12];
    U32 c;
    if (!mounted)
        return 0;
    if (disk.dir)
        return 1;
    folder_entry(name, disk.folder);
    if (lookup(disk.root, name, &f, 1) || !f.entry || io_error || cancelled)
        return 0;
    c = new_folder(f.entry, f.offset, name);
    if (!c || !wr(f.entry))
        return 0;
    disk.dir = c;
    return 1;
}
Word find_file(const char *s, File *f)
{
    return disk.dir && lookup(disk.dir, s, f, 0) && !(f->attr & 24) && valid(f->first);
}
Word read_open(Reader *r, const char *s)
{
    if (!find_file(s, &r->file))
        return 0;
    r->cluster = r->file.first;
    r->offset = 0;
    r->remaining = (r->file.size >> 9) + !!(r->file.size & 511);
    return 1;
}
/* Advance via FAT links without transferring skipped audio. */
Word skip_sectors(Reader *r, U32 n)
{
    if (n > r->remaining)
        return 0;
    r->remaining -= n;
    Word budget = 64;
    n += r->offset;
    while (n > disk.spc) {
        r->cluster = link_of(r->cluster);
        if (!valid(r->cluster) || io_error)
            return 0;
        n -= disk.spc;
        if (!--budget) {
            budget = 64;
            progress();
        }
        if (cancelled)
            return 0;
    }
    r->offset = (Word)n;
    return 1;
}
/* One physical run. Never speculate past a fragmented FAT link. */
Word read_run(Reader *r, Word *dst, Word n)
{
    Word chunk;
    U32 a;
    if (!n || n > r->remaining)
        return 0;
    if (r->offset == disk.spc) {
        r->cluster = link_of(r->cluster);
        r->offset = 0;
    }
    if (!valid(r->cluster))
        return 0;
    a = first(r->cluster) + r->offset;
    chunk = disk.spc - r->offset;
    if (chunk > n)
        chunk = n;
    r->offset += chunk;
    while (chunk < n && r->offset == disk.spc && valid(r->cluster + 1) &&
           link_of(r->cluster) == r->cluster + 1) {
        ++r->cluster;
        r->offset = n - chunk < disk.spc ? n - chunk : disk.spc;
        chunk += r->offset;
    }
    if (!media_io(a, dst, chunk, READ_FILE_DATA))
        return 0;
    r->remaining -= chunk;
    return chunk;
}
Word read_data(Reader *r, Word *dst, Word n)
{
    if (n > r->remaining)
        return 0;
    while (n) {
        Word chunk = read_run(r, dst, n);
        if (!chunk)
            return 0;
        n -= chunk;
        dst += chunk * SECTOR;
    }
    return 1;
}
/* Keep an uncommitted contiguous tail in RAM. Touch the two FAT
 * copies at a FAT boundary, a discontinuity, checkpoint, split or Stop.
 * A sector write failing before publication leaves the previous directory
 * length alone. Nothing else may allocate while a writer is open. */
static U32 tail, committed, run_start;
static Word room;
/* The free count changes only at FAT commits. During a take, account for
 * the unpublished tail, its spare sectors and the PCM still queued. */
U32 recording_sectors(void)
{
    U32 remaining;
    if (!mounted || disk.available == MAX32)
        return MAX32;
    if (mode != CAPTURE) {
        remaining = disk.available * disk.spc;
        if (!four_track && wavpack == WV_LOSSY)
            return divide(remaining, WV_SECTORS) * WV_SECTORS;
        /* A new file needs a header and at least one audio chunk. */
        return remaining > (U32)(FRAME_WORDS(profile) << four_track) ? remaining : 0;
    }
    if (disk.available < run_length)
        return 0;
    remaining = (disk.available - run_length) * disk.spc + room;
    if (active_wv) {
        Word group = (WV_FRAMES / CHUNK) * FRAME_WORDS(audio_format);
        U32 pending = wv_pending + ((fill + group - 1) / group) * WV_SECTORS;
        /* new_file already reserved the first sector of the first group. */
        if (!frames)
            ++remaining;
        return remaining > pending ? divide(remaining - pending, WV_SECTORS) * WV_SECTORS : 0;
    }
    return remaining > fill ? remaining - fill : 0;
}
void close_writer(void)
{
    run_length = 0;
    reset_runs();
}
static Word flush_tail(void)
{
    if (!run_length)
        return 1;
    if (!chain(run_start, run_length, MASK, 1) || (committed && !chain(committed, 1, run_start, 0)))
        return 0;
    committed = tail;
    run_length = 0;
    return 1;
}
Word new_file(File *f, const char *name)
{
    Word one = 1;
    if (run_length || !disk.dir || lookup(disk.dir, name, f, 1) || !f->entry || io_error ||
        cancelled)
        return 0;
    tail = f->first = run_start = reserve_run(&one);
    if (!tail)
        return 0;
    room = disk.spc - 1;
    committed = 0;
    run_length = 1;
    return 1;
}
Word writable(Word n, Word w)
{
    Word need = n > room ? (n - room + disk.spc - 1) >> shift : 0;
    while (planned < need && left && !io_error && mounted) {
        lookahead();
        progress();
        if (cancelled)
            return 0;
    }
    if (io_error)
        return 0;
    if (planned >= need)
        return n;
    full = 1;
    return (Word)divide(room + (planned << shift), w) * w;
}
Word append_data(File *f, const Word *p, Word n)
{
    while (n) {
        U32 a = first(tail) + disk.spc - room;
        Word k;
        if (room < n && queued && (!room || runs[head].start == tail + 1)) {
            Word clusters = (n - room + disk.spc - 1) >> shift;
            U32 c = reserve_run(&clusters);
            if (!c)
                return 0;
            if (run_length && (c != tail + 1 || (c >> FAT_SHIFT) != (tail >> FAT_SHIFT)))
                if (!flush_tail())
                    return 0;
            if (!run_length)
                run_start = c;
            run_length += clusters;
            tail = c + clusters - 1;
            if (!room)
                a = first(c);
            room += clusters << shift;
        }
        k = room < n ? room : n;
        if (!k || !media_io(a, (Word *)p, k, WRITE_SECTORS))
            return 0;
        room -= k;
        n -= k;
        p += k * SECTOR;
        f->size += (U32)k << 9;
    }
    return 1;
}
Word publish(File *f, const char *name, U32 size, const Word *header)
{
    Word i = f->offset;
    if (run_length && !flush_tail())
        return 0;
    if (!media_io(first(f->first), (Word *)header, 1, WRITE_SECTORS) || !rd(f->entry))
        return 0;
    if (octet(buf, i) && octet(buf, i) != 229 &&
        (!match(buf, i, name) || entry_cluster(i) != f->first))
        return 0;
    dir_entry(buf, i, name, 32, f->first, size);
    return wr(f->entry);
}
Word save_small(const char *name, const Word *p, Word length)
{
    File f;
    return new_file(&f, name) && publish(&f, name, length, p);
}

/* After the read-only cross-link and mirror check, detach each directory
 * entry before freeing its clusters. An interrupted release can leave
 * orphans, never a live file pointing into newly reusable space. */
static Word remove_file(const File *f)
{
    U32 c = f->first;
    if (!rd(f->entry) || entry_cluster(f->offset) != c || !valid(c))
        return 0;
    put(buf, f->offset, 229);
    if (!wr(f->entry))
        return 0;
    while (valid(c)) {
        U32 a = fat + (c >> FAT_SHIFT);
        if (!rd(a))
            return 0;
        do {
            Word off = index_of(c);
            U32 next = fat_value(buf, off);
            set_link(off, 0);
            c = next;
            if (disk.available != MAX32)
                ++disk.available;
        } while (valid(c) && fat + (c >> FAT_SHIFT) == a);
        if (!write_mirrors(a))
            return 0;
        progress();
        if (cancelled)
            return 0;
    }
    return c >= END;
}
/* Only detach the entry just created by this operation. Never find and
 * delete an old file by name, even after an interrupted test. */
Word discard_scratch(const File *f, const char *name)
{
    if (!same_medium() || !rd(f->entry) || !match(buf, f->offset, name) ||
        little(buf, f->offset + 28) != f->size || !remove_file(f))
        return 0;
    return sync_info();
}
/* Delete only exact short file entries, never an alias for a long name. */
static Word plain_file(const char *name, File *file)
{
    return find_file(name, file) && !found_lfn && !(file->attr & ~32u);
}
Word delete_take(Word id)
{
    /* Slot zero is idle throughout the scan. Collect exact short entries
     * before touching the directory, including only recognized companions. */
    File *files = (File *)slot(0);
    Word i, n = 0;
    char name[12];
    if (mode != MONITOR || !mounted || !id || !same_medium())
        return 0;
    cancelled = 0;
    scan_release();
    scan_state = SCAN_PENDING;
    delete_check = 1;
    while (scan_state < SCAN_RECLAIM && mounted && !cancelled && !absent && !io_error) {
        scan_slice();
        progress();
    }
    delete_check = 0;
    if ((scan_state != SCAN_DONE && scan_state != SCAN_RECLAIM) || cancelled ||
        !same_medium() || describe_take(id) != GOOD)
        return 0;
    for (i = 0; i < take_parts; ++i) {
        U32 expected;
        Word status;
        name_audio(name, id, i, take_wv);
        if (!plain_file(name, &files[n]))
            return 0;
        ++n;
        status = read_checksum(id, i, take_wv, &expected);
        if (status == SD_FAIL || status == CANCELLED)
            return 0;
        if (status == GOOD) {
            name_take(name, id, i, "SFV");
            if (!plain_file(name, &files[n]))
                return 0;
            ++n;
        }
    }
    name_take(name, id, 0, "TXT");
    if (plain_file(name, &files[n]) &&
        valid(files[n].first) && files[n].size >= 24 && files[n].size <= 512 &&
        media_io(first(files[n].first), block, 1, READ_FILE_DATA) &&
        match(block, 0, "Recording errors:\nRate: "))
        ++n;
    if (io_error || cancelled || !same_medium())
        return 0;
    scan_state = SCAN_PENDING;
    reset_runs();
    if (!write_info(MAX32))
        goto failed;
    dirty = 1;
    while (n)
        if (!remove_file(&files[--n]))
            goto failed;
    if (sync_info() && scan_takes())
        return 1;
failed:
    unmount();
    io_error = 1;
    return 0;
}
