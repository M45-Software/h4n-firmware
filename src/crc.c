/* SPDX-License-Identifier: MIT */
#include "audio.h"
#define POLY 0xedb88320UL
static U32 table[256];
static U32 step_bit(U32 v)
{
    return (v >> 1) ^ ((v & 1) ? POLY : 0);
}
void crc_init(void)
{
    Word i, j;
    for (i = 0; i < 256; i++) {
        U32 c = i;
        for (j = 0; j < 8; j++)
            c = step_bit(c);
        table[i] = c;
    }
}
U32 crc_words(U32 crc, const Word *p, Word n)
{
    crc = ~crc;
    while (n--) {
        Word v = *p++;
        crc = (crc >> 8) ^ table[(crc ^ (v >> 8)) & 255];
        crc = (crc >> 8) ^ table[(crc ^ v) & 255];
    }
    return ~crc;
}
static U32 multiply(U32 x, U32 y)
{
    U32 p = 0;
    while (x) {
        if (x & 0x80000000UL)
            p ^= y;
        x <<= 1;
        y = step_bit(y);
    }
    return p;
}
/* The header length is only known at close. Fold it into the incremental
 * PCM checksum without re-reading the recording. */
U32 combine(U32 crc, U32 other, U32 bytes)
{
    U32 power = 0x00800000UL;
    while (bytes) {
        if (bytes & 1)
            crc = multiply(power, crc);
        power = multiply(power, power);
        bytes >>= 1;
    }
    return crc ^ other;
}

/* Store each CRC half in the SD word byte order. This removes the
 * cross-byte shifts from the inner loop. The encoder, take indexer
 * and speech recognition never run while Verify owns this overlay. */
#pragma DATA_SECTION(lut, ".verify_fast")
static U32 lut[4][256];
static U32 flip(U32 v)
{
    return ((v & 0x00ff00ffUL) << 8) | ((v >> 8) & 0x00ff00ffUL);
}
Word verify_tables(void)
{
    Word i, j;
    /* The DSP loop uses 16-bit word offsets. Fail closed if a future
     * linker layout moves the overlay outside the first word page. */
    if ((U32)lut > 65536UL - 2048UL)
        return 0;
    for (i = 0; i < 256; ++i) {
        U32 c = table[i];
        for (j = 4; j; --j) {
            lut[j - 1][i] = flip(c);
            c = (c >> 8) ^ table[c & 255];
        }
    }
    return 1;
}

#define LOOK(row, index) (*(const U32 *)(Word)((Word)(U32)lut[row] + ((Word)(index) << 1)))

U32 verify_crc(U32 crc, const Word *p, Word words)
{
    Word n = words >> 1;
    crc = flip(~crc);
    while (n--) {
        Word x = *p++ ^ (Word)crc, y = *p++ ^ (Word)(crc >> 16);
        crc = LOOK(1, x & 255) ^ LOOK(3, y & 255) ^
              LOOK(0, x >> 8) ^ LOOK(2, y >> 8);
    }
    crc = ~flip(crc);
    return (words & 1) ? crc_words(crc, p, 1) : crc;
}
