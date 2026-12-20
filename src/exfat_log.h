/* SPDX-License-Identifier: MIT */
#ifndef H4N_EXFAT_LOG_H
#define H4N_EXFAT_LOG_H
#include "storage.h"

/* A preallocated contiguous file holds two control sectors followed by
 * pairs of before-image and address sectors. All LBAs are device relative. */
enum { LOG_INVALID, LOG_VALID, LOG_FOREIGN };
/* Creation is allowed only on a freshly selected, unallocated extent. */
Word exfat_log_create(U32 first, Word length, U32 volume_start, U32 volume_length);
Word exfat_log_open(U32 first, Word length, U32 volume_start, U32 volume_length);
Word exfat_log_installing(void);
void exfat_log_manage_dirty(void);
Word exfat_log_begin(void);
Word exfat_log_ensure(void);
Word exfat_log_write(U32 target, Word *replacement);
/* File headers and sidecars bypass metadata caching even for undo. */
Word exfat_log_file(U32 target, Word *replacement);
Word exfat_log_commit(void);
Word exfat_log_pending(void);
Word exfat_log_headroom(void);
Word exfat_log_recover(void);
#endif
