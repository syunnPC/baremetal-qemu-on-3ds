/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTR_ARM11_SD_FAT_H
#define CTR_ARM11_SD_FAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum CtrFatStatus {
  CTR_FAT_OK,
  CTR_FAT_IO,
  CTR_FAT_FORMAT,
  CTR_FAT_NOT_FOUND,
  CTR_FAT_TOO_LARGE,
  CTR_FAT_NO_SPACE,
  CTR_FAT_READ_ONLY,
  CTR_FAT_EXISTS,
  CTR_FAT_UNSUPPORTED
};

struct CtrFatIndex {
  unsigned Shift;
  uint32_t Count;
  uint32_t Clusters[1024];
};

struct CtrFatFile {
  uint32_t Size;
  uint32_t First;
  uint32_t Cluster;
  uint32_t ClusterIndex;
  uint32_t Mount;
  struct CtrFatIndex *Index;
  uint32_t EntryLba;
  unsigned EntryOffset;
  uint32_t Tail;
  uint32_t Allocated;
  bool Writable;
};

struct CtrFatSwap {
  struct CtrFatFile File;
  struct CtrFatIndex Index;
};

struct CtrFatDirectory {
  uint32_t First;
  uint32_t Cluster;
  uint32_t Mount;
  unsigned Sector;
  unsigned Offset;
  unsigned SectorsRead;
  bool     SectorCached;
  uint8_t  Data[512];
};

struct CtrFatDirEntry {
  uint32_t Cluster;
  bool     IsDirectory;
  char     Name[256];
};

enum CtrFatStatus ctr_fat_opendir (const char *Path, struct CtrFatDirectory *Directory);
enum CtrFatStatus ctr_fat_readdir (struct CtrFatDirectory *Directory,
                                  struct CtrFatDirEntry *Result);
void ctr_fat_rewinddir (struct CtrFatDirectory *Directory);

void ctr_fat_watch_requests (void (*Observer)(bool Write, uint32_t Ticks));
void ctr_fat_set_host (void (*Lock)(void), void (*Unlock)(void),
                       uint32_t (*Counter)(void), void (*Sample)(void));
enum CtrFatStatus ctr_fat_mount (void);
enum CtrFatStatus ctr_fat_open (const char *Path, struct CtrFatFile *File);
bool ctr_fat_enable_index (struct CtrFatFile *File, struct CtrFatIndex *Index);
enum CtrFatStatus ctr_fat_pread (struct CtrFatFile *File, uint32_t Offset,
                                void *Buffer, size_t Capacity, size_t *Read);
enum CtrFatStatus ctr_fat_open_writable (const char *Path, struct CtrFatFile *File);
enum CtrFatStatus ctr_fat_create_writable (const char *Path, struct CtrFatFile *File);
enum CtrFatStatus ctr_fat_resize (struct CtrFatFile *File, uint32_t Size);
enum CtrFatStatus ctr_fat_get_size (struct CtrFatFile *File, uint32_t *Size);
enum CtrFatStatus ctr_fat_pwrite (struct CtrFatFile *File, uint32_t Offset,
                                 const void *Buffer, size_t Size);

enum CtrFatStatus ctr_fat_swap_open (uint32_t Size, struct CtrFatSwap *Swap);
enum CtrFatStatus ctr_fat_swap_pread (struct CtrFatSwap *Swap, uint32_t Offset,
                                     void *Buffer, size_t Size);
enum CtrFatStatus ctr_fat_swap_pwrite (struct CtrFatSwap *Swap, uint32_t Offset,
                                      const void *Buffer, size_t Size);

enum CtrFatStatus ctr_fat_read (const char *Path, void *Buffer, size_t Capacity,
                               size_t *Size);

#endif
