/* SPDX-License-Identifier: MIT */
#ifndef H4N_SYSTEM_H
#define H4N_SYSTEM_H
#include "recorder.h"
#include "hal.h"
#define BASE_VERSION "0.6.114"
#ifdef WITH_SPEECH
#define VERSION BASE_VERSION " V27"
#else
#define VERSION BASE_VERSION
#endif
#define RATE_POLL_MS (stamina ? 32 : 16)
#define METER_MS (stamina ? 192 : 96)
#define MAX32 ((U32)0xffffffffUL)
#define LEN(a) (sizeof(a) / sizeof((a)[0]))
#define TICKS(start) ((Word)(ticks - (start)))
#define FRAME_WORDS(f) ((Word)(2 + ((f) & 1)))
extern volatile Word ticks;
/* Sampled once at boot. Never change clock profiles with DMA running. */
extern Word stamina;
extern Word stamina_position; /* Physical switch, independent of the boot profile. */
enum { POWER_ADAPTER = 4 }; /* Otherwise battery holds 0 to 3 bars. */
enum { SOURCE_MIC, SOURCE_IN1, SOURCE_IN2, SOURCE_COUNT };
extern Word profile, source, gains[SOURCE_COUNT], battery, power_key;
Word recording_profile(void);
extern Word sd_status, sd_command, sd_reply, sd_retries;
/* A full CSD v2 card has 2^32 sectors. Its last LBA fits in U32. */
extern U32 sd_lba, last_lba;
Word card_range(U32 lba, U32 count);
U32 divide(U32 n, U32 d);
U32 rate(Word fmt);
char *decimal_field(char *out, Word width, Word value);
Word decimal_reversed(char *digits, U32 value, Word minimum);
void clear_words(Word *p, Word n);
void copy_words(Word *p, const Word *q, Word n);

Word memory_ok(void);
void service_audio(void);
extern Word progress_percent;
void progress_begin(U32 total);
void progress_advance(Word sectors_done);
void progress(void);
void app_init(void);
void prepare_shutdown(void);
void step(void);
#endif
