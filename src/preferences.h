/* SPDX-License-Identifier: MIT */
#ifndef H4N_PREFERENCES_H
#define H4N_PREFERENCES_H
#include "types.h"

/* Offsets below are words within one 64 KiB block. */
#define PREF_WORDS 0x8000u
enum { NOR_UNAVAILABLE, NOR_READ_ONLY, NOR_APPEND };
extern Word nor_vendor, nor_device, preferred_folder;
extern const char *nor_problem;
Word nor_probe(void);
Word nor_read(Word bank, Word offset);
Word stock_word(Word bank, Word offset);
Word nor_erase(Word bank);
Word nor_program(Word bank, Word offset, Word value);

void preferences_init(void);
Word preferences_loaded(void);
Word preferences_save(void);
const char *preferences_status(void);
#endif
