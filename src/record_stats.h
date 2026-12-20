/* SPDX-License-Identifier: MIT */
#ifndef RECORD_STATS_H
#define RECORD_STATS_H
#include "audio.h"

enum { IN_CHECKPOINT = 1, IN_JOURNAL = 2 };
void stats_start(void);
void stats_stop(void);
void stats_drop(U32 section, Word lost, Word full_queue);
void stats_enter(Word phase);
Word stats_leave(Word phase, Word result);
Word stats_write(U32 lba, Word *data, Word sectors);
Word stats_save(void);
#endif
