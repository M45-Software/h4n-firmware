/* SPDX-License-Identifier: MIT */
#ifndef H4N_WAVE_HEADER_H
#define H4N_WAVE_HEADER_H
#include "storage.h"

void wave_header(Word *p, U32 bytes, Word high, U32 frames, Word fmt, Word four);
Word wave_header_read(const Word *p, const File *file, U32 *frames, Word *fmt, Word *four);
#endif
