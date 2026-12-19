/* SPDX-License-Identifier: MIT */
#ifndef VOICE_FIXED_H
#define VOICE_FIXED_H
#include "types.h"
#include <stdint.h>
#define DIGITS "0123456789"
#define LETTERS "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define SEPARATORS "- "
#define ALPHABET DIGITS LETTERS SEPARATORS
enum { DIGIT_COUNT = sizeof(DIGITS) - 1, SYMBOL_COUNT = sizeof(ALPHABET) - 1, HOP = 80, ORDER = 10, MAX_FRAME = 120 };
enum { WAITING, HEARING, MATCHING, RESULT, TOO_LOUD, TOO_LONG, TOO_SHORT };
extern Word state, best[4], check_word, calibration;
extern Word near_count;
extern const Word voice_model[];
Word voice_workspace_blocks(void);
void reset_voice(void);
Word voice_idle(void);
void next_voice(void);
Word valid_model(void);
/* Consume up to count mono samples, stopping at a match or rejection.
 * A null input supplies silence for the final drain. */
Word feed_48k(const int16_t *mono, Word count);
void match_step(void);
#endif
