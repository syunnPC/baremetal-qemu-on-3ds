/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "SdFat.h"

struct CtrHostDirectory {
  struct CtrFatDirectory Cursor;
  struct dirent Entry;
};

DIR *
opendir (const char *Path)
{
  DIR *Directory = malloc (sizeof (*Directory));
  if (Directory == NULL) {
    return NULL;
  }

  enum CtrFatStatus Status = ctr_fat_opendir (Path, &Directory->Cursor);
  if (Status != CTR_FAT_OK) {
    free (Directory);
    errno = Status == CTR_FAT_NOT_FOUND ? ENOENT : EIO;
    return NULL;
  }
  return Directory;
}

struct dirent *
readdir (DIR *Directory)
{
  struct CtrFatDirEntry Entry;
  enum CtrFatStatus Status = ctr_fat_readdir (&Directory->Cursor, &Entry);

  if (Status != CTR_FAT_OK) {
    if (Status != CTR_FAT_NOT_FOUND) {
      errno = EIO;
    }
    return NULL;
  }
  Directory->Entry.d_ino = Entry.Cluster;
  Directory->Entry.d_type = Entry.IsDirectory ? DT_DIR : DT_REG;
  strcpy (Directory->Entry.d_name, Entry.Name);
  return &Directory->Entry;
}

void
rewinddir (DIR *Directory)
{
  ctr_fat_rewinddir (&Directory->Cursor);
}

int
closedir (DIR *Directory)
{
  free (Directory);
  return 0;
}

int
lstat (const char *Path, struct stat *Stat)
{
  return stat (Path, Stat);
}

static int
CheckPath (const char *Path, bool DirectoryOnly)
{
  struct stat Status;
  if (stat (Path, &Status) == 0) {
    if (DirectoryOnly) {
      errno = ENOTDIR;
      return -1;
    }
    return 0;
  }

  struct CtrFatDirectory Directory;
  enum CtrFatStatus Result = ctr_fat_opendir (Path, &Directory);
  if (Result == CTR_FAT_OK) {
    return 0;
  }
  errno = Result == CTR_FAT_NOT_FOUND ? ENOENT : EIO;
  return -1;
}

char *
realpath (const char *Path, char *Resolved)
{
  char Canonical[PATH_MAX] = "/";
  size_t Length = 1;
  if (*Path == '\0') {
    errno = ENOENT;
    return NULL;
  }

  while (*Path != '\0') {
    Path += strspn (Path, "/");
    size_t Component = strcspn (Path, "/");
    if (Component == 0) {
      break;
    }
    if (Component == 2 && Path[0] == '.' && Path[1] == '.') {
      while (Length > 1 && Canonical[Length - 1] != '/') {
        Length--;
      }
      if (Length > 1) {
        Length--;
      }
    } else if (!(Component == 1 && Path[0] == '.')) {
      size_t Separator = Length > 1;
      if (Component > 255 || Component >= sizeof (Canonical) - Length - Separator) {
        errno = ENAMETOOLONG;
        return NULL;
      }
      if (Separator) {
        Canonical[Length++] = '/';
      }
      memcpy (&Canonical[Length], Path, Component);
      Length += Component;
    }
    Canonical[Length] = '\0';
    Path += Component;
    if (CheckPath (Canonical, *Path == '/') < 0) {
      return NULL;
    }
  }

  if (Resolved == NULL) {
    return strdup (Canonical);
  }
  return memcpy (Resolved, Canonical, Length + 1);
}

char *
getcwd (char *Buffer, size_t Size)
{
  if (Buffer == NULL) {
    return strdup ("/");
  }
  if (Size < 2) {
    errno = Size == 0 ? EINVAL : ERANGE;
    return NULL;
  }
  return memcpy (Buffer, "/", 2);
}

int
chdir (const char *Path)
{
  char Canonical[PATH_MAX];
  if (realpath (Path, Canonical) == NULL) {
    return -1;
  }
  if (strcmp (Canonical, "/") == 0) {
    return 0;
  }
  if (CheckPath (Canonical, true) == 0) {
    errno = ENOTSUP;
  }
  return -1;
}
