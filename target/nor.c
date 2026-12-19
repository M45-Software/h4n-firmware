/* SPDX-License-Identifier: MIT */
#include "audio.h"
#include "preferences.h"

/* All addresses are C55x data WORDS. Execute entirely from RAM.
 * Only the two dedicated journal sectors can be programmed or erased. */
#define BASE 0x200000UL
#define JOURNAL 0x2f0000UL
#define SPARE 0x2e8000UL
#define APP 0x220000UL
#define MANIFEST (SPARE - 64UL)
static U32 sector(Word bank)
{
    return bank ? SPARE : JOURNAL;
}
static Word flash_read(U32 address)
{
    return *(volatile Word *)address;
}
static void flash_command(U32 address, Word value)
{
    *(volatile Word *)address = value;
}
static Word known_map;
static Word nor_writable;

static U32 fingerprint(U32 start, U32 words)
{
    Word data[64], i;
    U32 crc = 0;
    /* Do not increment a C55x pointer through a 64K-word boundary. */
    while (words) {
        for (i = 0; i < LEN(data); ++i)
            data[i] = flash_read(start + i);
        crc = crc_words(crc, data, LEN(data));
        start += LEN(data);
        words -= LEN(data);
    }
    return crc;
}
static void unlock(Word command)
{
    flash_command(BASE + 0x555, 0xaa);
    flash_command(BASE + 0x2aa, 0x55);
    flash_command(BASE + 0x555, command);
}
static Word geometry(void)
{
    /* Am29LV160D and EN29LV160A, x16 CFI offsets. The top-boot ID determines order. */
    static const Word regions[] = {4, 0,0,64,0, 1,0,32,0, 0,0,128,0, 30,0,0,1};
    Word i;
    if (flash_read(BASE + 0x10) != 'Q' || flash_read(BASE + 0x11) != 'R' ||
        flash_read(BASE + 0x12) != 'Y' || flash_read(BASE + 0x13) != 2 ||
        flash_read(BASE + 0x14) || flash_read(BASE + 0x27) != 21 ||
        flash_read(BASE + 0x28) != 2 || flash_read(BASE + 0x29))
        return 0;
    for (i = 0; i < LEN(regions); ++i)
        if (flash_read(BASE + 0x2c + i) != regions[i])
            return 0;
    return 1;
}
Word nor_probe(void)
{
    Word protected_block, compatible, installed;
    nor_vendor = nor_device = known_map = 0;
    nor_writable = 0;
    nor_problem = "NOR map";
    /* Check the boot prefix and recognize only System 1.90 or our
     * application layout. MANIFEST is the last 128 bytes before SPARE.
     * The installed candidate must also match the entire original loader. */
    if (fingerprint(BASE, 128) != 0x67bdf70fUL)
        return NOR_UNAVAILABLE;
    installed = flash_read(MANIFEST) == 0x4d34 && flash_read(MANIFEST + 1) == 0x3541;
    if (installed) {
        if (flash_read(APP) || flash_read(APP + 1) != 0x200 ||
            fingerprint(BASE, APP - BASE) != 0x04fa34d8UL ||
            fingerprint(0x2fe000UL, 0x2000) != 0x21d1cfb7UL)
            return NOR_UNAVAILABLE;
    } else if (fingerprint(APP, 128) != 0x566a44e4UL ||
               fingerprint(0x299000UL, 128) != 0xa1709e88UL ||
               fingerprint(0x2fff80UL, 128) != 0xe0c5864cUL)
        return NOR_UNAVAILABLE;
    unlock(0x90);
    nor_vendor = flash_read(BASE);
    nor_device = flash_read(BASE + 1);
    /* EN29LV160A table 9 specifies XX00 / XX01 in word mode. */
    protected_block = (flash_read(JOURNAL + 2) | flash_read(SPARE + 2)) & 0xff;
    flash_command(BASE, 0xf0);
    nor_problem = "NOR ID";
    /* 007F is a valid manufacturer response on the H4n. Require a
     * populated ID byte and the top-boot device, then verify CFI below. */
    if (!(nor_vendor & 0xff) || (nor_vendor & 0xff) == 0xff || nor_device != 0x22c4)
        return NOR_UNAVAILABLE;
    flash_command(BASE + 0x55, 0x98);
    compatible = geometry();
    flash_command(BASE, 0xf0);
    nor_problem = "NOR CFI";
    if (!compatible || fingerprint(BASE, 128) != 0x67bdf70fUL)
        return NOR_UNAVAILABLE;
    known_map = 1;
    /* Exclude only our journal and the two mutable stock settings sectors. */
    nor_problem = protected_block ? "NOR locked" : "NOR CRC";
    if (protected_block || fingerprint(0x2f8000UL, 0x4000) != 0x1b43eabdUL)
        return NOR_READ_ONLY;
    if (installed)
        compatible = fingerprint(APP, MANIFEST - APP) ==
                     (((U32)flash_read(MANIFEST + 2) << 16) | flash_read(MANIFEST + 3));
    else
        compatible = fingerprint(BASE, SPARE - BASE) == 0xc4d5cfa7UL &&
                     fingerprint(0x2fe000UL, 0x2000) == 0x776619beUL;
    if (compatible) {
        nor_problem = 0;
        nor_writable = 1;
        return NOR_APPEND;
    }

    return NOR_READ_ONLY;
}
Word nor_read(Word bank, Word offset)
{
    return known_map && bank < 2 && offset < PREF_WORDS ? flash_read(sector(bank) + offset) : 0xffff;
}
Word nor_program(Word bank, Word offset, Word value)
{
    U32 address = sector(bank) + offset;
    Word start, limit = 65535u;
    if (!nor_writable || bank > 1 || offset >= PREF_WORDS || value == 0xffff || flash_read(address) != 0xffff)
        return 0;
    /* System 1.90 at D7523B..D75273 brackets each program with F0.
     * Only append to erased words in our own sector. */
    flash_command(BASE, 0xf0);
    start = ticks;
    unlock(0xa0);
    flash_command(address, value);
    do {
        Word data = flash_read(address);
        if (((data ^ value) & 0x80) && !(data & 0x20))
            continue;
        /* DQ7 may change alongside DQ5. Sample it again, then check
         * the whole word. The caller verifies it again after reset. */
        if (!((flash_read(address) ^ value) & 0x80) && flash_read(address) == value) {
            flash_command(BASE, 0xf0);
            return 1;
        }
        break;
    } while (--limit && TICKS(start) < 5);
    nor_writable = 0;
    flash_command(BASE, 0xf0);
    return 0;
}

/* AMD-compatible sector erase, x16 addresses. Never accept a raw
 * address. The journal checks ownership and the surviving copy first. */
Word nor_erase(Word bank)
{
    U32 address = sector(bank), limit = 120000000UL;
    Word start, i;
    if (!nor_writable || bank > 1 || (mode != MONITOR && mode != SILENT))
        return 0;
    flash_command(BASE, 0xf0);
    start = ticks;
    unlock(0x80);
    flash_command(BASE + 0x555, 0xaa);
    flash_command(BASE + 0x2aa, 0x55);
    flash_command(address, 0x30);
    do {
        Word data = flash_read(address);
        if (data & 0xa0) {
            if (!(flash_read(address) & 0x80))
                break;
            flash_command(BASE, 0xf0);
            for (i = 0; i < PREF_WORDS; ++i)
                if (flash_read(address + i) != 0xffff)
                    goto failed;
            return 1;
        }
        if (!(limit & 255))
            service_audio();
    } while (--limit && TICKS(start) < 12000);
failed:
    flash_command(BASE, 0xf0);
    nor_writable = 0;
    return 0;
}

/* Read-only window into the two stock copies. No raw addresses exposed. */
Word stock_word(Word bank, Word offset)
{
    if (!known_map || bank > 1 || offset > 0xf71)
        return 0xffff;
    return flash_read((bank ? 0x2fd000UL : 0x2fc000UL) + offset);
}
