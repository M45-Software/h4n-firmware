/* SPDX-License-Identifier: MIT */
#include "audio.h"

/* While monitoring, the FAT cache and scan occupy slots 2..66.
 * Verify owns 0..1 and 67..68. Each pair is contiguous in SDRAM.
 * Only a fully completed transfer becomes eligible for CRC work. */
Word verify_pending, verify_tenths;
U32 verify_eta;
static Word bank, offset;
static U32 digest;

void verify_step(void)
{
    /* Short slices bound the interval between MMC status checks. Rebase
     * at every slot boundary so no C55x postincrement wraps a page. */
    Word n = verify_pending > 2048 ? 2048 : verify_pending;
    const Word *p = slot(bank + (offset >> 15)) + (offset & 0x7fff);
    digest = verify_crc(digest, p, n);
    offset += n;
    verify_pending -= n;
}

static void drain(void)
{
    while (verify_pending) {
        verify_step();
        service_audio();
    }
}

/* Display measured throughput including real card waits and LCD updates.
 * Scale long split takes before computing tenths of a decimal MB/s. */
static void speed(U32 done, U32 ms)
{
    if (ms >= 100) {
        U32 divisor;
        while (done > MAX32 / 64 || ms > MAX32 / 8) {
            done >>= 1;
            ms >>= 1;
        }
        divisor = ms * 6 + (ms >> 2);
        verify_tenths = (Word)divide(done * 32 + divisor / 2, divisor);
    }
}

/* Count sectors instead of using the rounded percent or displayed MB/s.
 * Scale both operands for long RF64 takes before converting to seconds.
 * Round the time up so an unfinished check never reads zero seconds. */
U32 verify_seconds_left(U32 done, U32 left, U32 ms)
{
    U32 per_second;
    if (!left || !done || ms < 1000)
        return 0;
    while (done > MAX32 / 1000) {
        done >>= 1;
        ms >>= 1;
    }
    if (!ms)
        return 0;
    per_second = divide(done * 1000, ms);
    return per_second ? 1 + divide(left - 1, per_second) : 0;
}

static Word check_take(Word id)
{
    Word i, n, err, last;
    U32 expected, size, total, done = 0, ms = 0, next = 500;
    char s[12];
    Reader r;
    if (mode > MONITOR || !memory_ok())
        return MEMORY_FAIL;
    total = take_sectors(id);
    if (!total)
        return cancelled ? CANCELLED : io_error ? SD_FAIL : BAD_WAV;
    progress_begin(total);
    if (!verify_tables())
        return MEMORY_FAIL;
    last = ticks;
    for (i = 0; i < 100 && total; i++) {
        Word target = 0;
        name_audio(s, id, i, take_wv);
        if (!read_open(&r, s) || !r.remaining || r.remaining > total)
            return cancelled ? CANCELLED : io_error ? SD_FAIL : BAD_WAV;
        total -= r.remaining;
        size = r.file.size;
        if (size & 1)
            return CRC_FAIL;
        err = read_checksum(id, i, take_wv, &expected);
        if (err)
            return err;
        digest = 0;
        while (r.remaining) {
            Word now;
            n = r.remaining > VERIFY_SECTORS ? VERIFY_SECTORS : (Word)r.remaining;
            n = read_run(&r, slot(target), n);
            if (!n)
                return SD_FAIL;
            /* Short runs and instant host reads can leave work pending. */
            drain();
            bank = target;
            target ^= VERIFY_SECOND;
            offset = 0;
            verify_pending = n * SECTOR;
            if (!r.remaining) {
                if (size & 511)
                    verify_pending -= SECTOR - ((Word)(size & 511) >> 1);
                drain();
            }
            done += n;
            now = ticks;
            ms += (Word)(now - last);
            last = now;
            if (ms >= next || (!r.remaining && !total)) {
                speed(done, ms);
                /* total already excludes this part, including its unread tail. */
                verify_eta = verify_seconds_left(done, total + r.remaining, ms);
                next = ms + 500;
            }
            progress_advance(n);
            if (cancelled)
                return CANCELLED;
        }
        if (expected != digest)
            return CRC_FAIL;
    }
    if (total)
        return BAD_WAV;
    progress_percent = 100;
    return GOOD;
}

Word verify(Word id)
{
    Word result;
    cancelled = verify_pending = verify_tenths = 0;
    result = check_take(id);
    verify_pending = 0;
    verify_eta = 0;
    return result;
}
