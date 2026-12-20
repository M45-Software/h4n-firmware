/* SPDX-License-Identifier: MIT */
#include "wave_header.h"
#include "audio.h"

void wave_header(Word *p, U32 bytes, Word high, U32 frames, Word fmt, Word four)
{
    Word align = (FRAME_WORDS(fmt) << four) * 2;
    Word tag = 12;
    U32 riff = bytes + 504;
    Word riff_high = high + (riff < bytes);
    Word rf64 = high || bytes > MAX32 - 512;
    clear_words(p, SECTOR);
    if (rf64) {
        string_at(p, 0, "RF64");
        le(p, 4, MAX32);
        string_at(p, 12, "ds64");
        le(p, 16, 28);
        le(p, 20, riff);
        le(p, 24, riff_high);
        le(p, 28, bytes);
        le(p, 32, high);
        le(p, 36, frames);
        tag = 48;
    } else {
        string_at(p, 0, "RIFF");
        le(p, 4, riff);
    }
    string_at(p, 8, "WAVE");
    string_at(p, tag, "fmt ");
    le(p, tag + 4, 16);
    le(p, tag + 8, four ? 0x40001UL : 0x20001UL);
    le(p, tag + 12, rate(fmt));
    le(p, tag + 16, pcm_bytes_per_second(fmt, four));
    le(p, tag + 20, align | ((U32)FRAME_WORDS(fmt) << 19));
    string_at(p, tag + 24, "JUNK");
    le(p, tag + 28, 504 - (tag + 32));
    string_at(p, 504, "data");
    le(p, 508, rf64 ? MAX32 : bytes);
}

/* The transport counts frames in 32 bits. Divide the 64-bit byte count
 * in two 16-bit steps and reject a stream beyond that transport limit. */
static U32 frame_count(U32 bytes, Word high, Word align)
{
    U32 n, upper, lower;
    if (high >= align)
        return 0;
    n = ((U32)high << 16) | (bytes >> 16);
    upper = divide(n, align);
    n = ((n - upper * align) << 16) | (bytes & 65535UL);
    lower = divide(n, align);
    return n == lower * align ? (upper << 16) | lower : 0;
}

Word wave_header_read(const Word *p, const File *file, U32 *frames, Word *fmt, Word *four)
{
    U32 bytes, riff;
    Word tag, high, riff_high, align, i, rf64;
    if ((!file->size_high && file->size < 512) || !match(p, 8, "WAVE") ||
        !match(p, 504, "data"))
        return 0;
    bytes = file->size - 512;
    high = file->size_high - (file->size < 512);
    riff = file->size - 8;
    riff_high = file->size_high - (file->size < 8);
    rf64 = match(p, 0, "RF64");
    if (rf64) {
        if (little(p, 4) != MAX32 || !match(p, 12, "ds64") || little(p, 16) != 28 ||
            little(p, 20) != riff || little(p, 24) != riff_high ||
            little(p, 28) != bytes || little(p, 32) != high ||
            little(p, 40) || little(p, 44) || little(p, 508) != MAX32)
            return 0;
        tag = 48;
    } else {
        if (file->size_high || !match(p, 0, "RIFF") ||
            little(p, 4) != riff || little(p, 508) != bytes)
            return 0;
        tag = 12;
    }
    if (!match(p, tag, "fmt ") || little(p, tag + 4) != 16)
        return 0;
    *four = little(p, tag + 8) == 0x40001UL;
    if (!*four && little(p, tag + 8) != 0x20001UL)
        return 0;
    for (i = 0; i < 6; ++i) {
        align = 2 * (FRAME_WORDS(i) << *four);
        if (little(p, tag + 12) == rate(i) &&
            little(p, tag + 20) == (align | ((U32)FRAME_WORDS(i) << 19)))
            break;
    }
    if (i == 6 || little(p, tag + 16) != rate(i) * align)
        return 0;
    *fmt = i;
    *frames = frame_count(bytes, high, align);
    return *frames && (!rf64 || little(p, 36) == *frames);
}
