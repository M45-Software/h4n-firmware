/* SPDX-License-Identifier: MIT */
#include "fat_internal.h"

/* The primary and its backup must receive exactly the same sector. */
static Word write_pair(U32 primary, U32 backup)
{
    return media_io(primary, block, 1, WRITE_SECTORS) &&
           media_io(backup, block, 1, WRITE_SECTORS);
}

/* Quick format. Only reached from the second, fresh REC edge. The
 * identity check includes the CID and sector zero captured at mount. */
Word format_card(void)
{
    Word *buf = block;
    Word spc = 64, i;
    U32 length, clusters, sz, a;
    if (last_lba < 8388608UL - 1 || !same_medium())
        return 0;
    length = last_lba - 2048 + 1;
    if (length < 8388608UL)
        spc = 32;
    /* Round up without adding to a nearly full-width sector count. */
    sz = 1 + divide(length - 32 - 1, 128UL * spc + 1);
    clusters = divide(length - 32 - 2 * sz, spc);
    if (clusters < 65525UL || clusters + 2 > 128 * sz)
        return 0;
    unmount();
    /* Count the clearing pass plus eight final metadata sector writes. */
    progress_begin(32 + 2 * sz + spc + 8);
    clear_words(buf, SECTOR);
    clear_words(slot(0), BURST * SECTOR);
    for (a = 2048; a < 2080 + 2 * sz + spc;) {
        U32 remaining = 2080 + 2 * sz + spc - a;
        Word n = remaining > BURST ? BURST : (Word)remaining;
        if (!media_io(a, slot(0), n, WRITE_SECTORS))
            return 0;
        a += n;
        progress_advance(n);
        if (cancelled)
            return 0;
    }
    le(buf, 0, 0x009058ebUL);
    string_at(buf, 3, "MSDOS5.0");
    set16(buf, 11, 512);
    put(buf, 13, spc);
    set16(buf, 14, 32);
    put(buf, 16, 2);
    put(buf, 21, 248);
    set16(buf, 24, 63);
    set16(buf, 26, 255);
    le(buf, 28, 2048);
    le(buf, 32, length);
    le(buf, 36, sz);
    le(buf, 44, 2);
    set16(buf, 48, 1);
    set16(buf, 50, 6);
    put(buf, 64, 128);
    put(buf, 66, 41);
    le(buf, 67, last_lba ^ ticks);
    string_at(buf, 71, "H4N_REC    FAT32   ");
    set16(buf, 510, 0xaa55);
    if (!write_pair(2048, 2054))
        return 0;
    clear_words(buf, SECTOR);
    le(buf, 0, 0x41615252UL);
    le(buf, 484, 0x61417272UL);
    le(buf, 488, clusters - 1);
    le(buf, 492, 3);
    le(buf, 508, 0xaa550000UL);
    if (!write_pair(2049, 2055))
        return 0;
    clear_words(buf, SECTOR);
    le(buf, 0, END);
    le(buf, 4, MASK);
    le(buf, 8, MASK);
    if (!write_pair(2080, 2080 + sz))
        return 0;
    dir_entry(buf, 0, "H4N_REC    ", 8, 0, 0);
    if (!media_io(2080 + 2 * sz, buf, 1, WRITE_SECTORS))
        return 0;
    /* Publish the replacement partition table last. */
    clear_words(buf, SECTOR);
    put(buf, 446 + 4, 12);
    for (i = 1; i <= 3; i++) {
        put(buf, 446 + i, 255);
        put(buf, 450 + i, 255);
    }
    le(buf, 454, 2048);
    le(buf, 458, length);
    set16(buf, 510, 0xaa55);
    if (!media_io(0, buf, 1, WRITE_SECTORS))
        return 0;
    if (!mount_card())
        return 0;
    progress_percent = 100;
    return 1;
}
