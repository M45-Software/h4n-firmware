/* SPDX-License-Identifier: MIT */
#ifndef VOICE_ACOUSTIC_H
#define VOICE_ACOUSTIC_H
#include "fixed.h"

/* Persistent features live in the SDRAM voice workspace. The single
 * recognizer shares internal scratch between FFT and convolution passes. */
enum { BANDS = 24, PICKS = 6 };
typedef struct {
    int16_t bands[MAX_FRAME][BANDS];
    int16_t logits[SYMBOL_COUNT];
    int32_t votes[SYMBOL_COUNT];
    Word frames, view;
    Word layer, channel, cursor;
    Word choice[PICKS], current;
    U32 cost[PICKS];
    Word promote;
    Word leading, challenger;
    Word close_count;
    int16_t lead[4][BANDS];
} Acoustic;
void acoustic_review(Acoustic *net, const Word *symbols);
void acoustic_lead_vote(Acoustic *net, const Word *symbols);
void acoustic_frame(int16_t *bands, const int16_t *x, Word shift);
void acoustic_start(Acoustic *net, Word count);
Word acoustic_step(Acoustic *net);
Word acoustic_rank(Acoustic *net, Word *symbols, Word *uncertain);
#endif
