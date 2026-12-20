/* SPDX-License-Identifier: MIT */
#ifndef H4N_EXFAT_H
#define H4N_EXFAT_H
#include "storage.h"

enum { FILE_CONTIGUOUS = 256, EXFAT_FOLDER_NAME_MAX = 20 };
extern Word exfat_mounted, exfat_writes_enabled;
Word exfat_prepare_write(void);
void exfat_stop_writes(void);
Word exfat_create_take_directory(const char *name, File *file);
Word exfat_scan_folders(void);
Word exfat_load_folder(Word folder, File *file);
Word exfat_folder_title(Word folder, char *name);
Word exfat_edit_folder(const char *name, Word creating, Word current, Word *selected);
Word format_exfat_card(void);
Word recommend_exfat(void);
Word exfat_mount(U32 base, U32 length, const Word *boot);
U32 exfat_first(U32 cluster);
U32 exfat_next(U32 cluster);
/* Pass a null result to check name occupancy independently of stream usability. */
Word exfat_find(const File *directory, const char *name, File *file);
Word exfat_cluster_free(U32 cluster);
Word exfat_allocate_run(U32 start, Word clusters);
Word exfat_set_links(U32 start, Word clusters, U32 following);
Word exfat_materialize_extent(U32 start, U32 last);
Word exfat_grow_directory(File *directory);
Word exfat_delete_files(const File *folder, const File *files, Word count);
Word exfat_entry_slot(const File *directory, File *entry);
Word exfat_publish_entry(const File *entry, const char *name, U32 length, Word flags);
Word exfat_publish_stream(const File *entry, const char *name, U32 length, Word high, Word flags);
#endif
