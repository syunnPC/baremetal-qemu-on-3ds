/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "BootProfile.h"
#include "Host.h"
#include "Lock.h"
#include "SdFat.h"
#include "diagnostic.h"

enum HandleKind { Input, Console, SdFile, PipeReader, PipeWriter };

#define PIPE_CAPACITY 512U
#define MAX_IO_SIZE (SIZE_MAX >> 1)

struct Pipe {
  bool     ReaderOpen;
  bool     WriterOpen;
  unsigned Head;
  unsigned Size;
  uint8_t  Buffer[PIPE_CAPACITY];
};

struct Handle {
  enum HandleKind Kind;
  unsigned References;
  int      StatusFlags;
  uint32_t Offset;
  union {
    struct CtrFatFile File;
    struct Pipe     *Pipe;
  };
};

struct Descriptor {
  struct Handle *Handle;
  unsigned      Generation;
  int           Flags;
};

static struct Handle Handles[CTR_HOST_MAX_FDS] = {
  [0] = { .Kind = Input, .References = 1, .StatusFlags = O_RDONLY },
  [1] = { .Kind = Console, .References = 1, .StatusFlags = O_WRONLY },
  [2] = { .Kind = Console, .References = 1, .StatusFlags = O_WRONLY }
};
static struct Descriptor Descriptors[CTR_HOST_MAX_FDS] = {
  [0] = { .Handle = &Handles[0] },
  [1] = { .Handle = &Handles[1] },
  [2] = { .Handle = &Handles[2] }
};
static struct Pipe Pipes[16];
static pthread_mutex_t HandleLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t FileChange = PTHREAD_COND_INITIALIZER;
static struct CtrHostLock FatLock;
static struct CtrHostLock ConsoleLock;
static bool GuestDisplay;

_Noreturn void CtrTcgHalt (void);

static void
LockHandles (void)
{
  if (pthread_mutex_lock (&HandleLock) != 0) {
    CtrTcgHalt ();
  }
}

static void
UnlockHandles (void)
{
  if (pthread_mutex_unlock (&HandleLock) != 0) {
    CtrTcgHalt ();
  }
}

static void
LockFat (void)
{
  ctr_host_lock (&FatLock);
}

static void
UnlockFat (void)
{
  ctr_host_unlock (&FatLock);
}

void
ctr_host_init (void)
{
  ctr_host_clock_init ();
  ctr_fat_set_host (LockFat, UnlockFat, ctr_host_watchdog_counter, ctr_host_clock_sample);
}

void
ctr_host_file_events_init (void)
{
  pthread_condattr_t Attributes;
  if (pthread_condattr_init (&Attributes) != 0 ||
      pthread_condattr_setclock (&Attributes, CLOCK_MONOTONIC) != 0 ||
      pthread_cond_init (&FileChange, &Attributes) != 0) {
    CtrTcgHalt ();
  }
  pthread_condattr_destroy (&Attributes);
}

void
ctr_host_write_console (const char *Data, size_t Size)
{
  ctr_host_lock (&ConsoleLock);
  if (!GuestDisplay) {
    ctrboot_diag_write (Data, Size);
  }
  ctr_host_unlock (&ConsoleLock);
}

void
ctr_host_boot_progress (const char *Text)
{
  ctr_boot_profile_progress (Text);
  ctr_host_lock (&ConsoleLock);
  if (!GuestDisplay) {
    ctrboot_diag_progress (Text);
  }
  ctr_host_unlock (&ConsoleLock);
}

void
ctr_host_claim_display (void)
{
  ctr_host_lock (&ConsoleLock);
  GuestDisplay = true;
  ctr_host_unlock (&ConsoleLock);
}

static struct Handle *
GetHandle (int Fd)
{
  if (Fd < 0 || (unsigned)Fd >= CTR_HOST_MAX_FDS ||
      Descriptors[Fd].Handle == NULL) {
    errno = EBADF;
    return NULL;
  }
  return Descriptors[Fd].Handle;
}

static void
AttachHandle (int Fd, struct Handle *Handle, int Flags)
{
  Handle->References++;
  Descriptors[Fd].Handle = Handle;
  Descriptors[Fd].Flags = Flags;
}

static struct Handle *
NewHandle (int Fd, enum HandleKind Kind, int StatusFlags, int DescriptorFlags)
{
  for (unsigned Index = 0; Index < CTR_HOST_MAX_FDS; Index++) {
    struct Handle *Handle = &Handles[Index];
    if (Handle->References == 0) {
      *Handle = (struct Handle) { .Kind = Kind, .StatusFlags = StatusFlags };
      AttachHandle (Fd, Handle, DescriptorFlags);
      return Handle;
    }
  }
  CtrTcgHalt ();
}

static int
FatResult (enum CtrFatStatus Status)
{
  switch (Status) {
    case CTR_FAT_OK: return 0;
    case CTR_FAT_NOT_FOUND: errno = ENOENT; break;
    case CTR_FAT_TOO_LARGE: errno = EFBIG; break;
    case CTR_FAT_NO_SPACE: errno = ENOSPC; break;
    case CTR_FAT_EXISTS: errno = EEXIST; break;
    case CTR_FAT_READ_ONLY: errno = EROFS; break;
    case CTR_FAT_UNSUPPORTED: errno = ENOTSUP; break;
    case CTR_FAT_IO:
    case CTR_FAT_FORMAT: errno = EIO; break;
  }
  return -1;
}

static int
OpenFat (const char *Path, struct CtrFatFile *File)
{
  if (FatResult (ctr_fat_mount ()) < 0) {
    return -1;
  }
  return FatResult (ctr_fat_open (Path, File));
}

static int
OpenLocked (const char *Path, int Flags, int Mode)
{
  (void)Mode;
  if ((Flags & (O_ACCMODE | O_CREAT | O_TRUNC | O_APPEND)) != O_RDONLY) {
    errno = EROFS;
    return -1;
  }

  for (unsigned Fd = 0; Fd < CTR_HOST_MAX_FDS; Fd++) {
    if (Descriptors[Fd].Handle == NULL) {
      struct CtrFatFile File;
      if (OpenFat (Path, &File) < 0) {
        return -1;
      }
      int DescriptorFlags = 0;
#ifdef O_CLOEXEC
      DescriptorFlags = (Flags & O_CLOEXEC) != 0 ? FD_CLOEXEC : 0;
#endif
      struct Handle *Handle = NewHandle (Fd, SdFile, O_RDONLY | (Flags & O_NONBLOCK),
                                         DescriptorFlags);
      Handle->File = File;
      return Fd;
    }
  }
  errno = EMFILE;
  return -1;
}

static int
CloseLocked (int Fd)
{
  struct Handle *Handle = GetHandle (Fd);
  if (Handle == NULL) {
    return -1;
  }
  if (--Handle->References == 0) {
    if (Handle->Kind == PipeReader) {
      Handle->Pipe->ReaderOpen = false;
    } else if (Handle->Kind == PipeWriter) {
      Handle->Pipe->WriterOpen = false;
    }
  }
  Descriptors[Fd].Handle = NULL;
  Descriptors[Fd].Generation++;
  pthread_cond_broadcast (&FileChange);
  return 0;
}

static ssize_t
ReadFat (struct Handle *Handle, uint32_t Offset, void *Buffer, size_t Size)
{
  size_t Read;
  if (Size > MAX_IO_SIZE) {
    Size = MAX_IO_SIZE;
  }
  int Result = FatResult (ctr_fat_pread (&Handle->File, Offset, Buffer, Size, &Read));
  if (Result < 0 && Read == 0) {
    return -1;
  }
  return Read;
}

static int
PipeLocked (int Fds[2])
{
  int Free[2];
  unsigned Found = 0;
  for (unsigned Fd = 0; Fd < CTR_HOST_MAX_FDS && Found != 2; Fd++) {
    if (Descriptors[Fd].Handle == NULL) {
      Free[Found++] = Fd;
    }
  }
  if (Found != 2) {
    errno = EMFILE;
    return -1;
  }

  for (unsigned Index = 0; Index < sizeof (Pipes) / sizeof (Pipes[0]); Index++) {
    struct Pipe *Pipe = &Pipes[Index];
    if (!Pipe->ReaderOpen && !Pipe->WriterOpen) {
      Pipe->ReaderOpen = true;
      Pipe->WriterOpen = true;
      Pipe->Head = 0;
      Pipe->Size = 0;

      struct Handle *Reader = NewHandle (Free[0], PipeReader, O_RDONLY, 0);
      Reader->Pipe = Pipe;

      struct Handle *Writer = NewHandle (Free[1], PipeWriter, O_WRONLY, 0);
      Writer->Pipe = Pipe;

      Fds[0] = Free[0];
      Fds[1] = Free[1];
      return 0;
    }
  }

  errno = ENFILE;
  return -1;
}

static bool
WaitFd (int Fd, const struct Handle *Handle, unsigned Generation)
{
  if ((Handle->StatusFlags & O_NONBLOCK) != 0) {
    errno = EAGAIN;
    return false;
  }
  int Error = pthread_cond_wait (&FileChange, &HandleLock);
  if (Error != 0) {
    errno = Error;
    return false;
  }
  if (Descriptors[Fd].Generation != Generation) {
    errno = EBADF;
    return false;
  }
  return true;
}

static ssize_t
ReadPipe (int Fd, struct Handle *Handle, uint8_t *Output, size_t Size)
{
  if (Size == 0) {
    return 0;
  }
  struct Pipe *Pipe = Handle->Pipe;
  unsigned Generation = Descriptors[Fd].Generation;
  while (Pipe->Size == 0 && Pipe->WriterOpen) {
    if (!WaitFd (Fd, Handle, Generation)) {
      return -1;
    }
  }

  if (Size > Pipe->Size) {
    Size = Pipe->Size;
  }
  for (size_t Index = 0; Index < Size; Index++) {
    Output[Index] = Pipe->Buffer[(Pipe->Head + Index) % PIPE_CAPACITY];
  }
  Pipe->Head = (Pipe->Head + Size) % PIPE_CAPACITY;
  Pipe->Size -= Size;
  pthread_cond_broadcast (&FileChange);
  return Size;
}

static ssize_t
WritePipe (int Fd, struct Handle *Handle, const uint8_t *InputBytes, size_t Size)
{
  if (Size == 0) {
    return 0;
  }
  struct Pipe *Pipe = Handle->Pipe;
  unsigned Generation = Descriptors[Fd].Generation;
  size_t Written = 0;
  while (Written < Size) {
    if (!Pipe->ReaderOpen) {
      errno = EPIPE;
      break;
    }

    unsigned Space = PIPE_CAPACITY - Pipe->Size;
    if (Space == 0 || (Size <= PIPE_CAPACITY && Space < Size)) {
      if (!WaitFd (Fd, Handle, Generation)) {
        break;
      }
      continue;
    }

    unsigned Chunk = Space;
    if (Chunk > Size - Written) {
      Chunk = Size - Written;
    }
    for (unsigned Index = 0; Index < Chunk; Index++) {
      Pipe->Buffer[(Pipe->Head + Pipe->Size + Index) % PIPE_CAPACITY] = InputBytes[Written + Index];
    }
    Pipe->Size += Chunk;
    Written += Chunk;
    pthread_cond_broadcast (&FileChange);
    if ((Handle->StatusFlags & O_NONBLOCK) != 0) {
      break;
    }
  }
  return Written != 0 ? (ssize_t)Written : -1;
}

static ssize_t
ReadLocked (int Fd, void *Buffer, size_t Size)
{
  struct Handle *Handle = GetHandle (Fd);
  if (Handle == NULL) {
    return -1;
  }
  if (Handle->Kind == Input) {
    return 0;
  }
  if (Handle->Kind == PipeReader) {
    return ReadPipe (Fd, Handle, Buffer, Size);
  }
  if (Handle->Kind != SdFile) {
    errno = EBADF;
    return -1;
  }

  ssize_t Read = ReadFat (Handle, Handle->Offset, Buffer, Size);
  if (Read > 0) {
    Handle->Offset += Read;
  }
  return Read;
}

static ssize_t
PreadLocked (int Fd, void *Buffer, size_t Size, off_t Offset)
{
  struct Handle *Handle = GetHandle (Fd);
  if (Handle == NULL) {
    return -1;
  }
  if (Handle->Kind != SdFile) {
    errno = ESPIPE;
    return -1;
  }
  if (Offset < 0) {
    errno = EINVAL;
    return -1;
  }
  if ((uint64_t)Offset > UINT32_MAX) {
    return 0;
  }
  return ReadFat (Handle, Offset, Buffer, Size);
}

static off_t
SeekLocked (int Fd, off_t Offset, int Whence)
{
  struct Handle *Handle = GetHandle (Fd);
  if (Handle == NULL) {
    return -1;
  }
  if (Handle->Kind != SdFile) {
    errno = ESPIPE;
    return -1;
  }

  uint32_t Base;
  switch (Whence) {
    case SEEK_SET: Base = 0; break;
    case SEEK_CUR: Base = Handle->Offset; break;
    case SEEK_END: Base = Handle->File.Size; break;
    default: errno = EINVAL; return -1;
  }
  if (Offset < -(int64_t)Base) {
    errno = EINVAL;
    return -1;
  }
  if (Offset > (int64_t)UINT32_MAX - Base ||
      (sizeof (off_t) == 4 && Offset > (int64_t)INT32_MAX - Base)) {
    errno = EOVERFLOW;
    return -1;
  }
  Handle->Offset = (int64_t)Base + Offset;
  return Handle->Offset;
}

static int
StatFile (struct stat *Status, uint32_t Size)
{
  if (sizeof (off_t) == 4 && Size > INT32_MAX) {
    errno = EOVERFLOW;
    return -1;
  }
  *Status = (struct stat) {
    .st_mode = S_IFREG | S_IRUSR | S_IRGRP | S_IROTH,
    .st_nlink = 1,
    .st_size = Size,
    .st_blksize = 512,
    .st_blocks = ((uint64_t)Size + 511) / 512
  };
  return 0;
}

static int
FstatLocked (int Fd, struct stat *Status)
{
  struct Handle *Handle = GetHandle (Fd);
  if (Handle == NULL) {
    return -1;
  }
  if (Handle->Kind == SdFile) {
    return StatFile (Status, Handle->File.Size);
  }
  *Status = (struct stat) {
    .st_mode = ((Handle->Kind == PipeReader || Handle->Kind == PipeWriter) ? S_IFIFO : S_IFCHR) |
               S_IRUSR | S_IWUSR,
    .st_nlink = 1
  };
  return 0;
}

static int
StatLocked (const char *Path, struct stat *Status)
{
  struct CtrFatFile File;
  if (OpenFat (Path, &File) < 0) {
    return -1;
  }
  return StatFile (Status, File.Size);
}

static int
IsattyLocked (int Fd)
{
  struct Handle *Handle = GetHandle (Fd);
  if (Handle == NULL) {
    return 0;
  }
  if (Handle->Kind == Console || Handle->Kind == Input) {
    return 1;
  }
  errno = ENOTTY;
  return 0;
}

static ssize_t
WriteLocked (int Fd, const void *Buffer, size_t Size)
{
  struct Handle *Handle = GetHandle (Fd);
  if (Handle == NULL) {
    return -1;
  }
  if (Size > MAX_IO_SIZE) {
    Size = MAX_IO_SIZE;
  }
  if (Handle->Kind == PipeWriter) {
    return WritePipe (Fd, Handle, Buffer, Size);
  }
  if (Handle->Kind != Console) {
    errno = Handle->Kind == SdFile ? EROFS : EBADF;
    return -1;
  }
  ctr_host_write_console (Buffer, Size);
  return Size;
}

static int
DuplicateLocked (struct Handle *Handle, int Minimum, int Flags)
{
  if (Minimum < 0 || (unsigned)Minimum >= CTR_HOST_MAX_FDS) {
    errno = EINVAL;
    return -1;
  }
  for (unsigned Fd = Minimum; Fd < CTR_HOST_MAX_FDS; Fd++) {
    if (Descriptors[Fd].Handle == NULL) {
      AttachHandle (Fd, Handle, Flags);
      return Fd;
    }
  }
  errno = EMFILE;
  return -1;
}

static int
ControlLocked (int Fd, int Command, int Value)
{
  struct Handle *Handle = GetHandle (Fd);
  if (Handle == NULL) {
    return -1;
  }

  switch (Command) {
    case F_DUPFD:
      return DuplicateLocked (Handle, Value, 0);
    case F_DUPFD_CLOEXEC:
      return DuplicateLocked (Handle, Value, FD_CLOEXEC);
    case F_GETFD:
      return Descriptors[Fd].Flags;
    case F_GETFL:
      return Handle->StatusFlags;
    case F_SETFD:
      Descriptors[Fd].Flags = Value & FD_CLOEXEC;
      return 0;
    case F_SETFL:
      Handle->StatusFlags = (Handle->StatusFlags & O_ACCMODE) | (Value & O_NONBLOCK);
      return 0;
    default:
      errno = ENOSYS;
      return -1;
  }
}

int
fcntl (int Fd, int Command, ...)
{
  int Value = 0;
  if (Command == F_SETFD || Command == F_SETFL ||
      Command == F_DUPFD || Command == F_DUPFD_CLOEXEC) {
    va_list Arguments;
    va_start (Arguments, Command);
    Value = va_arg (Arguments, int);
    va_end (Arguments);
  }

  LockHandles ();
  int Result = ControlLocked (Fd, Command, Value);
  UnlockHandles ();
  return Result;
}

static short
PollHandle (const struct pollfd *Fd)
{
  if (Fd->fd < 0) {
    return 0;
  }
  if ((unsigned)Fd->fd >= CTR_HOST_MAX_FDS) {
    return POLLNVAL;
  }

  const struct Handle *Handle = Descriptors[Fd->fd].Handle;
  if (Handle == NULL) {
    return POLLNVAL;
  }
  switch (Handle->Kind) {
    case Input:
    case SdFile:
      return Fd->events & POLLIN;
    case Console:
      return Fd->events & POLLOUT;
    case PipeReader:
      return (Handle->Pipe->Size != 0 ? Fd->events & POLLIN : 0) |
             (Handle->Pipe->WriterOpen ? 0 : POLLHUP);
    case PipeWriter:
      if (!Handle->Pipe->ReaderOpen) {
        return POLLERR;
      }
      return Handle->Pipe->Size < PIPE_CAPACITY ? Fd->events & POLLOUT : 0;
  }
  return POLLNVAL;
}

int
poll (struct pollfd *Fds, nfds_t Count, int Timeout)
{
  if (Count > INT_MAX) {
    errno = EINVAL;
    return -1;
  }

  struct timespec Deadline = { 0 };
  if (Timeout > 0) {
    uint64_t Now = ctr_host_monotonic_ns ();
    uint64_t Duration = (uint64_t)Timeout * 1000000U;
    uint64_t End = Duration > UINT64_MAX - Now ? UINT64_MAX : Now + Duration;
    Deadline.tv_sec = End / 1000000000U;
    Deadline.tv_nsec = End % 1000000000U;
  }

  LockHandles ();
  int Result;
  for (;;) {
    int Ready = 0;
    for (nfds_t Index = 0; Index < Count; Index++) {
      Fds[Index].revents = PollHandle (&Fds[Index]);
      Ready += Fds[Index].revents != 0;
    }
    if (Ready != 0 || Timeout == 0) {
      Result = Ready;
      break;
    }

    int Error = Timeout < 0 ? pthread_cond_wait (&FileChange, &HandleLock) :
                             pthread_cond_timedwait (&FileChange, &HandleLock, &Deadline);
    if (Error == ETIMEDOUT) {
      Timeout = 0;
    } else if (Error != 0) {
      errno = Error;
      Result = -1;
      break;
    }
  }
  UnlockHandles ();
  return Result;
}

int
_open (const char *Path, int Flags, int Mode)
{
  LockHandles ();
  int Result = OpenLocked (Path, Flags, Mode);
  UnlockHandles ();
  return Result;
}

int
_close (int Fd)
{
  LockHandles ();
  int Result = CloseLocked (Fd);
  UnlockHandles ();
  return Result;
}

int
pipe (int Fds[2])
{
  LockHandles ();
  int Result = PipeLocked (Fds);
  UnlockHandles ();
  return Result;
}

ssize_t
_read (int Fd, void *Buffer, size_t Size)
{
  LockHandles ();
  ssize_t Result = ReadLocked (Fd, Buffer, Size);
  UnlockHandles ();
  return Result;
}

ssize_t
pread (int Fd, void *Buffer, size_t Size, off_t Offset)
{
  LockHandles ();
  ssize_t Result = PreadLocked (Fd, Buffer, Size, Offset);
  UnlockHandles ();
  return Result;
}

off_t
_lseek (int Fd, off_t Offset, int Whence)
{
  LockHandles ();
  off_t Result = SeekLocked (Fd, Offset, Whence);
  UnlockHandles ();
  return Result;
}

int
_fstat (int Fd, struct stat *Status)
{
  LockHandles ();
  int Result = FstatLocked (Fd, Status);
  UnlockHandles ();
  return Result;
}

int
_stat (const char *Path, struct stat *Status)
{
  LockHandles ();
  int Result = StatLocked (Path, Status);
  UnlockHandles ();
  return Result;
}

int
ftruncate (int Fd, off_t Length)
{
  LockHandles ();
  struct Handle *Handle = GetHandle (Fd);
  if (Handle != NULL) {
    errno = Length < 0 || Handle->Kind != SdFile ? EINVAL : EROFS;
  }
  UnlockHandles ();
  return -1;
}

int
dup (int Fd)
{
  LockHandles ();
  int Result = ControlLocked (Fd, F_DUPFD, 0);
  UnlockHandles ();
  return Result;
}

int
dup2 (int OldFd, int NewFd)
{
  if (NewFd < 0 || (unsigned)NewFd >= CTR_HOST_MAX_FDS) {
    errno = EBADF;
    return -1;
  }
  LockHandles ();
  int Result = -1;
  struct Handle *Handle = GetHandle (OldFd);
  if (Handle != NULL) {
    if (OldFd != NewFd) {
      if (Descriptors[NewFd].Handle != NULL) {
        CloseLocked (NewFd);
      }
      AttachHandle (NewFd, Handle, 0);
    }
    Result = NewFd;
  }
  UnlockHandles ();
  return Result;
}

int
_link (const char *From, const char *To)
{
  (void)From;
  (void)To;
  errno = EROFS;
  return -1;
}

int
_unlink (const char *Path)
{
  (void)Path;
  errno = EROFS;
  return -1;
}

int
_isatty (int Fd)
{
  LockHandles ();
  int Result = IsattyLocked (Fd);
  UnlockHandles ();
  return Result;
}

ssize_t
_write (int Fd, const void *Buffer, size_t Size)
{
  LockHandles ();
  ssize_t Result = WriteLocked (Fd, Buffer, Size);
  UnlockHandles ();
  return Result;
}
