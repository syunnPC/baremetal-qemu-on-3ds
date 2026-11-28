/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_SYS_MMAN_H
#define CTR_SYSTEM_SYS_MMAN_H

#include <stddef.h>
#include <sys/types.h>

#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4

#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON      MAP_ANONYMOUS
#define MAP_NORESERVE 0x4000

#define MAP_FAILED ((void *)-1)

void *mmap (void *Address, size_t Length, int Protection, int Flags, int Fd, off_t Offset);
int munmap (void *Address, size_t Length);
int mprotect (void *Address, size_t Length, int Protection);

#endif
