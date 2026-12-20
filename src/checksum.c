/* SPDX-License-Identifier: MIT */
#include "audio.h"

/* The FAT short name pads the stem to eight bytes. The directory entry
 * requests a lowercase extension, including on case-sensitive exports. */
Word audio_filename(char *out, const char *name, Word wv)
{
    Word n = 0;
    while (n < 8 && name[n] != ' ') {
        out[n] = name[n];
        ++n;
    }
    out[n++] = '.';
    out[n++] = 'w';
    if (!wv)
        out[n++] = 'a';
    out[n++] = 'v';
    out[n] = 0;
    return n;
}

Word save_checksum(Word id, Word index, Word wv, U32 crc)
{
    static const char hex[] = "0123456789ABCDEF";
    char name[12], wav[13];
    Word n, i;
    name_take(name, id, index, "SFV");
    n = audio_filename(wav, name, wv);
    clear_words(block, SECTOR);
    string_at(block, 0, wav);
    put(block, n++, ' ');
    for (i = 0; i < 8; ++i) {
        put(block, n++, hex[crc >> 28]);
        crc <<= 4;
    }
    string_at(block, n, "\r\n");
    return save_small(name, block, n + 2);
}

static Word lower(Word ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
}

/* One SFV record for this exact part. Accept either case and CRLF, LF
 * or no final newline. Never follow a path supplied by a checksum file. */
static Word parse_sfv(const char *name, Word wv, Word length, U32 *expected)
{
    char wav[13];
    Word i, n = audio_filename(wav, name, wv);
    U32 crc = 0;
    if (length && octet(block, length - 1) == '\n') {
        --length;
        if (length && octet(block, length - 1) == '\r')
            --length;
    }
    if (length != n + 9 || octet(block, n) != ' ')
        return CRC_FAIL;
    for (i = 0; i < n; ++i)
        if (lower(octet(block, i)) != lower(wav[i]))
            return CRC_FAIL;
    for (i = n + 1; i < length; ++i) {
        Word c = lower(octet(block, i));
        if (c >= '0' && c <= '9')
            c -= '0';
        else if (c >= 'a' && c <= 'f')
            c = c - 'a' + 10;
        else
            return CRC_FAIL;
        crc = (crc << 4) | c;
    }
    *expected = crc;
    return GOOD;
}

Word read_checksum(Word id, Word index, Word wv, U32 *expected)
{
    Reader r;
    char name[12];
    name_take(name, id, index, "SFV");
    if (!read_open(&r, name))
        return cancelled ? CANCELLED : io_error ? SD_FAIL : NO_CRC;
    if (r.file.size_high || !r.file.size || r.file.size > 23)
        return CRC_FAIL;
    if (!read_data(&r, block, 1))
        return SD_FAIL;
    return parse_sfv(name, wv, (Word)r.file.size, expected);
}
