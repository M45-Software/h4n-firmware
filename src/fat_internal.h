/* SPDX-License-Identifier: MIT */
#ifndef H4N_FAT_INTERNAL_H
#define H4N_FAT_INTERNAL_H
#include "storage.h"

#define END 0x0ffffff8UL
#define MASK 0x0fffffffUL
Word get16(const Word *p, Word i);
void set16(Word *p, Word i, Word v);
void dir_entry(Word *buf, Word offset, const char *name, Word attr, U32 cluster, U32 size);
Word media_volume(U32 start, U32 first, U32 length, Word copies);
void media_expand(void);
void media_trim(void);
void scan_fat_write(U32 offset, const Word *before, const Word *after);
const Word *media_fat(U32 lba, Word *used, Word check);
/* Cache only filesystem metadata. Every write maintains cache coherence. */
typedef enum { READ_METADATA, WRITE_SECTORS, READ_FILE_DATA } MediaOp;
Word media_io(U32 lba, Word *p, Word n, MediaOp op);
/* Streaming metadata only. Consume before the next scratch or mirror use.
 * n is the known contiguous extent on entry, sectors returned on success. */
const Word *media_stream(U32 lba, Word *n, Word *fallback);
Word media_zero_directory(U32 lba, Word *fallback);
Word discard_scratch(const File *f, const char *name);
void enumerate_takes(void);
void reserve_take_name(const Word *buf);
void index_audio_file(const Word *buf, Word offset, Word size_high);
#endif
