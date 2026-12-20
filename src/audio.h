/* SPDX-License-Identifier: MIT */
#ifndef AUDIO_H
#define AUDIO_H
#include "storage.h"
enum { SILENT, MONITOR, CAPTURE, LISTEN, PAUSED };
enum {
    GOOD,
    SD_FAIL,
    GAP,
    LIMIT,
    NO_SPACE,
    BAD_WAV,
    TX_STALL,
    TX_UNDERRUN,
    NO_CRC,
    CRC_FAIL,
    OUTPUT_FAIL,
    REPORT_FAIL,
    CANCELLED,
    MEMORY_FAIL,
    RX_FAIL,
    VERIFIED,
    TEST_EXISTS,
    STAMINA_LIMIT
};
/* Playback reserves three more slots for rendered audio, stretch and WV I/O. */
enum { PLAY_SLOTS = SLOTS - SCAN_SLOTS - 3 };
extern Word mode, fault, peak[4], clipped[4], fill, high_water, gaps, part, take;
extern Word input_clip_events;
Word capture_capacity(void);
Word capture_batch(void);
Word scan_ready(void);
extern Word active_wv, wv_pending, time_alert_armed;
extern Word play_four, audio_format, write_retries;
extern U32 elapsed, frames, part_limit;
void encode(const Word *src, Word *dst, Word n, Word wide);
void decode(const Word *src, Word *dst, Word n, Word wide);
Word four_meters(void);
U32 pcm_bytes_per_second(Word fmt, Word four);
U32 recording_rate(Word fmt, Word four, Word type);
U32 remaining_seconds(U32 free_sectors);
void monitor(void);
Word begin_take(void);
Word end_take(void);
void halt_capture(void);
enum { NORMAL_SPEED, SPEED_125, SPEED_150, SPEED_175, DOUBLE_SPEED, HALF_SPEED };
extern Word play_speed, scrubbing, tx_issue;
extern U32 scrub_time;
typedef struct {
    Word id, fmt, four, wv, parts, checksum;
    U32 seconds, sectors;
} TakeInfo;
extern TakeInfo details;
Word describe_take(Word id);
Word listen(Word id);
Word seek_playback(U32 seconds);
void pause_playback(void);
void end_playback(void);
void pump(void);
/* Shared SD work. Only completed input is eligible for processing. */
Word prepare_audio(void);
Word write_audio(File *file, const Word *p, Word words, U32 *crc);
extern Word verify_pending, verify_tenths;
extern U32 verify_eta; /* Seconds left in the current take, zero while measuring. */
U32 verify_seconds_left(U32 done, U32 left, U32 ms);
void verify_step(void);
Word verify(Word id);
Word verify_tables(void);
U32 verify_crc(U32 crc, const Word *p, Word words);
Word save_checksum(Word id, Word index, Word wv, U32 crc);
Word read_checksum(Word id, Word index, Word wv, U32 *expected);
void crc_init(void);
U32 crc_words(U32 crc, const Word *p, Word n);
U32 combine(U32 crc, U32 other, U32 bytes);
U32 combine_large(U32 crc, U32 other, U32 bytes, Word high);
#endif
