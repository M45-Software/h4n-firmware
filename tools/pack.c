// SPDX-License-Identifier: MIT
/* Convert TI C55x COFF2 to RAM and flash images for the original H4n.
 * All addresses here are bytes, including addresses of data sections. */
#include "layout.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned char ram[CODE_BASE + CODE_SIZE], used[sizeof ram], file[4194304];
enum { APP = 0x40000, NOR_END = 0x200000, MANIFEST = 0x1cff80, HEADER = 256 };
static unsigned char out[HEADER + NOR_END - APP];
static unsigned pos = 256;
static uint32_t get16(const unsigned char *p)
{
    return p[0] + 256u * p[1];
}
static uint32_t get32(const unsigned char *p)
{
    return get16(p) + (get16(p + 2) << 16);
}
static void put32(uint32_t n)
{
    out[pos++] = n >> 24;
    out[pos++] = n >> 16;
    out[pos++] = n >> 8;
    out[pos++] = n;
}
static void require(int ok, const char *why)
{
    if (!ok) {
        fprintf(stderr, "pack: %s\n", why);
        exit(1);
    }
}
static void range(unsigned base, const unsigned char *data, unsigned n)
{
    put32(n);
    put32(base);
    memcpy(out + pos, data, n);
    pos += n + (n & 1);
}
static void finish(const char *path, const char *header)
{
    static const char trailer[10] = "8001\0001.9C";
    unsigned i, bytes;
    uint32_t sum = 0;
    FILE *fp;
    memset(out, 0, HEADER);
    memcpy(out, header, strlen(header));
    for (i = 0; i < sizeof trailer; i++) {
        out[pos++] = 0;
        out[pos++] = trailer[i];
    }
    bytes = pos;
    for (i = HEADER; i < bytes; i++)
        sum += out[i];
    pos = HEADER - 4;
    put32(sum);
    fp = fopen(path, "wb");
    require(fp != NULL, "output");
    require(fwrite(out, 1, bytes, fp) == bytes && !fclose(fp), "write failed");
    printf("%s: %u bytes, checksum %08x\n", path, bytes, sum);
}
static void flash_image(const char *path, unsigned end)
{
    /* Fill the original updater's application range. The recorder checks
     * the CRC up to the manifest before allowing settings journal writes. */
    uint32_t crc = 0xffffffffu;
    unsigned i, bit;
    pos = HEADER + MANIFEST - APP;
    require(end <= pos, "application exceeds flash layout");
    memset(out + end, 0xff, sizeof out - end);
    for (i = HEADER; i < pos; i++) {
        crc ^= out[i];
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    put32(0x4d343541u); /* M45A */
    put32(~crc);
    pos = sizeof out - 20;
    finish(path, "H4n System Data - M45 experimental recorder");
}
int main(int argc, char **argv)
{
    /* Board reset, PLL, GPIO power latch and external memory geometry. */
    static const uint32_t setup[] = {0x1c000810, 0xffff0200, 0x340100d4, 0x340000df, 0x08010000,
                                     0x08093000, 0x080c3000, 0x080f4158, 0x0813038f, 0x08140000,
                                     0x08100400, 0x080002a1, 0x08120000};
    unsigned i, j, sections, start, high = 0, bytes, end;
    const unsigned char *model = NULL;
    unsigned model_bytes = 0;
    FILE *fp;
    require(argc == 4, "usage: pack firmware.out BOOT_DATA.BIN SYSTEM.BIN");
    fp = fopen(argv[1], "rb");
    require(fp != NULL, "input");
    bytes = fread(file, 1, sizeof file, fp);
    fclose(fp);
    require(bytes > 22 && bytes < sizeof file && get16(file) == 0xc2, "expected COFF2");
    require(get16(file + 20) == 0x9c && get16(file + 16) == 28 && get32(file + 38) == BOOT_BASE,
            "expected linked C55x entry");
    sections = get16(file + 2);
    start = 22 + get16(file + 16);
    require(start + 48 * sections <= bytes, "section table");
    for (i = 0; i < sections; i++) {
        const unsigned char *s = file + start + 48 * i;
        uint32_t a = get32(s + 8), n = get32(s + 16), off = get32(s + 20);
        int bss = !memcmp(s, ".bss\0", 5);
        if (!n || (get32(s + 40) & 0x12))
            continue; /* NOLOAD or COPY (debug and attributes) */
        if (!memcmp(s, ".debug", 6) || !memcmp(s, ".symtab", 7))
            continue;
        require(a == get32(s + 12), "different load and run addresses");
        if (!memcmp(s, ".voice\0", 7)) {
            require(!model && a == MODEL_BASE && !(n & 1) && n <= MODEL_BYTES, "voice model layout");
            require(off && off < bytes && n <= bytes - off, "missing voice model");
            model = file + off;
            model_bytes = n;
            continue;
        }
        require(a < sizeof ram && n <= sizeof ram - a, "RAM bounds");
        require((a >= BOOT_BASE && a + n <= DATA_BASE + DATA_SIZE) || a >= CODE_BASE, "reserved memory");
        require(memcmp(s, ".cinit", 6) != 0, "unexpected C runtime initializers");
        for (j = a; j < a + n; j++) {
            require(!used[j], "overlap");
            used[j] = 1;
        }
        if (!bss) {
            require(off && off < bytes && n <= bytes - off, "missing section data");
            memcpy(ram + a, file + off, n);
        }
        if (a >= CODE_BASE) {
            if (a + n > high)
                high = a + n;
        }
    }
    require(used[BOOT_BASE] && used[VECTOR_BASE] && used[VECTOR_BASE + VECTOR_SIZE - 1] && used[CODE_BASE], "startup or text missing");
    put32(BOOT_BASE);
    put32(sizeof setup / sizeof *setup);
    for (i = 0; i < sizeof setup / sizeof *setup; i++)
        put32(setup[i]);
    range(BOOT_BASE, ram + BOOT_BASE, BOOT_CLEAR_END - BOOT_BASE);
    range(CODE_BASE, ram + CODE_BASE, high + (high & 1) - CODE_BASE);
    if (model)
        range(MODEL_BASE, model, model_bytes);
    put32(0);
    end = pos;
    while ((pos + 20) % 512)
        out[pos++] = 0xff;
    finish(argv[2], "H4n Boot Data - read-only NOR backup");
    flash_image(argv[3], end);
    return 0;
}
