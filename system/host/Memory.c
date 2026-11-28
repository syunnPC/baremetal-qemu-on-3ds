/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <errno.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "Host.h"
#include "Lock.h"
#include "Thread.h"

extern unsigned char __ctr_host_heap_start[];
extern unsigned char __ctr_host_heap_end[];

void ctrboot_tcg_sync_code (void *Start, void *End);

static void *
SbrkLocked (ptrdiff_t Change)
{
  static uintptr_t HeapBreak;
  uintptr_t Begin = (uintptr_t)__ctr_host_heap_start;
  uintptr_t End = (uintptr_t)__ctr_host_heap_end;
  if (HeapBreak == 0) {
    HeapBreak = Begin;
  }

  uintptr_t Prior = HeapBreak;
  if (Change >= 0) {
    if ((uintptr_t)Change > End - HeapBreak) {
      errno = ENOMEM;
      return (void *)-1;
    }
    HeapBreak += (uintptr_t)Change;
  } else {
    uintptr_t Released = (uintptr_t)(-(Change + 1)) + 1;
    if (Released > HeapBreak - Begin) {
      errno = EINVAL;
      return (void *)-1;
    }
    HeapBreak -= Released;
  }
  return (void *)Prior;
}

void *
_sbrk (ptrdiff_t Change)
{
  static struct CtrHostLock HeapLock;
  ctr_host_lock (&HeapLock);
  void *Prior = SbrkLocked (Change);
  ctr_host_unlock (&HeapLock);
  return Prior;
}

int
getpagesize (void)
{
  return 4096;
}

long
sysconf (int Name)
{
  switch (Name) {
    case _SC_PAGESIZE:
      return getpagesize ();
    case _SC_PHYS_PAGES:
      return ((uintptr_t)__ctr_host_heap_end - (uintptr_t)__ctr_host_heap_start) / getpagesize ();
    case _SC_NPROCESSORS_CONF:
    case _SC_NPROCESSORS_ONLN:
      return ctr_thread_online_count ();
    case _SC_OPEN_MAX:
      return CTR_HOST_MAX_FDS;
    case _SC_THREAD_STACK_MIN:
      return 16 * 1024;
    case _SC_LEVEL1_DCACHE_LINESIZE:
    case _SC_LEVEL1_ICACHE_LINESIZE:
      return 32;
    default:
      errno = EINVAL;
      return -1;
  }
}

void *
ctr_host_alloc_pages (size_t Size, size_t Alignment)
{
  if (Size == 0 || Alignment < sizeof (void *) || (Alignment & (Alignment - 1)) != 0) {
    errno = EINVAL;
    return NULL;
  }
  if (Size > SIZE_MAX - Alignment) {
    errno = ENOMEM;
    return NULL;
  }
  void *Memory = memalign (Alignment, Size);
  if (Memory != NULL) {
    memset (Memory, 0, Size);
  }
  return Memory;
}

enum {
  UpperSize = CTR_HOST_HIGH_FCRAM_END - CTR_HOST_HIGH_FCRAM_BASE,
  UpperSlots = 128
};

struct UpperAllocation {
  uintptr_t Address;
  size_t Size;
  bool Executable;
};

static struct CtrHostLock UpperLock;
static bool UpperReady;
static size_t GuestSize;
static struct UpperAllocation UpperAllocations[UpperSlots];

void
ctr_host_reserve_machine_ram (uint64_t Size)
{
  if (!ctr_host_high_fcram_ready ()) {
    return;
  }
  ctr_host_lock (&UpperLock);
  for (unsigned Index = 0; Index < UpperSlots; Index++) {
    if (UpperAllocations[Index].Address != 0) {
      ctr_host_unlock (&UpperLock);
      return;
    }
  }
  GuestSize = Size <= UpperSize ? (Size + getpagesize () - 1) &
                                  ~(size_t)(getpagesize () - 1) : 0;
  UpperReady = Size <= UpperSize;
  ctr_host_unlock (&UpperLock);
}

static bool
ValidUpperRequest (size_t Size, size_t Alignment)
{
  return Size != 0 && Size <= UpperSize && Size % getpagesize () == 0 &&
         Alignment >= (size_t)getpagesize () && (Alignment & (Alignment - 1)) == 0;
}

static struct UpperAllocation *
AvailableSlot (void)
{
  for (unsigned Index = 0; Index < UpperSlots; Index++) {
    if (UpperAllocations[Index].Address == 0) {
      return &UpperAllocations[Index];
    }
  }
  return NULL;
}

static struct UpperAllocation *
Overlap (uintptr_t Address, size_t Size)
{
  for (unsigned Index = 0; Index < UpperSlots; Index++) {
    struct UpperAllocation *Used = &UpperAllocations[Index];
    if (Used->Address != 0 && Address < Used->Address + Used->Size &&
        Used->Address < Address + Size) {
      return Used;
    }
  }
  return NULL;
}

static void *
ZeroUpper (uintptr_t Address, size_t Size)
{
  void *Memory = (void *)Address;
  if (Memory != NULL) {
    memset (Memory, 0, Size);
  }
  return Memory;
}

void *
ctr_host_alloc_machine_ram (size_t Size, size_t Alignment)
{
  if (!ValidUpperRequest (Size, Alignment) ||
      (CTR_HOST_HIGH_FCRAM_BASE & (Alignment - 1)) != 0) {
    return NULL;
  }
  uintptr_t Address = 0;
  ctr_host_lock (&UpperLock);
  if (UpperReady && Size == GuestSize &&
      Overlap (CTR_HOST_HIGH_FCRAM_BASE, Size) == NULL) {
    struct UpperAllocation *Slot = AvailableSlot ();
    if (Slot != NULL) {
      Address = CTR_HOST_HIGH_FCRAM_BASE;
      *Slot = (struct UpperAllocation) { Address, Size, false };
    }
  }
  ctr_host_unlock (&UpperLock);
  return ZeroUpper (Address, Size);
}

void *
ctr_host_alloc_anon_ram (size_t Size, size_t Alignment)
{
  if (!ValidUpperRequest (Size, Alignment)) {
    return NULL;
  }
  uintptr_t Result = 0;
  ctr_host_lock (&UpperLock);
  struct UpperAllocation *Slot = UpperReady ? AvailableSlot () : NULL;
  if (Slot != NULL) {
    uintptr_t Address = CTR_HOST_HIGH_FCRAM_BASE + GuestSize;
    for (;;) {
      Address = (Address + Alignment - 1) & ~(uintptr_t)(Alignment - 1);
      if (Address > CTR_HOST_HIGH_FCRAM_END - Size) {
        break;
      }
      struct UpperAllocation *Used = Overlap (Address, Size);
      if (Used == NULL) {
        *Slot = (struct UpperAllocation) { Address, Size, false };
        Result = Address;
        break;
      }
      Address = Used->Address + Used->Size;
    }
  }
  ctr_host_unlock (&UpperLock);
  return ZeroUpper (Result, Size);
}

void *
ctr_host_alloc_tcg (size_t Size, size_t Alignment, void **Exec)
{
  *Exec = NULL;
  if (!ValidUpperRequest (Size, Alignment)) {
    return NULL;
  }
  size_t Mapped = (Size + CTR_HOST_SECTION_SIZE - 1) &
                  ~(size_t)(CTR_HOST_SECTION_SIZE - 1);
  if (Alignment < CTR_HOST_SECTION_SIZE) {
    Alignment = CTR_HOST_SECTION_SIZE;
  }

  uintptr_t Result = 0;
  ctr_host_lock (&UpperLock);
  struct UpperAllocation *Slot = UpperReady ? AvailableSlot () : NULL;
  uintptr_t Top = CTR_HOST_HIGH_FCRAM_END;
  while (Slot != NULL && Top >= CTR_HOST_HIGH_FCRAM_BASE + GuestSize + Mapped) {
    uintptr_t Address = (Top - Mapped) & ~(uintptr_t)(Alignment - 1);
    if (Address < CTR_HOST_HIGH_FCRAM_BASE + GuestSize) {
      break;
    }
    struct UpperAllocation *Used = Overlap (Address, Mapped);
    if (Used != NULL) {
      Top = Used->Address;
      continue;
    }
    if (ctr_host_map_tcg (Address, Mapped, true)) {
      *Slot = (struct UpperAllocation) { Address, Mapped, true };
      Result = Address;
      *Exec = (void *)(CTR_HOST_HIGH_FCRAM_EXEC_BASE + Address - CTR_HOST_HIGH_FCRAM_BASE);
    }
    break;
  }
  ctr_host_unlock (&UpperLock);
  return ZeroUpper (Result, Mapped);
}

void
ctr_host_free_pages (void *Memory)
{
  uintptr_t Address = (uintptr_t)Memory;
  if (Address < CTR_HOST_HIGH_FCRAM_BASE || Address >= CTR_HOST_HIGH_FCRAM_END) {
    free (Memory);
    return;
  }
  ctr_host_lock (&UpperLock);
  for (unsigned Index = 0; Index < UpperSlots; Index++) {
    struct UpperAllocation *Slot = &UpperAllocations[Index];
    if (Slot->Address == Address) {
      if (!Slot->Executable || ctr_host_map_tcg (Address, Slot->Size, false)) {
        Slot->Address = 0;
      }
      break;
    }
  }
  ctr_host_unlock (&UpperLock);
}

void
ctr_host_sync_code (void *Start, void *End)
{
  ctrboot_tcg_sync_code (Start, End);
}

void
ctr_host_sync_code_alias (uintptr_t Rx, uintptr_t Rw, size_t Size)
{
  if (Rx == Rw) {
    ctr_host_sync_code ((void *)Rw, (void *)(Rw + Size));
    return;
  }

  for (uintptr_t At = Rw & ~(uintptr_t)31; At < Rw + Size; At += 32) {
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" :: "r" (At) : "memory");
  }
  __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" :: "r" (0) : "memory");
  for (uintptr_t At = Rx & ~(uintptr_t)31; At < Rx + Size; At += 32) {
    __asm__ volatile ("mcr p15, 0, %0, c7, c5, 1" :: "r" (At) : "memory");
  }
  __asm__ volatile ("mcr p15, 0, %0, c7, c5, 6\n\t"
                    "mcr p15, 0, %0, c7, c10, 4\n\t"
                    "mcr p15, 0, %0, c7, c5, 4" :: "r" (0) : "memory");
}

void
__clear_cache (void *Start, void *End)
{
  ctr_host_sync_code (Start, End);
}
