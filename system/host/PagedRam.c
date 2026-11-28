/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/cutils.h"
#include "qemu/lockable.h"
#include "qemu/thread.h"
#include "qapi/error.h"
#if QEMU_VERSION_MAJOR < 10
#include "exec/memory.h"
#else
#include "system/memory.h"
#endif

#include "PagedRam.h"
#include "SdFat.h"

enum {
  PageSize = 4096,
  CachePages = 128
};

struct Page {
  uint32_t Offset;
  bool Valid;
  bool Dirty;
  uint8_t Data[PageSize];
};

struct PagedRam {
  MemoryRegion Memory;
  QemuMutex Lock;
  struct CtrFatSwap Swap;
  bool Failed;
  struct Page Cache[CachePages];
  uint8_t Stored[];
};

static struct Page *
GetPage (struct PagedRam *Pager, uint32_t Address)
{
  uint32_t Number = Address / PageSize;
  uint32_t Offset = Number * PageSize;
  struct Page *Page = &Pager->Cache[Number % CachePages];

  if (Pager->Failed) {
    return NULL;
  }
  if (Page->Valid && Page->Offset == Offset) {
    return Page;
  }
  if (Page->Dirty) {
    uint32_t Prior = Page->Offset / PageSize;
    uint8_t Bit = 1u << (Prior % 8);
    if (buffer_is_zero (Page->Data, sizeof (Page->Data))) {
      Pager->Stored[Prior / 8] &= ~Bit;
    } else if (ctr_fat_swap_pwrite (&Pager->Swap, Page->Offset, Page->Data,
                                    sizeof (Page->Data)) == CTR_FAT_OK) {
      Pager->Stored[Prior / 8] |= Bit;
    } else {
      Pager->Failed = true;
      return NULL;
    }
  }

  if (Pager->Stored[Number / 8] & (1u << (Number % 8))) {
    if (ctr_fat_swap_pread (&Pager->Swap, Offset, Page->Data,
                            sizeof (Page->Data)) != CTR_FAT_OK) {
      Pager->Failed = true;
      return NULL;
    }
  } else {
    memset (Page->Data, 0, sizeof (Page->Data));
  }
  Page->Offset = Offset;
  Page->Valid = true;
  Page->Dirty = false;
  return Page;
}

static MemTxResult
ReadPage (void *Opaque, hwaddr Address, uint64_t *Value, unsigned Size,
          MemTxAttrs Attributes)
{
  struct PagedRam *Pager = Opaque;
  QEMU_LOCK_GUARD (&Pager->Lock);

  (void)Attributes;
  *Value = 0;
  for (unsigned Byte = 0; Byte < Size;) {
    struct Page *Page = GetPage (Pager, Address);
    unsigned Offset = Address % PageSize;
    unsigned Count = MIN (Size - Byte, PageSize - Offset);
    if (Page == NULL) {
      return MEMTX_ERROR;
    }
    for (unsigned Index = 0; Index < Count; ++Index, ++Byte) {
      *Value |= (uint64_t)Page->Data[Offset + Index] << (8 * Byte);
    }
    Address += Count;
  }
  return MEMTX_OK;
}

static MemTxResult
WritePage (void *Opaque, hwaddr Address, uint64_t Value, unsigned Size,
           MemTxAttrs Attributes)
{
  struct PagedRam *Pager = Opaque;
  QEMU_LOCK_GUARD (&Pager->Lock);

  (void)Attributes;
  for (unsigned Byte = 0; Byte < Size;) {
    struct Page *Page = GetPage (Pager, Address);
    unsigned Offset = Address % PageSize;
    unsigned Count = MIN (Size - Byte, PageSize - Offset);
    if (Page == NULL) {
      return MEMTX_ERROR;
    }
    for (unsigned Index = 0; Index < Count; ++Index, ++Byte) {
      Page->Data[Offset + Index] = Value >> (8 * Byte);
    }
    Page->Dirty = true;
    Address += Count;
  }
  return MEMTX_OK;
}

static const MemoryRegionOps PagedRamOps = {
  .read_with_attrs = ReadPage,
  .write_with_attrs = WritePage,
  .endianness = DEVICE_LITTLE_ENDIAN,
  .valid = {
    .min_access_size = 1,
    .max_access_size = 8,
    .unaligned = true
  },
  .impl = {
    .min_access_size = 1,
    .max_access_size = 8,
    .unaligned = true
  }
};

MemoryRegion *
ctr_paged_ram_create (Object *Owner, uint64_t Size, Error **Errp)
{
  if (Size == 0 || Size > UINT32_MAX || Size % PageSize != 0) {
    error_setg (Errp, "Paged RAM backing must be a nonzero multiple of 4096 bytes below 4 GiB");
    return NULL;
  }

  struct PagedRam *Pager = g_try_malloc0 (sizeof (*Pager) + DIV_ROUND_UP (Size / PageSize, 8));
  if (Pager == NULL) {
    error_setg (Errp, "Could not allocate the paged RAM cache");
    return NULL;
  }
  enum CtrFatStatus Status = ctr_fat_mount ();
  if (Status == CTR_FAT_OK) {
    Status = ctr_fat_swap_open (Size, &Pager->Swap);
  }
  if (Status != CTR_FAT_OK) {
    g_free (Pager);
    if (Status == CTR_FAT_NO_SPACE) {
      error_setg (Errp, "Not enough FAT32 SD space for a %" PRIu64 "-byte CTRBOOT.SWP",
                  Size);
    } else {
      error_setg (Errp, "Could not prepare CTRBOOT.SWP on writable FAT32 SD for %" PRIu64 " bytes",
                  Size);
    }
    return NULL;
  }

  qemu_mutex_init (&Pager->Lock);
  /* Cold instruction fetches use one-shot TCG blocks without cached RAM pointers. */
  memory_region_init_io (&Pager->Memory, Owner, &PagedRamOps, Pager, "ctr.paged-ram", Size);
  return &Pager->Memory;
}
