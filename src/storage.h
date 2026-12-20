/* SPDX-License-Identifier: MIT */
#ifndef STORAGE_H
#define STORAGE_H
#include "system.h"
typedef struct {
    U32 first, size, entry;
    Word offset, attr, size_high;
} File;
/* A 32-bit sector address bounds the usable part of a 64-bit file
 * length. Store the high word explicitly on the 16-bit DSP. */
static inline U32 file_sectors(const File *f)
{
    return ((U32)f->size_high << 23) + (f->size >> 9) + !!(f->size & 511u);
}
static inline void file_add_bytes(File *f, U32 bytes)
{
    U32 old = f->size;
    f->size += bytes;
    f->size_high += f->size < old;
}
static inline void file_remove_bytes(File *f, U32 bytes)
{
    f->size_high -= f->size < bytes;
    f->size -= bytes;
}
typedef struct {
    File file;
    U32 cluster, remaining;
    Word offset;
} Reader;
typedef struct {
    U32 clusters, available, root, dir, next;
    Word spc, files, last, next_take, folder;
} Media;
extern Media disk;
extern Word take_wv, take_parts;
extern Word io_error, full, cancelled;
extern Word block[SECTOR];
Word octet(const Word *p, Word i);
void put(Word *p, Word i, Word v);
void string_at(Word *p, Word i, const char *s);
Word match(const Word *p, Word i, const char *s);
U32 little(const Word *p, Word i);
void le(Word *p, Word i, U32 v);
void name_take(char *s, Word id, Word part, const char *ext);
void name_audio(char *s, Word id, Word part, Word wv);
Word audio_filename(char *out, const char *name, Word wv);
Word mount_card(void);
void unmount(void);
enum { SCAN_PENDING, SCAN_CLEAR, SCAN_TREE, SCAN_FAT, SCAN_RECLAIM, SCAN_DONE, SCAN_FAILED };
extern Word scan_state;
extern U32 orphan_clusters, freed_clusters;
void scan_restart(void);
void scan_slice(void);
void scan_card_detect(Word present);
void scan_release(void);
void scan_audio(void);
void media_recording(Word active);
Word format_card(void);
enum { LAST_FOLDER = 10 };
void folder_name(char *name, Word folder);
enum { NAME_OK, NAME_IO, NAME_INVALID, NAME_TAKEN, NAME_BLOCKED, NAME_NO_ROOM, NAME_NO_SLOT };
Word rename_folder(const char *name);
Word create_folder(const char *name);
void folder_title(char *s, Word folder);
Word select_folder(Word folder);
Word create_take_dir(void);
U32 take_sectors(Word id);
void close_writer(void);
Word scan_takes(void);
Word take_at(Word index);
Word find_file(const char *name, File *f);
Word read_open(Reader *r, const char *name);
Word skip_sectors(Reader *r, U32 n);
Word delete_take(Word id);
Word read_run(Reader *r, Word *dst, Word n);
Word read_data(Reader *r, Word *dst, Word n);
Word new_file(File *f, const char *name);
U32 recording_sectors(void);
Word writable(Word n, Word w);
Word append_data(File *f, const Word *data, Word n);
Word publish(File *f, const char *name, U32 size, const Word *header);
Word publish_large(File *f, const char *name, U32 size, Word size_high, const Word *header);
Word save_small(const char *name, const Word *p, Word length);
Word sync_info(void);
void lookahead(void);
Word same_medium(void);
#endif
