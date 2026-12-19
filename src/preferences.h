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
/* Request after applying a change. Service on each foreground poll even
 * if temporary state prevents a save. Shutdown bypasses timing only.
 * Returns zero only when a write was due and could not be completed. */
enum { PREF_NORMAL, PREF_DEFER, PREF_SHUTDOWN };
void preferences_request(void);
Word preferences_service(Word policy);
const char *preferences_status(void);
#endif
