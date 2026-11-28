/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#include "Host.h"
#include "Lock.h"

struct Mapping {
  struct Mapping *Next;
  void *Address;
  size_t Length;
};

static struct CtrHostLock MappingLock;
static struct Mapping *Mappings;

void *
ctr_host_copy_mapping (int Fd, off_t Offset, size_t Length, size_t Alignment)
{
  uint64_t OffsetMax = (sizeof (off_t) <= 4) ? INT32_MAX : INT64_MAX;
  if (Offset < 0 || (uint64_t)Offset + Length > OffsetMax) {
    errno = EINVAL;
    return NULL;
  }

  char *Memory = ctr_host_alloc_pages (Length, Alignment);
  if (Memory == NULL) {
    return NULL;
  }
  if (Fd < 0) {
    return Memory;
  }

  size_t Count = 0;
  while (Count < Length) {
    ssize_t Read = pread (Fd, Memory + Count, Length - Count, (uint64_t)Offset + Count);
    if (Read <= 0) {
      int Error = Read == 0 ? EIO : errno;
      ctr_host_free_pages (Memory);
      errno = Error;
      return NULL;
    }
    Count += Read;
  }
  return Memory;
}

void *
mmap (void *Address, size_t Length, int Protection, int Flags, int Fd, off_t Offset)
{
  /* Only complete new maps with unrestricted access fit this address space. */
  if (Address != NULL || (Flags & ~(MAP_PRIVATE | MAP_ANONYMOUS)) != 0 ||
      !(Flags & MAP_PRIVATE) || Protection != (PROT_READ | PROT_WRITE)) {
    errno = ENOTSUP;
    return MAP_FAILED;
  }
  if (Flags & MAP_ANONYMOUS) {
    if (Fd != -1 || Offset != 0) {
      errno = EINVAL;
      return MAP_FAILED;
    }
  } else if (Fd < 0 || Offset % getpagesize () != 0) {
    errno = EINVAL;
    return MAP_FAILED;
  }

  struct Mapping *Mapping = malloc (sizeof (*Mapping));
  if (Mapping == NULL) {
    return MAP_FAILED;
  }
  void *Memory = ctr_host_copy_mapping (Fd, Offset, Length, getpagesize ());
  if (Memory == NULL) {
    int Error = errno;
    free (Mapping);
    errno = Error;
    return MAP_FAILED;
  }

  ctr_host_lock (&MappingLock);
  *Mapping = (struct Mapping) { .Next = Mappings, .Address = Memory, .Length = Length };
  Mappings = Mapping;
  ctr_host_unlock (&MappingLock);
  return Memory;
}

int
munmap (void *Address, size_t Length)
{
  if (Address == NULL || Address == MAP_FAILED || Length == 0) {
    errno = EINVAL;
    return -1;
  }
  ctr_host_lock (&MappingLock);
  struct Mapping **Link = &Mappings;
  while (*Link != NULL && (*Link)->Address != Address) {
    Link = &(*Link)->Next;
  }
  struct Mapping *Mapping = *Link;
  if (Mapping == NULL || Mapping->Length != Length) {
    ctr_host_unlock (&MappingLock);
    errno = EINVAL;
    return -1;
  }
  *Link = Mapping->Next;
  ctr_host_unlock (&MappingLock);

  ctr_host_free_pages (Address);
  free (Mapping);
  return 0;
}

int
mprotect (void *Address, size_t Length, int Protection)
{
  (void)Address;
  (void)Length;
  (void)Protection;
  errno = ENOTSUP;
  return -1;
}
