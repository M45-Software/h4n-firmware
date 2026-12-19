/* SPDX-License-Identifier: MIT */
#include "fat_internal.h"

/* SD DMA puts the first byte in the high half of a DSP word. */
Word octet(const Word *p, Word i)
{
    return i & 1 ? p[i >> 1] & 255 : p[i >> 1] >> 8;
}
void put(Word *p, Word i, Word v)
{
    Word *w = p + (i >> 1);
    if (i & 1)
        *w = (*w & 0xff00) | (v & 255);
    else
        *w = (*w & 255) | (Word)(v << 8);
}
void string_at(Word *p, Word i, const char *s)
{
    while (*s)
        put(p, i++, *s++);
}
Word match(const Word *p, Word i, const char *s)
{
    while (*s)
        if (octet(p, i++) != (Word)*s++)
            return 0;
    return 1;
}
Word get16(const Word *p, Word i)
{
    return octet(p, i) | (octet(p, i + 1) << 8);
}
void set16(Word *p, Word i, Word v)
{
    put(p, i, v);
    put(p, i + 1, v >> 8);
}
U32 little(const Word *p, Word i)
{
    return get16(p, i) | ((U32)get16(p, i + 2) << 16);
}
void le(Word *p, Word i, U32 v)
{
    set16(p, i, (Word)v);
    set16(p, i + 2, (Word)(v >> 16));
}
void dir_entry(Word *buf, Word i, const char *s, Word attr, U32 c, U32 n)
{
    if (!octet(buf, i) && i < 480)
        put(buf, i + 32, 0);
    clear_words(buf + i / 2, 16);
    string_at(buf, i, s);
    put(buf, i + 11, attr);
    put(buf, i + 12, attr == 32 ? 16 : 0);
    set16(buf, i + 16, 33);
    set16(buf, i + 18, 33);
    set16(buf, i + 24, 33);
    set16(buf, i + 20, (Word)(c >> 16));
    set16(buf, i + 26, (Word)c);
    le(buf, i + 28, n);
}
