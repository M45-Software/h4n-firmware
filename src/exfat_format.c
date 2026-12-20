/* SPDX-License-Identifier: MIT */
#include "exfat.h"
#include "fat_internal.h"
#include "exfat_upcase.h"

enum { PARTITION_START = 2048, BOOT_SECTORS = 12, FAT_OFFSET = 2048 };

static Word write_format(U32 lba, Word *page, Word sectors)
{
    if (!media_io(lba, page, sectors, WRITE_SECTORS))
        return 0;
    progress_advance(sectors);
    return !cancelled;
}

static Word clear_format(U32 lba, U32 sectors)
{
    Word *zeros = slot(0);
    clear_words(zeros, BURST * SECTOR);
    while (sectors) {
        Word n = sectors > BURST ? BURST : (Word)sectors;
        if (!write_format(lba, zeros, n))
            return 0;
        lba += n;
        sectors -= n;
    }
    return 1;
}

static Word write_boot(U32 volume, U32 fat_size, U32 heap, U32 clusters,
                       U32 root, Word shift, Word used)
{
    Word page, i;
    U32 sum = 0;
    clear_words(block, SECTOR);
    put(block, 0, 0xeb);
    put(block, 1, 0x76);
    put(block, 2, 0x90);
    string_at(block, 3, "EXFAT   ");
    le(block, 64, PARTITION_START);
    le(block, 72, volume);
    le(block, 80, FAT_OFFSET);
    le(block, 84, fat_size);
    le(block, 88, heap);
    le(block, 92, clusters);
    le(block, 96, root);
    le(block, 100, last_lba ^ ticks);
    set16(block, 104, 0x0100);
    put(block, 108, 9);
    put(block, 109, shift);
    put(block, 110, 1);
    put(block, 111, 0x80);
    put(block, 112, (Word)divide(100UL * used, clusters));
    set16(block, 510, 0xaa55);
    for (page = 0; page < BOOT_SECTORS; ++page) {
        if (page) {
            clear_words(block, SECTOR);
            if (page <= 8)
                le(block, 508, 0xaa550000UL);
            if (page == 11)
                for (i = 0; i < 512; i += 4)
                    le(block, i, sum);
        }
        if (page < 11)
            for (i = 0; i < 512; ++i)
                if (page || (i != 106 && i != 107 && i != 112))
                    sum = ((sum >> 1) | (sum << 31)) + octet(block, i);
        if (!write_format(PARTITION_START + BOOT_SECTORS + page, block, 1) ||
            !write_format(PARTITION_START + page, block, 1))
            return 0;
    }
    return 1;
}

Word recommend_exfat(void)
{
    return last_lba >= 62500000UL; /* Physical capacity greater than decimal 32 GB. */
}

Word format_exfat_card(void)
{
    U32 volume, fat_size, heap, clusters, bitmap_bytes, root, data;
    U32 bitmap_lba, upcase_lba, i;
    Word shift, spc, bitmap_clusters, upcase_clusters, used;
    const U32 table_bytes = 2UL * LEN(exfat_upcase);
    if (last_lba < 16384UL - 1 || !same_medium())
        return 0;
    volume = last_lba - PARTITION_START + 1;
    shift = volume >= 62500000UL ? 8 : volume >= 4194304UL ? 6 : 3;
    spc = 1u << shift;

    /* Size the FAT for the maximum possible cluster count before aligning
     * the heap. Recompute the actual count from the remaining capacity. */
    fat_size = ((volume >> shift) + 129) >> 7;
    heap = (FAT_OFFSET + fat_size + 2047UL) & ~2047UL;
    if (heap >= volume)
        return 0;
    clusters = (volume - heap) >> shift;
    bitmap_bytes = (clusters + 7) >> 3;
    bitmap_clusters = (Word)((bitmap_bytes + ((U32)spc << 9) - 1) >> (shift + 9));
    upcase_clusters = (Word)((table_bytes + ((U32)spc << 9) - 1) >> (shift + 9));
    used = bitmap_clusters + upcase_clusters + 1;
    root = used + 1UL;
    if (clusters <= used || root >= 128)
        return 0;

    unmount();
    progress_begin(fat_size + (U32)used * spc + 24 +
                   ((table_bytes + 511) >> 9) + 3);
    data = PARTITION_START + heap;
    bitmap_lba = data;
    upcase_lba = data + (U32)bitmap_clusters * spc;
    if (!clear_format(PARTITION_START + FAT_OFFSET, fat_size) ||
        !clear_format(data, (U32)used * spc))
        return 0;

    clear_words(block, SECTOR);
    le(block, 0, 0xfffffff8UL);
    le(block, 4, MAX32);
    for (i = 2; i <= root; ++i)
        le(block, (Word)i * 4, i == 1UL + bitmap_clusters ||
           i == 1UL + bitmap_clusters + upcase_clusters || i == root ? MAX32 : i + 1);
    if (!write_format(PARTITION_START + FAT_OFFSET, block, 1))
        return 0;

    clear_words(block, SECTOR);
    for (i = 0; i < used; ++i) {
        Word offset = (Word)i >> 3;
        put(block, offset, octet(block, offset) | (1u << (i & 7)));
    }
    if (!write_format(bitmap_lba, block, 1))
        return 0;

    for (i = 0; i < LEN(exfat_upcase); i += SECTOR) {
        Word j;
        clear_words(block, SECTOR);
        for (j = 0; j < SECTOR && i + j < LEN(exfat_upcase); ++j)
            set16(block, j * 2u, exfat_upcase[i + j]);
        if (!write_format(upcase_lba + (i >> 8), block, 1))
            return 0;
    }

    clear_words(block, SECTOR);
    put(block, 0, 0x83);
    put(block, 1, 7);
    for (i = 0; i < 7; ++i)
        set16(block, 2 + (Word)i * 2, "H4N_REC"[i]);
    put(block, 32, 0x81);
    le(block, 52, 2);
    le(block, 56, bitmap_bytes);
    put(block, 64, 0x82);
    le(block, 68, 0xe619d30dUL);
    le(block, 84, 2UL + bitmap_clusters);
    le(block, 88, table_bytes);
    if (!write_format(data + ((root - 2) << shift), block, 1) ||
        !write_boot(volume, fat_size, heap, clusters, root, shift, used))
        return 0;

    clear_words(block, SECTOR);
    for (i = 1; i <= 3; ++i) {
        put(block, 446 + (Word)i, 255);
        put(block, 450 + (Word)i, 255);
    }
    put(block, 450, 7);
    le(block, 454, PARTITION_START);
    le(block, 458, volume);
    set16(block, 510, 0xaa55);
    if (!media_io(0, block, 1, WRITE_SECTORS) || !mount_card())
        return 0;
    progress_percent = 100;
    return 1;
}
