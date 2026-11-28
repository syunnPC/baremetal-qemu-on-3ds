/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/cutils.h"
#include "qemu/module.h"
#include "qemu/option.h"
#include "qemu/queue.h"
#include "qemu/units.h"
#include "qapi/error.h"
#if QEMU_VERSION_MAJOR < 10
#include "qapi/qmp/qdict.h"
#else
#include "qobject/qdict.h"
#endif
#include "block/block-io.h"
#include "block/block_int.h"
#include "block/thread-pool.h"

#include "BootProfile.h"
#include "SdFat.h"

typedef struct CtrDisk {
  struct CtrFatFile File;
  bool Writable;
  bool FirstIsoRead;
  QLIST_ENTRY (CtrDisk) Next;
} CtrDisk;

static QLIST_HEAD (, CtrDisk) OpenFiles = QLIST_HEAD_INITIALIZER (OpenFiles);

static int
FatError (enum CtrFatStatus Status)
{
  switch (Status) {
    case CTR_FAT_OK: return 0;
    case CTR_FAT_NO_SPACE: return -ENOSPC;
    case CTR_FAT_TOO_LARGE: return -EFBIG;
    case CTR_FAT_NOT_FOUND: return -ENOENT;
    case CTR_FAT_EXISTS: return -EEXIST;
    case CTR_FAT_READ_ONLY: return -EROFS;
    case CTR_FAT_UNSUPPORTED: return -ENOTSUP;
    case CTR_FAT_FORMAT:
    case CTR_FAT_IO: return -EIO;
  }
  return -EIO;
}

static void
ParseFilename (const char *Filename, QDict *Options, Error **Errp)
{
  (void)Errp;
  bdrv_parse_filename_strip_prefix (Filename, "file:", Options);
}

static int
OpenDisk (BlockDriverState *State, QDict *Options, int Flags, Error **Errp)
{
  const char *Filename = qdict_get_try_str (Options, "filename");
  if (Filename == NULL || *Filename == '\0') {
    error_setg (Errp, "An SD card image path is required");
    return -EINVAL;
  }

  CtrDisk *Disk = State->opaque;
  struct CtrFatFile *File = &Disk->File;
  bool Writable = (Flags & BDRV_O_RDWR) != 0;
  enum CtrFatStatus Status = Writable ? ctr_fat_open_writable (Filename, File) :
                                      ctr_fat_open (Filename, File);
  if (Writable && Status == CTR_FAT_READ_ONLY) {
    int Result = bdrv_apply_auto_read_only (State, "The SD file is read-only", Errp);
    if (Result < 0) {
      return Result;
    }
    Writable = false;
    Status = ctr_fat_open (Filename, File);
  }
  if (Status != CTR_FAT_OK) {
    int Result = FatError (Status);
    error_setg_errno (Errp, -Result, "Could not open SD file '%s'", Filename);
    return Result;
  }

  CtrDisk *Other;
  QLIST_FOREACH (Other, &OpenFiles, Next) {
    if ((Writable || Other->Writable) && File->Mount == Other->File.Mount &&
        File->EntryLba == Other->File.EntryLba && File->EntryOffset == Other->File.EntryOffset) {
      error_setg (Errp, "SD file '%s' is already open by a conflicting block device", Filename);
      return -EBUSY;
    }
  }

  if (Writable || File->Size >= 64 * MiB) {
    struct CtrFatIndex *Index = g_try_new (struct CtrFatIndex, 1);
    if (Index != NULL && !ctr_fat_enable_index (File, Index)) {
      g_free (Index);
    }
  }
  size_t NameLength = strlen (Filename);
  Disk->FirstIsoRead = NameLength >= 4 && g_ascii_strcasecmp (Filename + NameLength - 4, ".iso") == 0;
  Disk->Writable = Writable;
  QLIST_INSERT_HEAD (&OpenFiles, Disk, Next);
  qdict_del (Options, "filename");
  return 0;
}

static void
CloseDisk (BlockDriverState *State)
{
  CtrDisk *Disk = State->opaque;
  if (Disk->Next.le_prev != NULL) {
    QLIST_REMOVE (Disk, Next);
  }
  g_free (Disk->File.Index);
}

static int64_t coroutine_fn
GetSize (BlockDriverState *State)
{
  CtrDisk *Disk = State->opaque;
  uint32_t Size = 0;
  int Result = FatError (ctr_fat_get_size (&Disk->File, &Size));
  return Result < 0 ? Result : (int64_t)Size;
}

struct IoRequest {
  struct CtrFatFile *File;
  bool FirstIsoRead;
  uint64_t Offset;
  size_t Size;
  QEMUIOVector *Vector;
};

static int
ReadDisk (void *Opaque)
{
  struct IoRequest *Request = Opaque;
  if (Request->FirstIsoRead) {
    ctr_boot_profile_first_iso ();
  }
  uint64_t Offset = Request->Offset;
  size_t Remaining = Request->Size;

  for (int Index = 0; Index < Request->Vector->niov && Remaining != 0; Index++) {
    struct iovec *Io = &Request->Vector->iov[Index];
    size_t Count = MIN (Io->iov_len, Remaining);
    size_t Read = 0;
    if (Offset <= UINT32_MAX) {
      int Result = FatError (ctr_fat_pread (Request->File, Offset, Io->iov_base, Count, &Read));
      if (Result < 0) {
        return Result;
      }
    }
    if (Read < Count) {
      memset ((uint8_t *)Io->iov_base + Read, 0, Count - Read);
    }
    Offset += Count;
    Remaining -= Count;
  }
  return Remaining == 0 ? 0 : -EINVAL;
}

static int
WriteDisk (void *Opaque)
{
  struct IoRequest *Request = Opaque;
  uint32_t Offset = Request->Offset;
  size_t Remaining = Request->Size;

  for (int Index = 0; Index < Request->Vector->niov && Remaining != 0; Index++) {
    struct iovec *Io = &Request->Vector->iov[Index];
    size_t Count = MIN (Io->iov_len, Remaining);
    if (Count != 0) {
      int Result = FatError (ctr_fat_pwrite (Request->File, Offset, Io->iov_base, Count));
      if (Result < 0) {
        return Result;
      }
    }
    Offset += Count;
    Remaining -= Count;
  }
  return Remaining == 0 ? 0 : -EINVAL;
}

static int coroutine_fn
ReadBlocks (BlockDriverState *State, int64_t Offset, int64_t Bytes,
            QEMUIOVector *Vector, BdrvRequestFlags Flags)
{
  (void)Flags;
  if (Offset < 0 || Bytes < 0 || (uint64_t)Bytes > Vector->size ||
      Offset > INT64_MAX - Bytes) {
    return -EINVAL;
  }

  CtrDisk *Disk = State->opaque;
  bool FirstIso = __atomic_load_n (&Disk->FirstIsoRead, __ATOMIC_RELAXED) &&
                  __atomic_exchange_n (&Disk->FirstIsoRead, false, __ATOMIC_RELAXED);
  struct IoRequest Request = { &Disk->File, FirstIso, Offset, Bytes, Vector };
  return thread_pool_submit_co (ReadDisk, &Request);
}

static int coroutine_fn
WriteBlocks (BlockDriverState *State, int64_t Offset, int64_t Bytes,
             QEMUIOVector *Vector, BdrvRequestFlags Flags)
{
  (void)Flags;
  CtrDisk *Disk = State->opaque;
  if (!Disk->Writable) {
    return -EROFS;
  }
  if (Offset < 0 || Bytes < 0 || (uint64_t)Bytes > Vector->size) {
    return -EINVAL;
  }
  if (Offset > UINT32_MAX || Bytes > UINT32_MAX - Offset) {
    return -EFBIG;
  }

  struct IoRequest Request = { &Disk->File, false, Offset, Bytes, Vector };
  return thread_pool_submit_co (WriteDisk, &Request);
}

static int coroutine_fn
FlushDisk (BlockDriverState *State)
{
  /* The SD service waits for the card to return to transfer state per write. */
  int64_t Result = GetSize (State);
  return Result < 0 ? Result : 0;
}

struct ResizeRequest {
  struct CtrFatFile *File;
  uint32_t Size;
  bool Exact;
};

static int
ResizeDisk (void *Opaque)
{
  struct ResizeRequest *Request = Opaque;
  uint32_t Size;
  int Result = FatError (ctr_fat_get_size (Request->File, &Size));
  if (Result >= 0 && (Request->Exact || Request->Size > Size)) {
    Result = FatError (ctr_fat_resize (Request->File, Request->Size));
  }
  return Result;
}

static int coroutine_fn
TruncateDisk (BlockDriverState *State, int64_t Offset, bool Exact,
              PreallocMode Prealloc, BdrvRequestFlags Flags, Error **Errp)
{
  (void)Flags;
  CtrDisk *Disk = State->opaque;
  int Result;

  if (!Disk->Writable) {
    Result = -EROFS;
  } else if (Offset < 0 || Offset > UINT32_MAX) {
    Result = Offset < 0 ? -EINVAL : -EFBIG;
  } else if (Prealloc != PREALLOC_MODE_OFF && Prealloc != PREALLOC_MODE_FALLOC &&
             Prealloc != PREALLOC_MODE_FULL) {
    Result = -ENOTSUP;
  } else {
    struct ResizeRequest Request = { &Disk->File, Offset, Exact };
    Result = thread_pool_submit_co (ResizeDisk, &Request);
  }
  if (Result < 0) {
    error_setg_errno (Errp, -Result, "Could not resize SD disk image");
  }
  return Result;
}

struct CreateRequest {
  const char *Filename;
  uint32_t Size;
};

static int
CreateDisk (void *Opaque)
{
  const struct CreateRequest *Request = Opaque;
  struct CtrFatFile File;
  enum CtrFatStatus Status = ctr_fat_create_writable (Request->Filename, &File);
  if (Status == CTR_FAT_OK && Request->Size != 0) {
    Status = ctr_fat_resize (&File, Request->Size);
  }
  return FatError (Status);
}

static int coroutine_fn
CreateImage (const char *Filename, uint64_t Size, PreallocMode Prealloc, Error **Errp)
{
  if (Size > UINT32_MAX) {
    error_setg (Errp, "SD file size exceeds the FAT32 limit");
    return -EFBIG;
  }
  if (Prealloc != PREALLOC_MODE_OFF && Prealloc != PREALLOC_MODE_FULL &&
      Prealloc != PREALLOC_MODE_FALLOC) {
    error_setg (Errp, "Unsupported SD file preallocation mode '%s'", PreallocMode_str (Prealloc));
    return -ENOTSUP;
  }

  strstart (Filename, "file:", &Filename);
  struct CreateRequest Request = { Filename, Size };
  int Result = thread_pool_submit_co (CreateDisk, &Request);
  if (Result < 0) {
    error_setg_errno (Errp, -Result, "Could not create SD file '%s'", Filename);
  }
  return Result;
}

static int coroutine_fn
CreateImageOptions (BlockdevCreateOptions *Options, Error **Errp)
{
  BlockdevCreateOptionsFile *File = &Options->u.file;
  if ((File->has_nocow && File->nocow) || File->has_extent_size_hint) {
    error_setg (Errp, "FAT32 does not support CoW attributes or extent size hints");
    return -ENOTSUP;
  }
  return CreateImage (File->filename, File->size,
                      File->has_preallocation ? File->preallocation : PREALLOC_MODE_OFF,
                      Errp);
}

static int coroutine_fn
CreateImageLegacy (BlockDriver *Driver, const char *Filename, QemuOpts *Options, Error **Errp)
{
  (void)Driver;
  return CreateImage (Filename, qemu_opt_get_size_del (Options, BLOCK_OPT_SIZE, 0),
                      PREALLOC_MODE_OFF, Errp);
}

static QemuOptsList CreateOptions = {
  .name = "file-create-opts",
  .head = QTAILQ_HEAD_INITIALIZER (CreateOptions.head),
  .desc = {
    { .name = BLOCK_OPT_SIZE, .type = QEMU_OPT_SIZE, .help = "Virtual disk size" },
    { }
  }
};

BlockDriver bdrv_file = {
  .format_name = "file",
  .protocol_name = "file",
  .instance_size = sizeof (CtrDisk),
  .bdrv_needs_filename = true,
  .bdrv_parse_filename = ParseFilename,
  .bdrv_open = OpenDisk,
  .bdrv_close = CloseDisk,
  .bdrv_co_getlength = GetSize,
  .bdrv_co_preadv = ReadBlocks,
  .bdrv_co_pwritev = WriteBlocks,
  .bdrv_co_flush_to_disk = FlushDisk,
  .bdrv_co_truncate = TruncateDisk,
  .bdrv_co_create = CreateImageOptions,
  .bdrv_co_create_opts = CreateImageLegacy,
  .create_opts = &CreateOptions,
};

static void
RegisterFileDriver (void)
{
  bdrv_register (&bdrv_file);
}

block_init (RegisterFileDriver);
