/* SPDX-License-Identifier: MIT */
#include "record_stats.h"
#include <string.h>

/* During capture these hooks only touch RAM. SD waits service the RX
 * ring synchronously, so a loss can see the operation still in flight. */
typedef struct {
    U32 start, end, lba;
    Word speed, phase;
} Gap;
enum { BUCKET_MS = 500, BUCKETS = 9, IN_WRITE = 4 };
typedef struct {
    U32 clock, bucket_start, sectors[BUCKETS];
    Word last, bucket, warmed, recent, phase;
    U32 checkpoint, journal, worst_checkpoint, worst_journal;
    U32 journal_ms, checkpoint_journal, worst_write, lba, writing;
    Word request, write_phase;
    U32 lost_rx, lost_queue, groups, cursor, last_end;
    Word file;
    Gap gap[12];
} Stats;
#pragma DATA_SECTION(stats, ".media_index")
static Stats stats;

void stats_start(void)
{
    memset(&stats, 0, sizeof stats);
    stats.last = ticks;
}

/* Extend the wrapping millisecond clock at each request boundary. */
static U32 now(void)
{
    Word t = ticks;
    stats.clock += (Word)(t - stats.last);
    stats.last = t;
    return stats.clock;
}

/* Count completed sectors only. Keep eight full half-second buckets
 * plus the current partial bucket, including time spent stalled. */
static void advance(U32 t)
{
    while (t - stats.bucket_start >= BUCKET_MS) {
        stats.bucket_start += BUCKET_MS;
        if (++stats.bucket == BUCKETS)
            stats.bucket = 0;
        stats.sectors[stats.bucket] = 0;
        if (stats.warmed < BUCKETS - 1)
            ++stats.warmed;
    }
}
static Word speed(void)
{
    U32 t = now(), total = 0, ms;
    Word i;
    advance(t);
    for (i = 0; i < BUCKETS; ++i)
        total += stats.sectors[i];
    ms = t - stats.bucket_start + stats.warmed * BUCKET_MS;
    return ms ? (Word)divide(total * 500UL, ms) : 0;
}
void stats_stop(void)
{
    stats.recent = speed();
}

Word stats_write(U32 lba, Word *data, Word sectors)
{
    U32 start = now(), end;
    Word ok;
    stats.writing = lba;
    stats.phase |= IN_WRITE;
    ok = sd_transfer(lba, data, sectors, 1);
    stats.phase &= ~IN_WRITE;
    end = now();
    if (!stats.request || end - start > stats.worst_write) {
        stats.worst_write = end - start;
        stats.lba = lba;
        stats.request = sectors;
        stats.write_phase = stats.phase;
    }
    advance(end);
    if (ok)
        stats.sectors[stats.bucket] += sectors;
    return ok;
}

/* An open journal can span seconds of ordinary recording. Time only
 * the calls that actually perform journal work, including their waits. */
void stats_enter(Word phase)
{
    if (mode != CAPTURE)
        return;
    stats.phase |= phase;
    if (phase == IN_JOURNAL)
        stats.journal = now();
    else {
        stats.checkpoint = now();
        stats.journal_ms = 0;
    }
}
Word stats_leave(Word phase, Word result)
{
    if (mode == CAPTURE) {
        U32 t = now();
        stats.phase &= ~phase;
        if (phase == IN_JOURNAL) {
            U32 ms = t - stats.journal;
            if (ms > stats.worst_journal)
                stats.worst_journal = ms;
            if (stats.phase & IN_CHECKPOINT)
                stats.journal_ms += ms;
        } else if (t - stats.checkpoint > stats.worst_checkpoint) {
            stats.worst_checkpoint = t - stats.checkpoint;
            stats.checkpoint_journal = stats.journal_ms;
        }
    }
    return result;
}

/* Positions are on the input timeline across all file parts. A receiver
 * overrun precedes the current section, which can itself be dropped. */
void stats_drop(U32 section, Word lost, Word full_queue)
{
    U32 end = section + lost + full_queue;
    stats.lost_rx += (U32)lost * CHUNK;
    if (full_queue)
        stats.lost_queue += CHUNK;
    if (!stats.groups) {
        stats.cursor = frames;
        stats.file = part;
    }
    if (!stats.groups || stats.last_end != section) {
        ++stats.groups;
        if (stats.groups <= LEN(stats.gap)) {
            Gap *g = &stats.gap[stats.groups - 1];
            g->start = section;
            g->speed = speed();
            g->phase = stats.phase;
            g->lba = stats.writing;
        }
    }
    stats.last_end = end;
    if (stats.groups <= LEN(stats.gap))
        stats.gap[stats.groups - 1].end = end;
}

static Word pos;
static void text(const char *s)
{
    while (*s && pos < 512)
        put(block, pos++, *s++);
}
static void number(U32 value)
{
    char digits[10];
    Word n = decimal_reversed(digits, value, 1);
    while (n && pos < 512)
        put(block, pos++, digits[--n]);
}
static void field(const char *s, U32 value)
{
    text(s);
    number(value);
}
static void phase_name(Word phase)
{
    if (phase & IN_CHECKPOINT)
        text("C");
    if (phase & IN_JOURNAL)
        text("J");
    if (phase & IN_WRITE)
        text("W");
    if (!phase)
        text("-");
}

/* Preserve the original error prefix and one-sector sidecar format.
 * Reserve room for a complete row and an omitted-range count. */
Word stats_save(void)
{
    char name[12];
    Word i;
    if (!gaps && !write_retries && !debug_info)
        return 1;
    clear_words(block, SECTOR);
    pos = 0;
    field(gaps || write_retries ? "Recording errors:\nRate: " : "Recording stats:\nRate: ",
          rate(audio_format));
    if (gaps) {
        field("\nRX frames lost: ", stats.lost_rx);
        field("\nQueue frames lost: ", stats.lost_queue);
        field("\nFirst gap part=", stats.file);
        field(" wav=", stats.cursor);
    }
    field("\nWrite ms=", stats.worst_write);
    field(" LBA=", stats.lba);
    field(" sectors=", stats.request);
    text(" ");
    phase_name(stats.write_phase);
    field("\nCheckpoint ms=", stats.worst_checkpoint);
    field(" journal ms=", stats.checkpoint_journal);
    field("\nJournal op ms=", stats.worst_journal);
    field("\nPeak sectors=", high_water);
    field("/", capture_capacity());
    field(" last KiB/s=", stats.recent);
    field("\nAudio retries=", write_retries);
    if (stats.groups) {
        field("\nGaps=", stats.groups);
        field(" [start,end) x", CHUNK);
        text(" frames KiB/s phase LBA\n");
        for (i = 0; i < stats.groups && i < LEN(stats.gap) && pos <= 512 - 64; ++i) {
            Gap *g = &stats.gap[i];
            number(g->start);
            field(",", g->end);
            field(" ", g->speed);
            text(" ");
            phase_name(g->phase);
            if (g->phase & IN_WRITE)
                field(" ", g->lba);
            text("\n");
        }
        if (i < stats.groups)
            field("Omitted=", stats.groups - i);
    }
    if (octet(block, pos - 1) != '\n')
        text("\n");
    name_take(name, take, 0, "TXT");
    return save_small(name, block, pos);
}
