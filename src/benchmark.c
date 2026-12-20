/* SPDX-License-Identifier: MIT */
#include "exfat.h"
#include "exfat_log.h"
#include "ui.h"
#include "fat_internal.h"

const char speed_test[] = "Speed test";
CardRate card_rate[2];
/* A dummy header keeps the same first-sector offset as a recorded WAV. */
static const char scratch[] = "H4NBENCHTMP";
enum { REQUESTS = 256, PAYLOAD = REQUESTS * BURST };

static Word pass(Reader *r, Word reading)
{
    CardRate *rate = &card_rate[reading];
    Word i, *p = slot(0);
    U32 ms = 0;
    /* Each direction gets a fresh scale, outside the timed transfers. */
    message = reading ? "Reading" : "Writing";
    progress_begin(PAYLOAD);
    redraw = 1;
    rate->slowest = rate->tenths = 0;
    for (i = 0; i < REQUESTS; ++i) {
        Word start, took;
        if (!reading)
            p[0] = p[BURST * SECTOR - 1] = i;
        start = ticks;
        if (reading) {
            if (!read_data(r, slot(1), BURST))
                return SD_FAIL;
        } else {
            if (exfat_mounted && r->file.size && exfat_log_headroom() < 3 * BURST + 12) {
                clear_words(block, SECTOR);
                if (!publish(&r->file, scratch, r->file.size + 512, block))
                    return SD_FAIL;
            }
            if (writable(BURST, 1) != BURST)
                return cancelled ? CANCELLED : full ? NO_SPACE : SD_FAIL;
            if (!append_data(&r->file, p, BURST))
                return SD_FAIL;
        }
        took = TICKS(start);
        ms += took;
        if (took > rate->slowest)
            rate->slowest = took;
        if (reading && (slot(1)[0] != i || slot(1)[BURST * SECTOR - 1] != i))
            return SD_FAIL;
        progress_advance(BURST);
        if (cancelled)
            return CANCELLED;
    }
    /* Decimal MB/s in tenths, counting only time in the file calls. */
    if (ms)
        rate->tenths = (Word)divide(PAYLOAD * 512UL / 100 + ms / 2, ms);
    return GOOD;
}

Word benchmark(void)
{
    Reader r;
    File created;
    Word i, value = 1, err;
    Word *p = slot(0);
    if (!mounted || mode != MONITOR)
        return SD_FAIL;
    if (absent || io_error || !same_medium())
        goto failed;
    if (!memory_ok())
        return MEMORY_FAIL;
    if (disk.available == MAX32 || disk.available * disk.spc < PAYLOAD + 1UL)
        return NO_SPACE;
    if (find_file(scratch, &created))
        return TEST_EXISTS;
    if (io_error)
        goto failed;
    /* The scan tracks new allocations, but the temporary chain is also
     * freed here. Restart only an unfinished scan after this operation. */
    if (scan_state < SCAN_DONE)
        scan_state = SCAN_PENDING;
    for (i = 0; i < BURST * SECTOR; ++i) {
        value = (Word)((value >> 1) ^ ((value & 1) ? 0xb400u : 0));
        p[i] = value;
    }
    if (!create_take_dir() || !new_file(&r.file, scratch)) {
        err = cancelled ? CANCELLED : full ? NO_SPACE : SD_FAIL;
        close_writer();
        if (io_error || absent || !sync_info())
            goto failed;
        return err;
    }
    err = pass(&r, 0);
    /* A cancelled or short write still owns a partial chain. Publish it
     * before detaching so normal cleanup can release all allocated runs. */
    if (err == SD_FAIL || io_error || absent || !same_medium())
        goto failed;
    r.file.size += 512;
    clear_words(block, SECTOR);
    if (!publish(&r.file, scratch, r.file.size, block))
        goto failed;
    created = r.file;
    close_writer();
    if (!err) {
        if (!read_open(&r, scratch) || !skip_sectors(&r, 1))
            err = cancelled ? CANCELLED : SD_FAIL;
        else
            err = pass(&r, 1);
    }
    /* Stop cancels the measurement, never the middle of releasing the file.
     * Removal and I/O errors still abort cleanup and invalidate the mount. */
    checking = cancelled = 0;
    if (io_error || absent || !discard_scratch(&created, scratch))
        goto failed;
    if (!err)
        progress_percent = 100;
    return err;
failed:
    unmount();
    io_error = 1;
    return SD_FAIL;
}
