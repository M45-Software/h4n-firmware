/* SPDX-License-Identifier: MIT */
#ifndef H4N_WV_H
#define H4N_WV_H
#include "audio.h"

/* Two independent mono blocks. Capture uses wv_pack_rx() in memory,
 * playback decodes to four DMA words per frame (right, then left).
 * Sizes are sectors on disk and stereo frames in memory. */
#define WV_FRAMES 2048
#define WV_SECTORS 5 /* 5 bits per sample per channel including headers */
void wv_pack_rx(const Word *rx, Word *out, Word frames, Word wide);
Word wv_encode(const Word *pcm, Word *out, Word fmt, U32 index, Word frames);
Word wv_lossy(const Word *p);
Word wv_profile(const Word *p);
Word wv_sectors(const Word *p, Word fmt, U32 index);
Word wv_decode(const Word *p, Word *pcm, Word fmt, Word sectors);
#endif
