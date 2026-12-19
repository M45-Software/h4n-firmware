/* SPDX-License-Identifier: MIT */
#include "audio.h"

/* While monitoring, the FAT cache and scan occupy slots 2..66.
 * Verify owns 0..1 and 67..68. Each pair is contiguous in SDRAM.
 * Only a fully completed transfer becomes eligible for CRC work. */
Word verify_pending, verify_tenths;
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

Word verify(Word id)
{
    Word i, n, err, last;
    U32 expected, size, total, done = 0, ms = 0, next = 500;
    char s[12];
    Reader r;
    cancelled = verify_pending = verify_tenths = 0;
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
            if (!n) {
                verify_pending = 0;
                return SD_FAIL;
            }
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
                next = ms + 500;
            }
            progress_advance(n);
            if (cancelled) {
                verify_pending = 0;
                return CANCELLED;
            }
        }
        if (expected != digest)
            return CRC_FAIL;
    }
    if (total)
        return BAD_WAV;
    progress_percent = 100;
    return GOOD;
}
