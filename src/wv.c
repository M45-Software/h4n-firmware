/* SPDX-License-Identifier: MIT */
#include "wv.h"
#include "fat_internal.h"
#include <c55x.h>

/* Recorder profile of the WavPack 4 block format (WavPack5FileFormat.pdf).
 * Independent mono blocks share a stereo frame index. Each block
 * starts with zero history and power-of-two entropy medians. No floating
 * point or heap on the 16-bit DSP. */
#define HYBRID 8UL
#define MAX_LOG_LIMIT 8
typedef struct {
    Word *dst;
    const Word *src;
    Word pos, end, count, error;
    U32 bits;
} Bits;

typedef struct {
    U32 m[2][3], previous[2], crc, quotient, value;
    Word state, count, zeros;
    U32 limit[2];
} Stream;

static inline U32 magnitude(U32 v)
{
    /* WavPack uses one's complement for negative residuals. The DSP
     * sign-extends a 32-bit long into a mask in one arithmetic shift. */
    return v ^ (U32)((S32)v >> 31);
}
static inline Word flip(Word w)
{
    return (Word)((w << 8) | (w >> 8));
}
static inline Word length(U32 v)
{
    /* C55x EXP counts redundant sign bits. Handle zero and the unsigned
     * top bit separately so the operand is always strictly positive. */
    if (!v)
        return 0;
    return v >> 31 ? 32 : 31 - _lnorm((long)v);
}
static inline U32 mask(Word n)
{
    return ((U32)1 << n) - 1;
}
/* Least-significant bits first. Callers supply exactly n bits (all
 * higher bits clear), avoiding a variable mask on every residual. */
static void send(Bits *b, U32 v, Word n)
{
    while (n + b->count >= 16) {
        Word k = 16 - b->count;
        if (b->pos == b->end) {
            b->error = 1;
            return;
        }
        b->dst[b->pos++] = flip((Word)(b->bits | (v << b->count)));
        v >>= k;
        n -= k;
        b->count = b->bits = 0;
    }
    b->bits |= v << b->count;
    b->count += n;
}
static U32 receive(Bits *b, Word n)
{
    U32 result = 0;
    Word shift = 0;
    while (n > b->count) {
        result |= b->bits << shift;
        shift += b->count;
        n -= b->count;
        if (b->pos == b->end) {
            b->error = 1;
            return 0;
        }
        b->bits = flip(b->src[b->pos++]);
        b->count = 16;
    }
    result |= (b->bits & mask(n)) << shift;
    b->bits >>= n;
    b->count -= n;
    return result;
}
/* A hybrid residual may use several consecutive one-bit decisions. */
static inline Word read_bit(Bits *b)
{
    Word bit;
    if (!b->count) {
        if (b->pos == b->end) {
            b->error = 1;
            return 0;
        }
        b->bits = flip(b->src[b->pos++]);
        b->count = 16;
    }
    bit = (Word)b->bits & 1;
    b->bits >>= 1;
    --b->count;
    return bit;
}
static void send_count(Bits *b, U32 x)
{
    Word n = length(x);
    send(b, mask(n), n + 1);
    if (n > 1)
        send(b, x & mask(n - 1), n - 1);
}
static Word unary(Bits *b, Word limit)
{
    Word n = 0;
    while (read_bit(b))
        if (++n > limit) {
            b->error = 1;
            return 0;
        }
    return n;
}
static U32 read_count(Bits *b)
{
    Word n = unary(b, 26);
    return n < 2 ? n : ((U32)1 << (n - 1)) | receive(b, n - 1);
}
static inline void adapt(U32 *m, Word k, Word up)
{
    Word shift = 7 - k;
    if (up)
        *m += 5 * ((*m >> shift) + 1);
    else
        *m -= 2 * ((*m + (1u << shift) - 2) >> shift);
}
/* Standard hybrid mode. Narrow the interval
 * until its span is within the error limit. Predict from the midpoint
 * the decoder will reconstruct, so errors cannot accumulate. */
static U32 quantize_delta(U32 width, U32 v, U32 limit, U32 *code, Word *count)
{
    U32 path = 0;
    Word n = 0;
    while (width > (U32)limit + 1) {
        U32 half = width >> 1;
        if (v >= half) {
            path |= (U32)1 << n;
            v -= half;
            width -= half;
        } else
            width = half;
        ++n;
    }
    *code = path;
    *count = n;
    /* v is relative to the final interval. Its origin cancels out
     * when computing the adjustment to the original sample. */
    return (width >> 1) - v;
}

static U32 remainder_code(U32 width, U32 v, Word *count)
{
    Word n = length(width - 1);
    U32 short_codes = ((U32)1 << n) - width;
    if (v < short_codes)
        --n;
    else if (n) {
        v += short_codes;
        v = (v >> 1) | ((v & 1) << (n - 1));
    }
    *count = n;
    return v;
}
/* The low bit of each unary code announces whether the following
 * quotient is positive. Delay one residual until that bit is known. */
static void flush_pending(Bits *b, Stream *s, Word positive)
{
    U32 code = 2 * s->quotient + positive;
    if (code >= 16) {
        send(b, 65535u, 17);
        send_count(b, code - 16);
    } else {
        /* Usually the unary prefix and residual fit in one accumulator. */
        Word n = (Word)code + 1;
        U32 prefix = mask((Word)code);
        if (n + s->count <= 32) {
            send(b, prefix | (s->value << n), n + s->count);
            return;
        }
        send(b, prefix, n);
    }
    send(b, s->value, s->count);
}
static void clear_medians(Stream *s)
{
    Word i;
    for (i = 0; i < 3; ++i)
        s->m[0][i] = s->m[1][i] = 0;
}
/* Encode one independent channel at a time. Constant median indices
 * keep the DSP shifts and memory offsets immediate. */
static inline Word in_interval(U32 *m, Word k, U32 *v, U32 *width)
{
    U32 span = (m[k] >> 4) + 1;
    *width = span;
    if (*v < span) {
        adapt(m + k, k, 0);
        return 1;
    }
    adapt(m + k, k, 1);
    *v -= span;
    return 0;
}
static void pack_sample(Bits *b, Stream *s, U32 sample)
{
    U32 *m = s->m[0], v = sample - s->previous[0], width, q;
    U32 code;
    Word count, sign = (Word)(v >> 31);
    if (!s->state && m[0] < 2) {
        if (!v) {
            if (!s->zeros)
                clear_medians(s);
            ++s->zeros;
            s->crc = s->crc * 3 + sample;
            return;
        }
        send_count(b, s->zeros);
        s->zeros = 0;
    }
    v = magnitude(v);
    if (in_interval(m, 0, &v, &width))
        q = 0;
    else if (in_interval(m, 1, &v, &width))
        q = 1;
    else if (in_interval(m, 2, &v, &width))
        q = 2;
    else {
        q = 3;
        /* Avoid the DSP's software long divide for small quotients. */
        while (v >= width && q < 8) {
            ++q;
            v -= width;
        }
        if (v >= width) {
            U32 extra = v / width;
            q += extra;
            v -= extra * width;
        }
    }
    if (s->limit[0]) {
        U32 delta = quantize_delta(width, v, s->limit[0], &code, &count);
        sample += sign ? -delta : delta;
    } else
        code = remainder_code(width, v, &count);
    s->crc = s->crc * 3 + sample;
    s->previous[0] = sample;
    code |= (U32)sign << count;
    ++count;
    if (s->state) {
        if (!q) {
            /* A zero quotient has no separate unary prefix. Append its
             * bits to the pending residual when they fit together. */
            if (s->count + count <= 32) {
                s->value |= code << s->count;
                s->count += count;
                flush_pending(b, s, 0);
            } else {
                flush_pending(b, s, 0);
                send(b, code, count);
            }
            s->state = 0;
            return;
        }
        flush_pending(b, s, 1);
        --q;
    }
    s->quotient = q;
    s->value = code;
    s->count = count;
    s->state = 1;
}
static U32 unpack_sample(Bits *b, Stream *s, Word ch)
{
    U32 *m = s->m[ch], q, width, low = 0, v = 0, short_codes;
    Word k, n;
    if (!s->state && (s->m[0][0] | s->m[1][0]) < 2) {
        if (s->zeros)
            --s->zeros;
        else {
            U32 run = read_count(b);
            if (run > 2 * WV_FRAMES)
                b->error = 1;
            s->zeros = (Word)run;
            if (run)
                clear_medians(s);
        }
        if (s->zeros)
            return s->previous[ch];
    }
    if (s->state == 1) {
        q = 0;
        s->state = 0;
    } else {
        U32 code = unary(b, 16);
        if (code == 16)
            code += read_count(b);
        q = (code >> 1) + (s->state == 2);
        s->state = 1 + (Word)(code & 1);
    }
    for (k = 0; ; ++k) {
        width = (m[k] >> 4) + 1;
        adapt(m + k, k, q > k);
        if (q == k)
            break;
        if (k == 2) {
            if (q == 3)
                low += width;
            else if (q - 2 > 0x3ffffffUL / width)
                b->error = 1;
            else
                low += (q - 2) * width;
            break;
        }
        low += width;
    }
    if (s->limit[ch]) {
        while (width > (U32)s->limit[ch] + 1) {
            U32 half = width >> 1;
            if (read_bit(b)) {
                low += half;
                width -= half;
            } else
                width = half;
        }
        v = width >> 1;
    } else {
        n = length(width - 1);
        short_codes = ((U32)1 << n) - width;
        if (n) {
            v = receive(b, n - 1);
            if (v >= short_codes)
                v = v * 2 + read_bit(b) - short_codes;
        }
    }
    v += low;
    if (v > 0x3ffffffUL)
        b->error = 1;
    s->previous[ch] += read_bit(b) ? ~v : v;
    return s->previous[ch];
}
static U32 flags(Word fmt)
{
    U32 sr = fmt < 4 ? 9 + (fmt >> 1) : 13;
    return (sr << 23) | (fmt & 1 ? (23UL << 18) | 0x1802 : (15UL << 18) | 0x1801);
}
static Word init_stream(Stream *s, Word fmt)
{
    Word i, exponent = fmt & 1 ? 20 : 12;
    for (i = 0; i < 3; ++i)
        s->m[0][i] = s->m[1][i] = (U32)1 << exponent;
    s->previous[0] = s->previous[1] = s->zeros = s->state = 0;
    s->limit[0] = s->limit[1] = 0;
    s->crc = MAX32;
    return exponent + 1;
}
/* Q8 fractions for log2(1+i/256) and 2^(i/256)-1, rounded to nearest,
 * packed high and low respectively. Both ends must round identically. */
static const Word curves[256] = {
    0x0000, 0x0101, 0x0301, 0x0402, 0x0603, 0x0703, 0x0904, 0x0a05,
    0x0b06, 0x0d06, 0x0e07, 0x1008, 0x1108, 0x1209, 0x140a, 0x150b,
    0x160b, 0x180c, 0x190d, 0x1a0e, 0x1c0e, 0x1d0f, 0x1e10, 0x2010,
    0x2111, 0x2212, 0x2413, 0x2513, 0x2614, 0x2815, 0x2916, 0x2a16,
    0x2c17, 0x2d18, 0x2e19, 0x2f19, 0x311a, 0x321b, 0x331c, 0x341d,
    0x361d, 0x371e, 0x381f, 0x3920, 0x3b20, 0x3c21, 0x3d22, 0x3e23,
    0x3f24, 0x4124, 0x4225, 0x4326, 0x4427, 0x4528, 0x4728, 0x4829,
    0x492a, 0x4a2b, 0x4b2c, 0x4d2c, 0x4e2d, 0x4f2e, 0x502f, 0x5130,
    0x5230, 0x5431, 0x5532, 0x5633, 0x5734, 0x5835, 0x5935, 0x5a36,
    0x5c37, 0x5d38, 0x5e39, 0x5f3a, 0x603a, 0x613b, 0x623c, 0x633d,
    0x643e, 0x663f, 0x6740, 0x6841, 0x6941, 0x6a42, 0x6b43, 0x6c44,
    0x6d45, 0x6e46, 0x6f47, 0x7048, 0x7148, 0x7249, 0x744a, 0x754b,
    0x764c, 0x774d, 0x784e, 0x794f, 0x7a50, 0x7b51, 0x7c51, 0x7d52,
    0x7e53, 0x7f54, 0x8055, 0x8156, 0x8257, 0x8358, 0x8459, 0x855a,
    0x865b, 0x875c, 0x885d, 0x895e, 0x8a5e, 0x8b5f, 0x8c60, 0x8d61,
    0x8e62, 0x8f63, 0x9064, 0x9165, 0x9266, 0x9367, 0x9468, 0x9569,
    0x966a, 0x976b, 0x986c, 0x996d, 0x9a6e, 0x9b6f, 0x9b70, 0x9c71,
    0x9d72, 0x9e73, 0x9f74, 0xa075, 0xa176, 0xa277, 0xa378, 0xa479,
    0xa57a, 0xa67b, 0xa77c, 0xa87d, 0xa97e, 0xa97f, 0xaa80, 0xab81,
    0xac82, 0xad83, 0xae84, 0xaf85, 0xb087, 0xb188, 0xb289, 0xb28a,
    0xb38b, 0xb48c, 0xb58d, 0xb68e, 0xb78f, 0xb890, 0xb991, 0xb992,
    0xba93, 0xbb95, 0xbc96, 0xbd97, 0xbe98, 0xbf99, 0xc09a, 0xc09b,
    0xc19c, 0xc29d, 0xc39f, 0xc4a0, 0xc5a1, 0xc6a2, 0xc6a3, 0xc7a4,
    0xc8a5, 0xc9a6, 0xcaa8, 0xcba9, 0xcbaa, 0xccab, 0xcdac, 0xcead,
    0xcfaf, 0xd0b0, 0xd0b1, 0xd1b2, 0xd2b3, 0xd3b4, 0xd4b6, 0xd4b7,
    0xd5b8, 0xd6b9, 0xd7ba, 0xd8bc, 0xd8bd, 0xd9be, 0xdabf, 0xdbc0,
    0xdcc2, 0xdcc3, 0xddc4, 0xdec5, 0xdfc6, 0xe0c8, 0xe0c9, 0xe1ca,
    0xe2cb, 0xe3cd, 0xe4ce, 0xe4cf, 0xe5d0, 0xe6d2, 0xe7d3, 0xe7d4,
    0xe8d6, 0xe9d7, 0xead8, 0xead9, 0xebdb, 0xecdc, 0xeddd, 0xeede,
    0xeee0, 0xefe1, 0xf0e2, 0xf1e4, 0xf1e5, 0xf2e6, 0xf3e8, 0xf4e9,
    0xf4ea, 0xf5ec, 0xf6ed, 0xf7ee, 0xf7f0, 0xf8f1, 0xf9f2, 0xf9f4,
    0xfaf5, 0xfbf6, 0xfcf8, 0xfcf9, 0xfdfa, 0xfefc, 0xfffd, 0xffff,
};
static Word log_level(U32 v)
{
    Word bits;
    v += v >> 9;
    bits = length(v);
    v = bits > 9 ? v >> (bits - 9) : v << (9 - bits);
    return (bits << 8) + (curves[v & 255] >> 8);
}
static U32 exp_level(Word level)
{
    U32 v = 256 + (curves[level & 255] & 255);
    Word bits = level >> 8;
    return bits > 9 ? v << (bits - 9) : v >> (9 - bits);
}
/* Cache the common Q8 levels as exact 16-bit limits, without changing
 * the rounding used in older files. Build once, outside the sample loop.
 * Unlike samples[], this table must survive a visit to the voice editor. */
enum { LIMIT_BASE = 4 * 256, LIMIT_COUNT = 16 * 256 - LIMIT_BASE };
#pragma DATA_SECTION(limits, ".wv_lut")
static Word limits[LIMIT_COUNT];
static void prepare_limits(void)
{
    static Word ready;
    Word i;
    if (ready)
        return;
    for (i = 0; i < LIMIT_COUNT; ++i)
        limits[i] = (Word)exp_level(LIMIT_BASE + i);
    ready = 1;
}
#define MONO_WORDS (WV_SECTORS * SECTOR / 2)
#define DATA_START 35
static U32 mono_flags(Word fmt, Word ch)
{
    return (flags(fmt) & ~0x1800UL) | (ch ? 0x1000UL : 0x800UL) | 0x30cUL;
}
/* Keep both high words in native order instead of forming little-endian
 * WAV bytes and swapping them back. The middle word in a 24-bit frame
 * packs the low bytes, left then right. No change in queue capacity. */
void wv_pack_rx(const Word *rx, Word *out, Word frames, Word wide)
{
    if (wide) {
        for (; frames; --frames, rx += 4) {
            *out++ = rx[2];
            *out++ = (rx[3] & 0xff00) | (rx[1] >> 8);
            *out++ = rx[0];
        }
    } else {
        for (; frames; --frames, rx += 4) {
            *out++ = rx[2];
            *out++ = rx[0];
        }
    }
}
static inline U32 predict(Word order, U32 last, U32 older)
{
    return order == 2 ? last + last - older : order ? last : 0;
}
/* Unpack each channel once into internal RAM. The encoder and any
 * precision retries can then read aligned samples without revisiting
 * the packed SDRAM input. Every used entry is filled by analyze(). */
#pragma DATA_SECTION(samples, ".wv_fast")
static U32 samples[WV_FRAMES];

/* Estimate the predictor and starting entropy from this mic alone.
 * Ignore the first two start-up impulses when choosing a predictor. */
static Word analyze(const Word *pcm, Word w, Word ch, Word n, U32 *mean)
{
    U32 sum0 = 0, sum1 = 0, sum2 = 0;
    Word start, order = 0;
    /* Switch layout once per chunk so the C55x can use hardware
     * repeat loops. Keep the same 128-frame input service interval. */
    for (start = 0; start < n; start += 128) {
        Word i, end = n - start > 128 ? start + 128 : n;
        service_audio();
        if (w == 2) {
            for (i = start; i < end; ++i, pcm += 2)
                samples[i] = (U32)(short)pcm[ch];
        } else if (ch) {
            for (i = start; i < end; ++i, pcm += 3)
                samples[i] = ((U32)(short)pcm[2] << 8) | (pcm[1] & 255);
        } else {
            for (i = start; i < end; ++i, pcm += 3)
                samples[i] = ((U32)(short)pcm[0] << 8) | (pcm[1] >> 8);
        }
        /* Score two consecutive predictions together. Carry history
         * across chunk boundaries and include an odd final frame. */
        if (end > 2) {
            const U32 *p = samples + (start ? start : 2);
            U32 last = p[-1], delta = last - p[-2];
            Word left = end - (start ? start : 2);
            while (left >= 2) {
                U32 a = p[0], b = p[1], da = a - last, db = b - a;
                sum0 += (magnitude(a) >> 5) + (magnitude(b) >> 5);
                sum1 += (magnitude(da) >> 5) + (magnitude(db) >> 5);
                sum2 += (magnitude(da - delta) >> 5) + (magnitude(db - da) >> 5);
                last = b;
                delta = db;
                left -= 2;
                p += 2;
            }
            if (left) {
                U32 v = *p, change = v - last;
                sum0 += magnitude(v) >> 5;
                sum1 += magnitude(change) >> 5;
                sum2 += magnitude(change - delta) >> 5;
            }
        }
    }
    if (sum1 <= sum0) {
        order = 1;
        sum0 = sum1;
    }
    if (sum2 < sum0) {
        order = 2;
        sum0 = sum2;
    }
    *mean = divide(sum0, n) * 32;
    return order;
}
static void start_mono(Stream *s, Word exponent)
{
    Word i;
    clear_medians(s);
    for (i = 0; i < 3; ++i)
        s->m[0][i] = (U32)1 << exponent;
    s->state = s->zeros = 0;
    s->crc = MAX32;
}
/* Update WavPack's hybrid error limit before each residual, then feed
 * back only the reconstructed residual level, including zero runs. */
static inline U32 limit_for(U32 slow, Word budget)
{
    Word level = (Word)((slow + 128) >> 8) + 256;
    Word index = (Word)(level - budget - LIMIT_BASE);
    if (index < LIMIT_COUNT)
        return limits[index];
    return level > budget ? exp_level(level - budget) : 0;
}
static inline U32 update_level(U32 slow, U32 residual)
{
    return slow - ((slow + 128) >> 8) + log_level(magnitude(residual));
}
static Word encode_mono(const Word *pcm, Word *p, Word fmt, U32 index, Word n, Word ch)
{
    Stream s;
    Bits b;
    U32 mean, slow, older, last;
    Word i, w = FRAME_WORDS(fmt), order = analyze(pcm, w, ch, n, &mean);
    Word exponent, initial;
    Word budget = 536, shift = 0;
    /* With repeated abrupt level changes the slow level can lag behind
     * the residuals. Bound retries to this channel. If needed, store
     * fewer significant bits using WavPack's zero extension metadata. */
    Word bits = w == 3 ? 24 : 16;
    for (;;) {
        const U32 *src = samples;
        b.dst = p;
        b.count = b.error = b.bits = 0;
        b.pos = DATA_START;
        b.end = MONO_WORDS;
        exponent = length(mean >> shift) + 3;
        initial = log_level((U32)log_level(mean >> shift) << 8);
        start_mono(&s, exponent);
        older = last = 0;
        slow = exp_level(initial);
        for (i = 0; i < n && !b.error; ++i) {
            U32 pred = predict(order, last, older);
            /* Input samples are sign-extended. An arithmetic right shift
             * also handles the usual shift of zero without a branch. */
            U32 value = (U32)((S32)*src++ >> shift);
            s.previous[0] = pred;
            s.limit[0] = limit_for(slow, budget);
            pack_sample(&b, &s, value);
            older = last;
            last = s.previous[0];
            slow = update_level(slow, last - pred);
            if (!(i & 63))
                service_audio();
        }
        if (s.state)
            flush_pending(&b, &s, 0);
        if (s.zeros)
            send_count(&b, s.zeros);
        if (b.count)
            send(&b, mask(16 - b.count), 16 - b.count);
        if (!b.error)
            break;
        if (budget == 536)
            budget = 344;
        else if (budget == 344)
            budget = 0;
        else if (shift == 0)
            shift = bits - 10;
        else if (shift == bits - 10)
            shift = bits - 6;
        else if (shift == bits - 6) {
            shift = bits - 3;
            order = 0;
        } else
            return 0;
    }
    string_at(p, 0, "wvpk");
    le(p, 4, MONO_WORDS * 2 - 8);
    le(p, 8, 0x405);
    le(p, 12, MAX32);
    le(p, 16, index);
    le(p, 20, n);
    le(p, 24, mono_flags(fmt, ch));
    le(p, 28, s.crc);
    p[16] = 0x4201;
    p[17] = order == 2 ? 0x1600 : 0x0600;
    p[18] = 0x4301;
    p[19] = order ? 0x7f00 : 0;
    p[20] = 0x0400;
    p[21] = 0x0503;
    p[22] = p[23] = p[24] = exponent + 1;
    p[25] = 0x0602;
    p[26] = flip(initial);
    p[27] = flip(budget);
    p[28] = 0x0d01;
    p[29] = 0x0203;
    p[30] = 0x0902;
    p[31] = shift;
    p[32] = 0;
    le(p, 66, 0x8a | ((U32)(b.pos - DATA_START) << 8));
    /* Optional dummy metadata fills this channel's storage budget. */
    while (b.pos < MONO_WORDS) {
        Word pad = MONO_WORDS - b.pos;
        if (pad > 256)
            pad = 256;
        p[b.pos] = 0x2000 | (pad - 1);
        clear_words(p + b.pos + 1, pad - 1);
        b.pos += pad;
    }
    return 1;
}
Word wv_encode(const Word *pcm, Word *p, Word fmt, U32 index, Word n)
{
    prepare_limits();
    if (!n || n > WV_FRAMES || fmt >= 6 ||
        !encode_mono(pcm, p, fmt, index, n, 0) ||
        !encode_mono(pcm, p + MONO_WORDS, fmt, index, n, 1))
        return 0;
    return WV_SECTORS;
}
/* Playback has a full slot for each group. Decode straight to the
 * transmitter's native layout, avoiding the WAV pack/unpack round trip. */
static inline void output_sample(Word *out, U32 v, Word wide)
{
    out[0] = (Word)(wide ? v >> 8 : v);
    out[1] = wide ? (Word)(v << 8) : 0;
}
static Word decode_mono(const Word *p, Word *pcm, Word fmt, U32 index, Word n, Word ch)
{
    Stream s;
    Bits b = {0};
    Word i, w = FRAME_WORDS(fmt), budget = flip(p[27]), order;
    U32 sign = w == 3 ? 0x800000UL : 0x8000UL;
    Word shift = p[31];
    U32 words = little(p, 66) >> 8, slow, last = 0, older = 0;
    if (!match(p, 0, "wvpk") || little(p, 4) != MONO_WORDS * 2 - 8 ||
        little(p, 8) != 0x405 || little(p, 16) != index || little(p, 20) != n ||
        little(p, 24) != mono_flags(fmt, ch) || p[16] != 0x4201 ||
        (p[17] != 0x0600 && p[17] != 0x1600) || p[18] != 0x4301 ||
        (p[19] && p[19] != 0x7f00) || p[20] != 0x0400 || p[21] != 0x0503 ||
        p[22] < 1 || p[22] > 29 || p[22] != p[23] || p[22] != p[24] ||
        p[25] != 0x0602 || flip(p[26]) > 22 * 256 || budget > 536 ||
        p[28] != 0x0d01 || p[29] != 0x0203 || p[30] != 0x0902 || p[32] ||
        shift > (w == 3 ? 21 : 13) || octet(p, 66) != 0x8a ||
        !words || words > MONO_WORDS - DATA_START)
        return 0;
    order = p[17] == 0x1600 ? 2 : !!p[19];
    start_mono(&s, p[22] - 1);
    slow = exp_level(flip(p[26]));
    b.src = p;
    b.pos = DATA_START;
    b.end = DATA_START + (Word)words;
    for (i = 0; i < n; ++i) {
        Word off = 4 * i + (ch ? 0 : 2);
        U32 pred = predict(order, last, older), v;
        s.previous[0] = pred;
        s.limit[0] = limit_for(slow, budget);
        older = last;
        last = unpack_sample(&b, &s, 0);
        if (b.error || last + (2 * sign >> shift) >= (4 * sign >> shift))
            return 0;
        slow = update_level(slow, last - pred);
        s.crc = s.crc * 3 + last;
        v = last << shift;
        if (v + sign >= 2 * sign)
            v = v >> 31 ? 0u - sign : sign - 1;
        output_sample(pcm + off, v, w == 3);
        if (!(i & 63))
            service_audio();
    }
    return s.crc == little(p, 28) && b.pos == b.end && s.zeros <= 1;
}
Word wv_lossy(const Word *p)
{
    return !!(little(p, 24) & HYBRID);
}
Word wv_profile(const Word *p)
{
    Word fmt;
    for (fmt = 0; fmt < 6; ++fmt)
        if (flags(fmt) == (little(p, 24) & ~HYBRID) || mono_flags(fmt, 0) == little(p, 24))
            break;
    return fmt;
}
Word wv_sectors(const Word *p, Word fmt, U32 index)
{
    U32 bytes = little(p, 4) + 8;
    if (little(p, 24) == mono_flags(fmt, 0))
        return bytes == MONO_WORDS * 2 && match(p, 0, "wvpk") && little(p, 8) == 0x405 &&
               little(p, 16) == index ? WV_SECTORS : 0;
    if (!bytes || (bytes & 511) || bytes > BURST * 512UL || !match(p, 0, "wvpk") ||
        little(p, 8) != 0x405 || little(p, 16) != index || (little(p, 24) & ~HYBRID) != flags(fmt))
        return 0;
    return (Word)(bytes >> 9);
}
Word wv_decode(const Word *p, Word *pcm, Word fmt, Word sectors)
{
    Stream s;
    Bits b = {0};
    Word i, log = init_stream(&s, fmt);
    Word lossy = wv_lossy(p), start = lossy ? 33 : 30, off = lossy ? 62 : 56;
    U32 n = little(p, 20), words = little(p, off) >> 8;
    U32 sign = fmt & 1 ? 0x800000UL : 0x8000UL;
    if (little(p, 24) == mono_flags(fmt, 0)) {
        U32 index = little(p, 16);
        prepare_limits();
        return n && n <= WV_FRAMES && sectors == WV_SECTORS &&
               decode_mono(p, pcm, fmt, index, (Word)n, 0) &&
               decode_mono(p + MONO_WORDS, pcm, fmt, index, (Word)n, 1) ? (Word)n : 0;
    }
    /* Read the original lossless and variable-rate hybrid stereo profiles. */
    if (!n || n > WV_FRAMES || !sectors || sectors > BURST || !words ||
        words > (U32)sectors * SECTOR - start || octet(p, off) != 0x8a ||
        p[16] != 0x4201 || p[17] != 0x0600 || p[18] != 0x0301 || p[19] != 0x7f7f ||
        p[20] != 0x0400 || p[21] != 0x0506)
        return 0;
    for (i = 22; i < 28; ++i)
        if (p[i] != log)
            return 0;
    if (lossy) {
        if (p[28] != 0x0602)
            return 0;
        for (i = 0; i < 2; ++i) {
            Word exponent = p[29 + i];
            if (exponent > (fmt & 1 ? MAX_LOG_LIMIT : 1))
                return 0;
            if (exponent)
                s.limit[i] = 1u << (exponent - 1);
        }
    }
    b.src = p;
    b.pos = start;
    b.end = (Word)words + start;
    for (i = 0; i < (Word)n; ++i) {
        U32 l = unpack_sample(&b, &s, 0);
        U32 r = unpack_sample(&b, &s, 1);
        if (b.error || l + sign + s.limit[0] >= 2 * (sign + s.limit[0]) ||
            r + sign + s.limit[1] >= 2 * (sign + s.limit[1]))
            return 0;
        /* Hybrid CRC and prediction precede output clipping. */
        s.crc = (s.crc * 3 + l) * 3 + r;
        if (l + sign >= 2 * sign)
            l = l >> 31 ? 0u - sign : sign - 1;
        if (r + sign >= 2 * sign)
            r = r >> 31 ? 0u - sign : sign - 1;
        output_sample(pcm, r, fmt & 1);
        output_sample(pcm + 2, l, fmt & 1);
        pcm += 4;
        if (!(i & 63))
            service_audio();
    }
    return s.crc == little(p, 28) && b.pos == b.end && s.zeros <= 1 ? (Word)n : 0;
}
