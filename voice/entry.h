/* SPDX-License-Identifier: MIT */
#ifndef VOICE_ENTRY_H
#define VOICE_ENTRY_H
#include "recorder.h"
enum { VOICE_WIDTH = 20, VOICE_RADIUS = 2, VOICE_VISIBLE = 2*VOICE_RADIUS+1 };
typedef struct {
    Word length, pos, marked[VOICE_WIDTH], listening, finishing, accepted, dots;
    Word creating, original;
    char text[VOICE_WIDTH+1], draft;
    const char *notice;
} VoiceEntry;
extern VoiceEntry voice;
void voice_open(Word creating);
void voice_close(Word resume);
void voice_rx(const Word *samples, Word lost);
Word voice_process(void);
Word voice_processing(void);
void voice_keys(Action key);
void voice_choices(char out[VOICE_VISIBLE]);
const char *voice_status(void);
#endif
