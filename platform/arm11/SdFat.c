/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <CtrArm11Clock.h>
#include <CtrSdMailbox.h>

#include <stdbool.h>
#include <stdint.h>

#include "SdFat.h"

#define SECTOR_SIZE       CTR_SD_SECTOR_SIZE
#define DIRECTORY_ENTRY   32U
#define DIR_SECTOR_LIMIT 4096U
#define FAT_END           0x0ffffff8U
#define FAT_RESERVED      0x0ffffff0U

#define SD_TIMEOUT_TICKS  (2U * CtrWatchdogHz)
#define SD_STALLED_POLLS  (1U << 21)

#ifndef CTR_SD_FAT_TEST
static volatile CTR_SD_MAILBOX *const Mailbox =
  (volatile CTR_SD_MAILBOX *)CTR_SD_MAILBOX_ADDRESS;
#endif

static struct {
  uint32_t LastLba;
  uint32_t Generation;
  uint32_t Mount;
  uint32_t FatStart;
#ifdef CTR_SD_WRITE
  uint32_t FirstFat;
  uint32_t FatSectors;
  uint32_t FsInfo;
  uint32_t BackupFsInfo;
  unsigned FatCount;
  bool     Mirrored;
  uint32_t NextFree;
#endif
  uint32_t DataStart;
  uint32_t Root;
  uint32_t LastCluster;
  unsigned SectorsPerCluster;
  bool     Mounted;
  bool     FatCached;
  uint32_t CachedFatLba;
  uint8_t  CachedFatSector[SECTOR_SIZE];
} Volume;

static void (*LockVolume) (void);
static void (*UnlockVolume) (void);
static uint32_t (*ReadCounter) (void);
static void (*SampleClock) (void);

static void (*RequestObserver)(bool Write, uint32_t Ticks);

void
ctr_fat_watch_requests (void (*Observer)(bool Write, uint32_t Ticks))
{
  __atomic_store_n (&RequestObserver, Observer, __ATOMIC_RELAXED);
}

void
ctr_fat_set_host (void (*Lock)(void), void (*Unlock)(void),
                  uint32_t (*Counter)(void), void (*Sample)(void))
{
  LockVolume = Lock;
  UnlockVolume = Unlock;
  ReadCounter = Counter;
  SampleClock = Sample;
}

static void
Barrier (void)
{
#ifndef CTR_SD_FAT_TEST
  __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
#endif
}

static uint32_t
Counter (void)
{
  return ReadCounter != NULL ? ReadCounter () : CTR_WATCHDOG_COUNTER;
}

static bool
SubmitRequest (uint32_t Request, uint32_t Lba, const uint8_t *Input)
{
  if (Mailbox->Request != CTR_SD_IDLE) {
    return false;
  }

#ifdef CTR_SD_WRITE
  if (Input != NULL) {
    for (unsigned Index = 0; Index < SECTOR_SIZE; Index += 4) {
      Mailbox->Data[Index / 4] = (uint32_t)Input[Index] |
                                 (uint32_t)Input[Index + 1] << 8 |
                                 (uint32_t)Input[Index + 2] << 16 |
                                 (uint32_t)Input[Index + 3] << 24;
    }
    Mailbox->WriteGeneration = Volume.Generation;
  }
#else
  (void)Input;
#endif

  /* Synchronous FAT I/O can occupy the boot core across a watchdog wrap. */
  if (SampleClock != NULL) {
    SampleClock ();
  }

  Mailbox->Lba = Lba;
  Barrier ();
  Mailbox->Request = Request;
  Barrier ();

  uint32_t Start = Counter ();
  uint32_t Previous = Start;
  void (*Observer)(bool, uint32_t) = __atomic_load_n (&RequestObserver, __ATOMIC_RELAXED);
  unsigned Stalled = 0;
  while (Mailbox->Request != CTR_SD_IDLE) {
    uint32_t Current = Counter ();
    Stalled = Current == Previous ? Stalled + 1 : 0;
    Previous = Current;
    if (Start - Current >= SD_TIMEOUT_TICKS || Stalled >= SD_STALLED_POLLS) {
      if (Mailbox->Request == CTR_SD_IDLE) {
        break;
      }
      if (Observer != NULL && Request != CTR_SD_PROBE) {
        Observer (Request != CTR_SD_READ, Start - Current);
      }
      return false;
    }
  }

  Barrier ();
  if (Observer != NULL && Request != CTR_SD_PROBE) {
    Observer (Request != CTR_SD_READ, Start - Counter ());
  }
  return Mailbox->Result == CTR_SD_OK;
}

static bool
Submit (uint32_t Request, uint32_t Lba)
{
  return SubmitRequest (Request, Lba, NULL);
}

static bool
ReadSector (uint32_t Lba, uint8_t Sector[SECTOR_SIZE])
{
  if (Lba > Volume.LastLba || !Submit (CTR_SD_READ, Lba) ||
      Mailbox->Generation != Volume.Generation) {
    return false;
  }

  for (unsigned Index = 0; Index < SECTOR_SIZE; Index += 4) {
    uint32_t Word = Mailbox->Data[Index / 4];
    Sector[Index] = Word;
    Sector[Index + 1] = Word >> 8;
    Sector[Index + 2] = Word >> 16;
    Sector[Index + 3] = Word >> 24;
  }
  return true;
}

static uint32_t
Le16 (const uint8_t *Bytes)
{
  return (uint32_t)Bytes[0] | (uint32_t)Bytes[1] << 8;
}

static uint32_t
Le32 (const uint8_t *Bytes)
{
  return Le16 (Bytes) | Le16 (Bytes + 2) << 16;
}

static bool
ValidCluster (uint32_t Cluster)
{
  return Cluster >= 2 && Cluster <= Volume.LastCluster;
}

static bool
Fat32Bpb (const uint8_t Sector[SECTOR_SIZE])
{
  return (Sector[0] == 0xeb || Sector[0] == 0xe9) &&
         Le16 (Sector + 11) == SECTOR_SIZE && Le16 (Sector + 17) == 0 &&
         Le16 (Sector + 19) == 0 && Le16 (Sector + 22) == 0 &&
         Le16 (Sector + 42) == 0 && Le16 (Sector + 510) == 0xaa55;
}

static enum CtrFatStatus
Mount (void)
{
  uint8_t Sector[SECTOR_SIZE];
  uint32_t Start = 0;
  uint64_t Extent;

  Volume.Mount++;
  Volume.Mounted = false;
  Volume.FatCached = false;
  if (!Submit (CTR_SD_PROBE, 0)) {
    return CTR_FAT_IO;
  }

  Volume.LastLba = Mailbox->LastLba;
  Volume.Generation = Mailbox->Generation;
  Extent = (uint64_t)Volume.LastLba + 1;

  if (!ReadSector (0, Sector)) {
    return CTR_FAT_IO;
  }

  if (!Fat32Bpb (Sector)) {
    if (Le16 (Sector + 510) != 0xaa55) {
      return CTR_FAT_FORMAT;
    }
    for (unsigned Index = 0; Index < 4; Index++) {
      const uint8_t *Partition = Sector + 446 + 16 * Index;
      if (Partition[4] == 0x0b || Partition[4] == 0x0c || Partition[4] == 0x1b ||
          Partition[4] == 0x1c) {
        Start = Le32 (Partition + 8);
        Extent = Le32 (Partition + 12);
        break;
      }
    }
    if (Start == 0 || Extent == 0 || Start + Extent > (uint64_t)Volume.LastLba + 1) {
      return CTR_FAT_FORMAT;
    }
    if (!ReadSector (Start, Sector)) {
      return CTR_FAT_IO;
    }
    if (!Fat32Bpb (Sector)) {
      return CTR_FAT_FORMAT;
    }
  }

  unsigned SectorsPerCluster = Sector[13];
  unsigned Reserved = Le16 (Sector + 14);
  unsigned FatCount = Sector[16];
  unsigned Flags = Le16 (Sector + 40);
  unsigned ActiveFat = (Flags & 0x80U) != 0 ? Flags & 0x0fU : 0;
  uint32_t Sectors = Le32 (Sector + 32);
  uint32_t FatSectors = Le32 (Sector + 36);
  uint64_t DataOffset = Reserved + (uint64_t)FatCount * FatSectors;

  if (SectorsPerCluster == 0 || SectorsPerCluster > 128 ||
      (SectorsPerCluster & (SectorsPerCluster - 1)) != 0 ||
      Reserved == 0 || ActiveFat >= FatCount || FatSectors == 0 ||
      Sectors > Extent || DataOffset >= Sectors) {
    return CTR_FAT_FORMAT;
  }

  uint32_t ClusterCount = (Sectors - (uint32_t)DataOffset) / SectorsPerCluster;
  if (ClusterCount < 65525 || ClusterCount >= FAT_RESERVED - 1 ||
      ClusterCount + 2 > (uint64_t)FatSectors * (SECTOR_SIZE / 4)) {
    return CTR_FAT_FORMAT;
  }

#ifdef CTR_SD_WRITE
  unsigned FsInfo = Le16 (Sector + 48);
  unsigned Backup = Le16 (Sector + 50);
  Volume.FirstFat = Start + Reserved;
  Volume.FatCount = FatCount;
  Volume.FatSectors = FatSectors;
  Volume.Mirrored = (Flags & 0x80U) == 0;
  Volume.NextFree = 2;
  Volume.FsInfo = FsInfo != 0 && FsInfo < Reserved ? Start + FsInfo : 0;
  Volume.BackupFsInfo = Volume.FsInfo != 0 && Backup != 0 &&
                        Backup + FsInfo < Reserved ? Start + Backup + FsInfo : 0;
#endif
  Volume.SectorsPerCluster = SectorsPerCluster;
  Volume.FatStart = Start + Reserved + ActiveFat * FatSectors;
  Volume.DataStart = Start + (uint32_t)DataOffset;
  Volume.Root = Le32 (Sector + 44);
  Volume.LastCluster = ClusterCount + 1;
  Volume.Mounted = ValidCluster (Volume.Root);
  return Volume.Mounted ? CTR_FAT_OK : CTR_FAT_FORMAT;
}

static uint32_t
ClusterSector (uint32_t Cluster)
{
  return Volume.DataStart + (Cluster - 2) * Volume.SectorsPerCluster;
}

static enum CtrFatStatus
ReadFatEntry (uint32_t Cluster, uint32_t *Entry)
{
  uint32_t Offset = Cluster * 4;
  uint32_t Lba = Volume.FatStart + Offset / SECTOR_SIZE;
  if (!Volume.FatCached || Volume.CachedFatLba != Lba) {
    if (!ReadSector (Lba, Volume.CachedFatSector)) {
      return CTR_FAT_IO;
    }
    Volume.FatCached = true;
    Volume.CachedFatLba = Lba;
  }

  *Entry = Le32 (Volume.CachedFatSector + Offset % SECTOR_SIZE) & 0x0fffffff;
  return CTR_FAT_OK;
}

static enum CtrFatStatus
NextCluster (uint32_t *Cluster)
{
  enum CtrFatStatus Status = ReadFatEntry (*Cluster, Cluster);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  return (*Cluster >= FAT_END || ValidCluster (*Cluster)) ? CTR_FAT_OK : CTR_FAT_FORMAT;
}

static uint8_t
UpperAscii (uint8_t Character)
{
  return Character >= 'a' && Character <= 'z' ? Character - 'a' + 'A' : Character;
}

static bool
ShortName (const char *Component, size_t Length, uint8_t Name[11])
{
  for (unsigned Index = 0; Index < 11; Index++) {
    Name[Index] = ' ';
  }
  if ((Length == 1 || Length == 2) && Component[0] == '.' &&
      (Length == 1 || Component[1] == '.')) {
    Name[0] = '.';
    if (Length == 2) {
      Name[1] = '.';
    }
    return true;
  }
  unsigned Character = 0;
  bool Extension = false;
  for (size_t Index = 0; Index < Length; Index++) {
    if (Component[Index] == '.' && !Extension && Character != 0) {
      Extension = true;
      Character = 8;
      continue;
    }
    if (Component[Index] == '.' || Component[Index] == ' ' ||
        Character >= (Extension ? 11U : 8U)) {
      return false;
    }
    Name[Character++] = UpperAscii (Component[Index]);
  }
  return Character != 0 && (!Extension || Character != 8);
}

static bool
MatchShortName (const uint8_t *Entry, const uint8_t Name[11])
{
  for (unsigned Index = 0; Index < 11; Index++) {
    if (Entry[Index] != Name[Index]) {
      return false;
    }
  }
  return true;
}

struct LongNameMatch {
  unsigned Next;
  uint8_t  Checksum;
  bool     Complete;
};

static void
MatchLongNamePart (const uint8_t *Entry, const char *Component, size_t Length,
                   struct LongNameMatch *Match)
{
  static const uint8_t Offsets[] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
  unsigned Ordinal = Entry[0] & 0x1fU;
  bool Last = (Entry[0] & 0x40U) != 0;

  if (Last) {
    Match->Next = (Length + 12) / 13;
    Match->Checksum = Entry[13];
  }
  Match->Complete = false;
  if (Ordinal == 0 || Entry[0] != (Ordinal | (Last ? 0x40U : 0)) ||
      Entry[12] != 0 || Le16 (Entry + 26) != 0 ||
      Ordinal != Match->Next || Entry[13] != Match->Checksum) {
    Match->Next = 0;
    return;
  }

  size_t Position = (Ordinal - 1) * 13;
  for (unsigned Index = 0; Index < sizeof (Offsets); Index++, Position++) {
    uint32_t Character = Le16 (Entry + Offsets[Index]);
    uint32_t Expected = Position < Length ? UpperAscii (Component[Position]) :
                        Position == Length ? 0 : 0xffff;
    if (Character < 0x80) {
      Character = UpperAscii (Character);
    }
    if (Character != Expected) {
      Match->Next = 0;
      return;
    }
  }

  Match->Complete = --Match->Next == 0;
}

static uint8_t
ShortNameChecksum (const uint8_t *Entry)
{
  uint8_t Sum = 0;
  for (unsigned Index = 0; Index < 11; Index++) {
    Sum = ((Sum >> 1) | (Sum << 7)) + Entry[Index];
  }
  return Sum;
}

struct EntryLocation {
  uint32_t Lba;
  unsigned Offset;
};

static enum CtrFatStatus
FindEntry (uint32_t Cluster, const char *Component, size_t Length, bool Directory,
           uint32_t *First, uint32_t *Size, struct EntryLocation *Location)
{
  uint8_t Sector[SECTOR_SIZE];
  uint8_t Name[11];
  bool HasShortName = ShortName (Component, Length, Name);
  struct LongNameMatch Long = { 0 };
  unsigned SectorsRead = 0;

  if (!ValidCluster (Cluster)) {
    return CTR_FAT_FORMAT;
  }
  while (Cluster < FAT_END) {
    uint32_t Lba = ClusterSector (Cluster);
    for (unsigned Index = 0; Index < Volume.SectorsPerCluster; Index++) {
      if (SectorsRead++ == DIR_SECTOR_LIMIT) {
        return CTR_FAT_FORMAT;
      }
      if (!ReadSector (Lba + Index, Sector)) {
        return CTR_FAT_IO;
      }
      for (unsigned Offset = 0; Offset < SECTOR_SIZE; Offset += DIRECTORY_ENTRY) {
        const uint8_t *Entry = Sector + Offset;
        uint8_t Attributes = Entry[11];
        if (Entry[0] == 0) {
          return CTR_FAT_NOT_FOUND;
        }
        if (Entry[0] != 0xe5 && Attributes == 0x0f) {
          MatchLongNamePart (Entry, Component, Length, &Long);
          continue;
        }
        if (Entry[0] != 0xe5 && (Attributes & 0x18) == (Directory ? 0x10 : 0) &&
            ((HasShortName && MatchShortName (Entry, Name)) ||
             (Long.Complete && Long.Checksum == ShortNameChecksum (Entry)))) {
          *First = Le16 (Entry + 20) << 16 | Le16 (Entry + 26);
          *Size = Le32 (Entry + 28);
          if (Location != NULL) {
            *Location = (struct EntryLocation){ Lba + Index, Offset };
          }
          return CTR_FAT_OK;
        }
        Long = (struct LongNameMatch){ 0 };
      }
    }

    enum CtrFatStatus Status = NextCluster (&Cluster);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
  }
  return CTR_FAT_NOT_FOUND;
}

static enum CtrFatStatus
FindFile (const char *Path, uint32_t *Cluster, uint32_t *Size,
          struct EntryLocation *Location)
{
  *Cluster = Volume.Root;
  const char *Component = Path + (*Path == '/');
  for (;;) {
    size_t Length = 0;
    while (Component[Length] != '/' && Component[Length] != '\0') {
      Length++;
    }
    if (Length == 0 || Length > 255) {
      return CTR_FAT_FORMAT;
    }

    bool Directory = Component[Length] == '/';
    enum CtrFatStatus Status = FindEntry (*Cluster, Component, Length, Directory,
                                          Cluster, Size, Directory ? NULL : Location);
    if (Status != CTR_FAT_OK || !Directory) {
      return Status;
    }
    Component += Length + 1;
  }
}

static enum CtrFatStatus
FindDirectory (const char *Path, uint32_t *Cluster)
{
  *Cluster = Volume.Root;
  const char *Component = Path;
  while (*Component == '/') {
    Component++;
  }
  while (*Component != '\0') {
    size_t Length = 0;
    while (Component[Length] != '/' && Component[Length] != '\0') {
      Length++;
    }
    if (Length > 255) {
      return CTR_FAT_FORMAT;
    }
    if (!(Length == 1 && Component[0] == '.') &&
        !(*Cluster == Volume.Root && Length == 2 &&
          Component[0] == '.' && Component[1] == '.')) {
      uint32_t Size;
      enum CtrFatStatus Status = FindEntry (*Cluster, Component, Length, true,
                                            Cluster, &Size, NULL);
      if (Status != CTR_FAT_OK) {
        return Status;
      }
      if (*Cluster == 0 && Length == 2 && Component[0] == '.' && Component[1] == '.') {
        *Cluster = Volume.Root;
      }
    }
    Component += Length;
    while (*Component == '/') {
      Component++;
    }
  }
  return ValidCluster (*Cluster) ? CTR_FAT_OK : CTR_FAT_FORMAT;
}

enum CtrFatStatus
ctr_fat_opendir (const char *Path, struct CtrFatDirectory *Directory)
{
  uint32_t Cluster;
  enum CtrFatStatus Status;

  if (LockVolume != NULL) {
    LockVolume ();
  }
  Status = !Volume.Mounted ? CTR_FAT_IO :
           *Path == '\0' ? CTR_FAT_NOT_FOUND : FindDirectory (Path, &Cluster);
  if (Status == CTR_FAT_OK) {
    *Directory = (struct CtrFatDirectory) {
      .First = Cluster, .Cluster = Cluster, .Mount = Volume.Mount
    };
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

void
ctr_fat_rewinddir (struct CtrFatDirectory *Directory)
{
  uint32_t First = Directory->First;
  uint32_t Mount = Directory->Mount;

  *Directory = (struct CtrFatDirectory) {
    .First = First, .Cluster = First, .Mount = Mount
  };
}

static void
DecodeShortName (const uint8_t *Entry, char Name[256])
{
  size_t Length = 0;

  for (unsigned Index = 0; Index < 8 && Entry[Index] != ' '; Index++) {
    char Byte = (Index == 0 && Entry[0] == 5) ? 0xe5 : Entry[Index];
    Name[Length++] = (Entry[12] & 0x08) && Byte >= 'A' && Byte <= 'Z' ?
                     Byte + 'a' - 'A' : Byte;
  }
  if (Entry[8] != ' ') {
    Name[Length++] = '.';
    for (unsigned Index = 8; Index < 11 && Entry[Index] != ' '; Index++) {
      char Byte = Entry[Index];
      Name[Length++] = (Entry[12] & 0x10) && Byte >= 'A' && Byte <= 'Z' ?
                       Byte + 'a' - 'A' : Byte;
    }
  }
  Name[Length] = '\0';
}

static void
DecodeLongNamePart (const uint8_t *Entry, char Name[256], struct LongNameMatch *Match)
{
  static const uint8_t Offsets[] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
  unsigned Ordinal = Entry[0] & 0x3f;
  bool Last = (Entry[0] & 0x40) != 0;

  if (Last) {
    Match->Next = Ordinal;
    Match->Checksum = Entry[13];
  }
  Match->Complete = false;
  if (Ordinal == 0 || Ordinal > 20 || Entry[0] != (Ordinal | (Last ? 0x40U : 0)) ||
      Entry[12] != 0 || Le16 (Entry + 26) != 0 ||
      Ordinal != Match->Next || Entry[13] != Match->Checksum) {
    Match->Next = 0;
    return;
  }
  if (Last) {
    size_t End = Ordinal * 13;
    Name[End < 255 ? End : 255] = '\0';
  }
  size_t Position = (Ordinal - 1) * 13;
  for (size_t Index = 0; Index < sizeof (Offsets); Index++, Position++) {
    uint32_t Character = Le16 (Entry + Offsets[Index]);

    if (Character == 0xffff) {
      Character = 0;
    }
    if (Character >= 0x80 || (Position >= 255 && Character != 0)) {
      Match->Next = 0;
      return;
    }
    if (Position < 255) {
      Name[Position] = Character;
    }
  }
  Match->Complete = --Match->Next == 0;
}

static enum CtrFatStatus
NextDirectoryEntry (struct CtrFatDirectory *Directory, struct CtrFatDirEntry *Result)
{
  struct LongNameMatch Long = { 0 };

  if (!Volume.Mounted || Directory->Mount != Volume.Mount) {
    return CTR_FAT_IO;
  }
  while (Directory->Cluster < FAT_END) {
    if (!ValidCluster (Directory->Cluster)) {
      return CTR_FAT_FORMAT;
    }
    if (Directory->Offset == SECTOR_SIZE) {
      Directory->Offset = 0;
      Directory->SectorCached = false;
      if (++Directory->Sector == Volume.SectorsPerCluster) {
        enum CtrFatStatus Status = NextCluster (&Directory->Cluster);
        if (Status != CTR_FAT_OK) {
          Directory->Cluster = FAT_END;
          return Status;
        }
        Directory->Sector = 0;
        continue;
      }
    }
    if (!Directory->SectorCached) {
      if (Directory->SectorsRead == DIR_SECTOR_LIMIT) {
        return CTR_FAT_FORMAT;
      }
      if (!ReadSector (ClusterSector (Directory->Cluster) + Directory->Sector,
                       Directory->Data)) {
        return CTR_FAT_IO;
      }
      Directory->SectorsRead++;
      Directory->SectorCached = true;
    }
    const uint8_t *Entry = Directory->Data + Directory->Offset;
    Directory->Offset += DIRECTORY_ENTRY;
    if (Entry[0] == 0) {
      Directory->Cluster = FAT_END;
      return CTR_FAT_NOT_FOUND;
    }
    if (Entry[0] != 0xe5 && Entry[11] == 0x0f) {
      DecodeLongNamePart (Entry, Result->Name, &Long);
    } else if (Entry[0] != 0xe5 && !(Entry[11] & 0x08)) {
      if (!Long.Complete || Long.Checksum != ShortNameChecksum (Entry)) {
        DecodeShortName (Entry, Result->Name);
      }
      Result->Cluster = Le16 (Entry + 20) << 16 | Le16 (Entry + 26);
      Result->IsDirectory = (Entry[11] & 0x10) != 0;
      return CTR_FAT_OK;
    } else {
      Long = (struct LongNameMatch) { 0 };
    }
  }
  return CTR_FAT_NOT_FOUND;
}

enum CtrFatStatus
ctr_fat_readdir (struct CtrFatDirectory *Directory, struct CtrFatDirEntry *Result)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = NextDirectoryEntry (Directory, Result);
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

static enum CtrFatStatus
Open (const char *Path, struct CtrFatFile *File, bool Writable)
{
  uint32_t Cluster;
  uint32_t Size;
  struct EntryLocation Location = { 0 };

  if (!Volume.Mounted) {
    return CTR_FAT_IO;
  }
  enum CtrFatStatus Status = FindFile (Path, &Cluster, &Size, &Location);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  if (Size != 0 && !ValidCluster (Cluster)) {
    return CTR_FAT_FORMAT;
  }
  *File = (struct CtrFatFile) {
    .Size = Size,
    .First = Cluster,
    .Cluster = Cluster,
    .Mount = Volume.Mount,
    .EntryLba = Location.Lba,
    .EntryOffset = Location.Offset,
    .Writable = Writable,
  };
  return CTR_FAT_OK;
}

static enum CtrFatStatus
SeekCluster (struct CtrFatFile *File, uint32_t Index)
{
  if (Index == File->ClusterIndex) {
    return CTR_FAT_OK;
  }

  struct CtrFatIndex *Anchors = File->Index;
  if (Anchors != NULL) {
    uint32_t Slot = Index >> Anchors->Shift;
    if (Slot >= Anchors->Count) {
      Slot = Anchors->Count - 1;
    }
    uint32_t AnchorIndex = Slot << Anchors->Shift;
    if (Index < File->ClusterIndex || AnchorIndex > File->ClusterIndex) {
      File->Cluster = Anchors->Clusters[Slot];
      File->ClusterIndex = AnchorIndex;
    }
  } else if (Index < File->ClusterIndex) {
    File->Cluster = File->First;
    File->ClusterIndex = 0;
  }
  while (File->ClusterIndex < Index) {
    uint32_t Cluster = File->Cluster;
    enum CtrFatStatus Status = NextCluster (&Cluster);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (!ValidCluster (Cluster)) {
      return CTR_FAT_FORMAT;
    }
    File->Cluster = Cluster;
    File->ClusterIndex++;
    if (Anchors != NULL && File->ClusterIndex == (Anchors->Count << Anchors->Shift)) {
      Anchors->Clusters[Anchors->Count++] = Cluster;
    }
  }
  return CTR_FAT_OK;
}

static enum CtrFatStatus
ReadAt (struct CtrFatFile *File, uint32_t Offset, void *Buffer,
               size_t Capacity, size_t *Read)
{
  uint8_t Sector[SECTOR_SIZE];
  uint8_t *Output = Buffer;

  *Read = 0;
  if (!Volume.Mounted || File->Mount != Volume.Mount) {
    return CTR_FAT_IO;
  }
  if (Offset >= File->Size || Capacity == 0) {
    return CTR_FAT_OK;
  }

  size_t Remaining = File->Size - Offset;
  if (Remaining > Capacity) {
    Remaining = Capacity;
  }

  uint32_t SectorIndex = Offset / SECTOR_SIZE;
  unsigned Skip = Offset % SECTOR_SIZE;
  while (Remaining != 0) {
    enum CtrFatStatus Status = SeekCluster (File, SectorIndex / Volume.SectorsPerCluster);
    if (Status != CTR_FAT_OK) {
      return Status;
    }

    uint32_t Lba = ClusterSector (File->Cluster) + SectorIndex % Volume.SectorsPerCluster;
    unsigned Count = SECTOR_SIZE - Skip;
    if (Count > Remaining) {
      Count = Remaining;
    }
    uint8_t *Target = Count == SECTOR_SIZE ? Output : Sector;
    if (!ReadSector (Lba, Target)) {
      return CTR_FAT_IO;
    }
    if (Target == Sector) {
      for (unsigned Byte = 0; Byte < Count; Byte++) {
        Output[Byte] = Sector[Skip + Byte];
      }
    }
    Output += Count;
    *Read += Count;
    Remaining -= Count;
    SectorIndex++;
    Skip = 0;
  }
  return CTR_FAT_OK;
}

static enum CtrFatStatus
ReadFile (const char *Path, void *Buffer, size_t Capacity, size_t *Size)
{
  struct CtrFatFile File;
  *Size = 0;
  enum CtrFatStatus Status = Open (Path, &File, false);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  if (File.Size > Capacity) {
    return CTR_FAT_TOO_LARGE;
  }
  if (File.Size == 0) {
    return CTR_FAT_OK;
  }

  size_t BytesRead;
  Status = ReadAt (&File, 0, Buffer, File.Size, &BytesRead);
  if (Status != CTR_FAT_OK) {
    return Status;
  }

  Status = NextCluster (&File.Cluster);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  if (File.Cluster < FAT_END) {
    return CTR_FAT_FORMAT;
  }
  *Size = BytesRead;
  return CTR_FAT_OK;
}

enum CtrFatStatus
ctr_fat_mount (void)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = Volume.Mounted ? CTR_FAT_OK : Mount ();
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

enum CtrFatStatus
ctr_fat_open (const char *Path, struct CtrFatFile *File)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = Open (Path, File, false);
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

static void
IndexFile (struct CtrFatFile *File, struct CtrFatIndex *Index)
{
  uint32_t LastIndex = ((File->Writable ? UINT32_MAX : File->Size) - 1) /
                       SECTOR_SIZE / Volume.SectorsPerCluster;
  unsigned Shift = 0;
  while ((LastIndex >> Shift) >= sizeof (Index->Clusters) / sizeof (Index->Clusters[0])) {
    Shift++;
  }
  Index->Shift = Shift;
  Index->Count = 1;
  Index->Clusters[0] = File->First;
  File->Index = Index;
}

#ifdef CTR_SD_WRITE
struct FileEntry;
static enum CtrFatStatus RefreshWritable (struct CtrFatFile *File,
                                          struct FileEntry *Location);
#endif
static void InvalidateChangedVolume (void);

bool
ctr_fat_enable_index (struct CtrFatFile *File, struct CtrFatIndex *Index)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  bool Ready = Volume.Mounted && File->Mount == Volume.Mount && File->Size != 0;
  if (Ready) {
    IndexFile (File, Index);
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Ready;
}

enum CtrFatStatus
ctr_fat_pread (struct CtrFatFile *File, uint32_t Offset, void *Buffer,
               size_t Capacity, size_t *Read)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = CTR_FAT_OK;
#ifdef CTR_SD_WRITE
  if (File->Writable) {
    *Read = 0;
    Status = RefreshWritable (File, NULL);
  }
#endif
  if (Status == CTR_FAT_OK) {
    Status = ReadAt (File, Offset, Buffer, Capacity, Read);
  }
  if (Status == CTR_FAT_IO && File->Writable) {
    InvalidateChangedVolume ();
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

static void
InvalidateChangedVolume (void)
{
  if (Mailbox->Request == CTR_SD_IDLE && Mailbox->Generation != Volume.Generation) {
    Volume.Mounted = false;
    Volume.FatCached = false;
  }
}

#ifdef CTR_SD_WRITE
#define FAT_ENTRIES (SECTOR_SIZE / 4)
#define GROW_PENDING 0x80U

struct FileEntry {
  uint32_t Lba;
  uint32_t EndNext;
  uint32_t RootTail;
  unsigned Offset;
  uint8_t Bytes[DIRECTORY_ENTRY];
};

static void
Store16 (uint8_t *Bytes, uint32_t Value)
{
  Bytes[0] = Value;
  Bytes[1] = Value >> 8;
}

static void
Store32 (uint8_t *Bytes, uint32_t Value)
{
  Store16 (Bytes, Value);
  Store16 (Bytes + 2, Value >> 16);
}

static bool
WriteSector (uint32_t Lba, const uint8_t Sector[SECTOR_SIZE])
{
  return Lba <= Volume.LastLba &&
         SubmitRequest (CTR_SD_WRITE, Lba, Sector) &&
         Mailbox->Generation == Volume.Generation;
}

static enum CtrFatStatus
FindSwapEntry (struct FileEntry *Location)
{
  static const uint8_t Short[] = "CTRBOOT SWP";
  static const char Name[] = "CTRBOOT.SWP";
  uint8_t Sector[SECTOR_SIZE];
  uint32_t Cluster = Volume.Root;
  unsigned Sectors = 0;
  struct LongNameMatch Long = { 0 };

  while (Cluster < FAT_END) {
    uint32_t Base = ClusterSector (Cluster);
    for (unsigned Index = 0; Index < Volume.SectorsPerCluster; Index++) {
      uint32_t Lba = Base + Index;
      if (Sectors++ == DIR_SECTOR_LIMIT) {
        return CTR_FAT_FORMAT;
      }
      if (!ReadSector (Lba, Sector)) {
        return CTR_FAT_IO;
      }
      for (unsigned Offset = 0; Offset < SECTOR_SIZE; Offset += DIRECTORY_ENTRY) {
        const uint8_t *Entry = Sector + Offset;
        if (Entry[0] == 0 || Entry[0] == 0xe5) {
          if (Location->Lba == 0) {
            Location->Lba = Lba;
            Location->Offset = Offset;
            if (Entry[0] == 0) {
              if (Offset + DIRECTORY_ENTRY < SECTOR_SIZE) {
                Location->EndNext = Lba;
              } else if (Index + 1 < Volume.SectorsPerCluster) {
                Location->EndNext = Lba + 1;
              } else {
                uint32_t Next = Cluster;
                enum CtrFatStatus Status = NextCluster (&Next);
                if (Status != CTR_FAT_OK) {
                  return Status;
                }
                if (Next < FAT_END) {
                  Location->EndNext = ClusterSector (Next);
                }
              }
            }
          }
          if (Entry[0] == 0) {
            return CTR_FAT_NOT_FOUND;
          }
        } else if (Entry[11] == 0x0f) {
          MatchLongNamePart (Entry, Name, sizeof (Name) - 1, &Long);
          continue;
        } else if (MatchShortName (Entry, Short) ||
                   (Long.Complete && Long.Checksum == ShortNameChecksum (Entry))) {
          Location->Lba = Lba;
          Location->EndNext = 0;
          Location->Offset = Offset;
          for (unsigned Byte = 0; Byte < DIRECTORY_ENTRY; Byte++) {
            Location->Bytes[Byte] = Entry[Byte];
          }
          return CTR_FAT_OK;
        }
        Long = (struct LongNameMatch){ 0 };
      }
    }

    Location->RootTail = Cluster;
    enum CtrFatStatus Status = NextCluster (&Cluster);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
  }
  if (Location->Lba == 0 && Sectors > DIR_SECTOR_LIMIT - Volume.SectorsPerCluster) {
    return CTR_FAT_FORMAT;
  }
  return CTR_FAT_NOT_FOUND;
}

static enum CtrFatStatus
SaveFileEntry (struct FileEntry *Location)
{
  uint8_t Sector[SECTOR_SIZE];
  if (Location->EndNext != 0 && Location->EndNext != Location->Lba) {
    if (!ReadSector (Location->EndNext, Sector)) {
      return CTR_FAT_IO;
    }
    if (Sector[0] != 0) {
      Sector[0] = 0;
      if (!WriteSector (Location->EndNext, Sector)) {
        return CTR_FAT_IO;
      }
    }
  }
  if (!ReadSector (Location->Lba, Sector)) {
    return CTR_FAT_IO;
  }
  if (Location->EndNext == Location->Lba) {
    Sector[Location->Offset + DIRECTORY_ENTRY] = 0;
  }
  for (unsigned Byte = 0; Byte < DIRECTORY_ENTRY; Byte++) {
    Sector[Location->Offset + Byte] = Location->Bytes[Byte];
  }
  if (!WriteSector (Location->Lba, Sector)) {
    return CTR_FAT_IO;
  }
  Location->EndNext = 0;
  return CTR_FAT_OK;
}

static bool
ForgetFreeCount (uint32_t Lba)
{
  uint8_t Sector[SECTOR_SIZE];
  if (Lba == 0) {
    return true;
  }
  if (!ReadSector (Lba, Sector)) {
    return false;
  }
  if (Le32 (Sector) != 0x41615252 || Le32 (Sector + 484) != 0x61417272 ||
      Le32 (Sector + 508) != 0xaa550000) {
    return true;
  }
  if (Le32 (Sector + 488) == UINT32_MAX && Le32 (Sector + 492) == UINT32_MAX) {
    return true;
  }
  Store32 (Sector + 488, UINT32_MAX);
  Store32 (Sector + 492, UINT32_MAX);
  return WriteSector (Lba, Sector);
}

struct FatChange {
  uint32_t First;
  uint32_t Count;
  uint32_t Link;
};

static enum CtrFatStatus
ApplyFatChange (struct FatChange Change, bool Undo)
{
  unsigned Copies = Volume.Mirrored ? Volume.FatCount : 1;
  uint32_t SectorOffset = Change.First / FAT_ENTRIES;
  uint8_t Sector[SECTOR_SIZE];
  Volume.FatCached = false;

  /* Publish the authoritative copy after the mirrors. */
  for (unsigned Copy = Copies; Copy-- != 0;) {
    uint32_t Lba = (Volume.Mirrored ? Volume.FirstFat + Copy * Volume.FatSectors :
                    Volume.FatStart) + SectorOffset;
    if (!ReadSector (Lba, Sector)) {
      return CTR_FAT_IO;
    }
    bool Dirty = false;
    for (uint32_t Index = 0; Index < Change.Count; Index++) {
      uint32_t Cluster = Change.First + Index;
      uint8_t *Entry = Sector + Cluster % FAT_ENTRIES * 4;
      uint32_t Before = Change.Link != 0 ? FAT_END : 0;
      uint32_t After = Change.Link != 0 ? Change.Link :
                       Index + 1 < Change.Count ? Cluster + 1 : FAT_END;
      uint32_t Raw = Le32 (Entry);
      uint32_t Value = Raw & 0x0fffffff;
      if (Value >= FAT_END) {
        Value = FAT_END;
      }
      if (Value != Before && Value != After) {
        return CTR_FAT_FORMAT;
      }
      uint32_t Target = Undo ? Before : After;
      if (Value != Target) {
        Store32 (Entry, (Raw & 0xf0000000U) | Target);
        Dirty = true;
      }
    }
    if (Dirty && !WriteSector (Lba, Sector)) {
      return CTR_FAT_IO;
    }
  }
  return CTR_FAT_OK;
}

static enum CtrFatStatus
ChangeFat (struct FatChange Change)
{
  enum CtrFatStatus Status = ApplyFatChange (Change, false);
  if (Status != CTR_FAT_OK) {
    (void)ApplyFatChange (Change, true);
  }
  return Status;
}

static enum CtrFatStatus
CheckFreeClusters (uint32_t Count)
{
  for (uint32_t Cluster = 2; Cluster <= Volume.LastCluster; Cluster++) {
    uint32_t Value;
    enum CtrFatStatus Status = ReadFatEntry (Cluster, &Value);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (Cluster != Volume.Root && Value == 0 && --Count == 0) {
      return CTR_FAT_OK;
    }
  }
  return CTR_FAT_NO_SPACE;
}

static enum CtrFatStatus
FindFreeRun (uint32_t *Cursor, uint32_t Remaining, struct FatChange *Run)
{
  for (; *Cursor <= Volume.LastCluster; (*Cursor)++) {
    uint32_t Value;
    enum CtrFatStatus Status = ReadFatEntry (*Cursor, &Value);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (*Cursor != Volume.Root && Value == 0) {
      break;
    }
  }
  if (*Cursor > Volume.LastCluster) {
    return CTR_FAT_NO_SPACE;
  }

  Run->First = *Cursor;
  Run->Count = 1;
  for ((*Cursor)++; *Cursor <= Volume.LastCluster && Run->Count < Remaining &&
        *Cursor % FAT_ENTRIES != 0 && *Cursor != Volume.Root; (*Cursor)++) {
    uint32_t Value;
    enum CtrFatStatus Status = ReadFatEntry (*Cursor, &Value);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (Value != 0) {
      break;
    }
    Run->Count++;
  }
  return CTR_FAT_OK;
}

static enum CtrFatStatus
AppendRun (uint32_t Tail, struct FatChange Run, struct FileEntry *Location)
{
  enum CtrFatStatus Status = ChangeFat (Run);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  if (Tail != 0) {
    struct FatChange Link = { Tail, 1, Run.First };
    Status = ApplyFatChange (Link, false);
    if (Status != CTR_FAT_OK && ApplyFatChange (Link, true) == CTR_FAT_OK) {
      (void)ApplyFatChange (Run, true);
    }
  } else {
    Store16 (Location->Bytes + 20, Run.First >> 16);
    Store16 (Location->Bytes + 26, Run.First);
    Status = SaveFileEntry (Location);
    if (Status != CTR_FAT_OK) {
      uint8_t Sector[SECTOR_SIZE];
      /* Only release the run if the failed write did not publish its pointer. */
      if (ReadSector (Location->Lba, Sector) &&
          Le16 (Sector + Location->Offset + 20) == 0 &&
          Le16 (Sector + Location->Offset + 26) == 0) {
        (void)ApplyFatChange (Run, true);
      }
    }
  }
  return Status;
}

static enum CtrFatStatus
ProvisionSwap (struct FileEntry *Location, uint32_t Tail, uint32_t Count,
               uint32_t Size, bool New)
{
  bool GrowRoot = Location->Lba == 0;
  if (Count != 0 || GrowRoot) {
    enum CtrFatStatus Status = CheckFreeClusters (Count + GrowRoot);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (!ForgetFreeCount (Volume.FsInfo) || !ForgetFreeCount (Volume.BackupFsInfo)) {
      return CTR_FAT_IO;
    }
  }

  uint32_t Cursor = 2;
  if (GrowRoot) {
    struct FatChange Run = { 0 };
    enum CtrFatStatus Status = FindFreeRun (&Cursor, 1, &Run);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    uint8_t Zero[SECTOR_SIZE] = { 0 };
    uint32_t Lba = ClusterSector (Run.First);
    for (unsigned Index = 0; Index < Volume.SectorsPerCluster; Index++) {
      if (!WriteSector (Lba + Index, Zero)) {
        return CTR_FAT_IO;
      }
    }
    Status = AppendRun (Location->RootTail, Run, Location);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    Location->Lba = Lba;
  }

  if (New) {
    static const uint8_t Name[] = "CTRBOOT SWP";
    for (unsigned Index = 0; Index < sizeof (Name) - 1; Index++) {
      Location->Bytes[Index] = Name[Index];
    }
    Location->Bytes[11] = 0x20;
  }
  /* The original size remains readable until the new chain has been linked. */
  if ((Location->Bytes[12] & GROW_PENDING) == 0) {
    Location->Bytes[12] |= GROW_PENDING;
    enum CtrFatStatus Status = SaveFileEntry (Location);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
  }

  while (Count != 0) {
    struct FatChange Run = { 0 };
    enum CtrFatStatus Status = FindFreeRun (&Cursor, Count, &Run);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    Status = AppendRun (Tail, Run, Location);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    Tail = Run.First + Run.Count - 1;
    Count -= Run.Count;
  }
  Location->Bytes[12] &= ~GROW_PENDING;
  Store32 (Location->Bytes + 28, Size);
  return SaveFileEntry (Location);
}
#endif

static enum CtrFatStatus
OpenSwap (uint32_t Size, struct CtrFatSwap *Swap)
{
  Swap->File.Size = 0;
#ifdef CTR_SD_WRITE
  if (!Volume.Mounted) {
    return CTR_FAT_IO;
  }
  if (Size == 0 || Size % SECTOR_SIZE != 0) {
    return CTR_FAT_FORMAT;
  }

  struct FileEntry Location = { 0 };
  enum CtrFatStatus Status = FindSwapEntry (&Location);
  if (Status != CTR_FAT_OK && Status != CTR_FAT_NOT_FOUND) {
    return Status;
  }

  bool New = Status == CTR_FAT_NOT_FOUND;
  uint32_t First = Le16 (Location.Bytes + 20) << 16 | Le16 (Location.Bytes + 26);
  uint32_t ActualSize = Le32 (Location.Bytes + 28);
  bool Pending = (Location.Bytes[12] & GROW_PENDING) != 0;
  uint32_t ClusterBytes = Volume.SectorsPerCluster * SECTOR_SIZE;
  uint32_t Have = 0;
  uint32_t Need = (Size - 1) / ClusterBytes + 1;
  uint32_t Declared = ActualSize == 0 ? 0 : (ActualSize - 1) / ClusterBytes + 1;
  uint32_t Tail = 0;

  if ((Location.Bytes[11] & 0x19) != 0 || ActualSize % SECTOR_SIZE != 0 ||
      (First == 0 && Declared != 0) || (First != 0 && !ValidCluster (First)) ||
      (!Pending && First != 0 && Declared == 0)) {
    return CTR_FAT_FORMAT;
  }

  struct CtrFatFile File = {
    .Size = ActualSize > Size ? ActualSize : Size,
    .First = First,
    .Cluster = First,
    .Mount = Volume.Mount
  };
  IndexFile (&File, &Swap->Index);
  uint32_t Checkpoint = First;
  uint32_t Span = 1;
  uint32_t Distance = 0;
  for (uint32_t Cluster = First; Cluster != 0 && Cluster < FAT_END;) {
    if (Cluster == Volume.Root || Have == Volume.LastCluster - 1 ||
        (!Pending && Have == Declared)) {
      return CTR_FAT_FORMAT;
    }
    Tail = Cluster;
    if (Have < Need && (Have & ((1U << Swap->Index.Shift) - 1)) == 0) {
      uint32_t Slot = Have >> Swap->Index.Shift;
      if (Slot < sizeof (Swap->Index.Clusters) / sizeof (Swap->Index.Clusters[0])) {
        Swap->Index.Clusters[Slot] = Cluster;
        Swap->Index.Count = Slot + 1;
      }
    }
    Have++;
    Status = NextCluster (&Cluster);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (Cluster == Checkpoint) {
      return CTR_FAT_FORMAT;
    }
    if (++Distance == Span) {
      Checkpoint = Cluster;
      Span *= 2;
      Distance = 0;
    }
  }
  if (Have < Declared) {
    return CTR_FAT_FORMAT;
  }

  if (Have < Need || ActualSize < Size || Pending) {
    uint32_t Target = ActualSize > Size ? ActualSize : Size;
    if (Have > (Target - 1) / ClusterBytes + 1) {
      uint64_t Minimum = (uint64_t)(Have - 1) * ClusterBytes + SECTOR_SIZE;
      if (Minimum > UINT32_MAX) {
        return CTR_FAT_FORMAT;
      }
      Target = Minimum;
    }
    Status = ProvisionSwap (&Location, Tail, Need > Have ? Need - Have : 0, Target, New);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    return OpenSwap (Size, Swap);
  }

  File.Size = Size;
  Swap->File = File;
  return CTR_FAT_OK;
#else
  (void)Size;
  return CTR_FAT_IO;
#endif
}

enum CtrFatStatus
ctr_fat_swap_open (uint32_t Size, struct CtrFatSwap *Swap)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = OpenSwap (Size, Swap);
  if (Status == CTR_FAT_IO) {
    InvalidateChangedVolume ();
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

static enum CtrFatStatus
CheckSwapRange (const struct CtrFatFile *File, uint32_t Offset, size_t Size)
{
  if (!Volume.Mounted || File->Mount != Volume.Mount || File->Size == 0) {
    return CTR_FAT_IO;
  }
  if (Offset > File->Size || Size > File->Size - Offset) {
    return CTR_FAT_TOO_LARGE;
  }
  return CTR_FAT_OK;
}

enum CtrFatStatus
ctr_fat_swap_pread (struct CtrFatSwap *Swap, uint32_t Offset, void *Buffer, size_t Size)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = CheckSwapRange (&Swap->File, Offset, Size);
  if (Status == CTR_FAT_OK) {
    size_t Read;
    Swap->File.Index = &Swap->Index;
    Status = ReadAt (&Swap->File, Offset, Buffer, Size, &Read);
  }
  if (Status == CTR_FAT_IO) {
    InvalidateChangedVolume ();
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

static enum CtrFatStatus
WriteAt (struct CtrFatFile *File, uint32_t Offset, const uint8_t *Input, size_t Size)
{
#ifdef CTR_SD_WRITE
  uint8_t Sector[SECTOR_SIZE];
  uint32_t SectorIndex = Offset / SECTOR_SIZE;
  unsigned Skip = Offset % SECTOR_SIZE;

  while (Size != 0) {
    enum CtrFatStatus Status = SeekCluster (File, SectorIndex / Volume.SectorsPerCluster);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (File->Cluster == Volume.Root) {
      return CTR_FAT_FORMAT;
    }
    uint32_t Lba = ClusterSector (File->Cluster) + SectorIndex % Volume.SectorsPerCluster;
    unsigned Count = SECTOR_SIZE - Skip;
    if (Count > Size) {
      Count = Size;
    }
    const uint8_t *Data = Input;
    if (Count != SECTOR_SIZE || Input == NULL) {
      if (Count != SECTOR_SIZE && !ReadSector (Lba, Sector)) {
        return CTR_FAT_IO;
      }
      for (unsigned Byte = 0; Byte < Count; Byte++) {
        Sector[Skip + Byte] = Input != NULL ? Input[Byte] : 0;
      }
      Data = Sector;
    }
    if (!WriteSector (Lba, Data)) {
      return CTR_FAT_IO;
    }
    SectorIndex++;
    if (Input != NULL) {
      Input += Count;
    }
    Size -= Count;
    Skip = 0;
  }
  return CTR_FAT_OK;
#else
  (void)File;
  (void)Offset;
  (void)Input;
  (void)Size;
  return CTR_FAT_IO;
#endif
}

enum CtrFatStatus
ctr_fat_swap_pwrite (struct CtrFatSwap *Swap, uint32_t Offset, const void *Buffer, size_t Size)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = CheckSwapRange (&Swap->File, Offset, Size);
  if (Status == CTR_FAT_OK) {
    Swap->File.Index = &Swap->Index;
    Status = WriteAt (&Swap->File, Offset, Buffer, Size);
    if (Status != CTR_FAT_OK) {
      Swap->File.Size = 0;
    }
  }
  if (Status == CTR_FAT_IO) {
    InvalidateChangedVolume ();
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

#ifdef CTR_SD_WRITE
static uint32_t
ImageClusters (uint32_t Size)
{
  return Size == 0 ? 0 : (Size - 1) / (Volume.SectorsPerCluster * SECTOR_SIZE) + 1;
}

static enum CtrFatStatus
RefreshWritable (struct CtrFatFile *File, struct FileEntry *Location)
{
  if (!Volume.Mounted || File->Mount != Volume.Mount) {
    return CTR_FAT_IO;
  }
  if (!File->Writable) {
    return CTR_FAT_READ_ONLY;
  }

  uint8_t Sector[SECTOR_SIZE];
  if (!ReadSector (File->EntryLba, Sector)) {
    return CTR_FAT_IO;
  }
  const uint8_t *Entry = Sector + File->EntryOffset;
  if (Entry[0] == 0 || Entry[0] == 0xe5 || (Entry[11] & 0x19) != 0) {
    return CTR_FAT_READ_ONLY;
  }
  if (Location != NULL) {
    *Location = (struct FileEntry){ .Lba = File->EntryLba, .Offset = File->EntryOffset };
    for (unsigned Index = 0; Index < DIRECTORY_ENTRY; Index++) {
      Location->Bytes[Index] = Entry[Index];
    }
  }
  uint32_t First = Le16 (Entry + 20) << 16 | Le16 (Entry + 26);
  uint32_t Size = Le32 (Entry + 28);
  uint32_t Declared = ImageClusters (Size);
  bool Pending = (Entry[12] & GROW_PENDING) != 0;
  if ((First == 0 && Declared != 0) ||
      (First != 0 && (!ValidCluster (First) || First == Volume.Root ||
                      (Declared == 0 && !Pending)))) {
    return CTR_FAT_FORMAT;
  }
  if (!Pending && File->First == First && File->Size == Size &&
      File->Allocated == Declared) {
    return CTR_FAT_OK;
  }
  uint32_t Have = 0;
  uint32_t Tail = 0;
  uint32_t Checkpoint = First;
  uint32_t Distance = 0;
  uint32_t Span = 1;
  for (uint32_t Cluster = First; Cluster != 0 && Cluster < FAT_END;) {
    if (Cluster == Volume.Root || Have == Volume.LastCluster - 1 ||
        (!Pending && Have == Declared)) {
      return CTR_FAT_FORMAT;
    }
    Tail = Cluster;
    Have++;
    enum CtrFatStatus Status = NextCluster (&Cluster);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (Cluster == Checkpoint) {
      return CTR_FAT_FORMAT;
    }
    if (++Distance == Span) {
      Checkpoint = Cluster;
      Distance = 0;
      Span *= 2;
    }
  }
  if (Have < Declared) {
    return CTR_FAT_FORMAT;
  }
  File->First = First;
  File->Size = Size;
  File->Tail = Tail;
  File->Allocated = Have;
  File->Cluster = First;
  File->ClusterIndex = 0;
  if (File->Index != NULL) {
    IndexFile (File, File->Index);
  }
  return CTR_FAT_OK;
}

static enum CtrFatStatus
CheckImageSpace (uint32_t Count)
{
  uint32_t Cluster = Volume.NextFree;
  do {
    uint32_t Value;
    enum CtrFatStatus Status = ReadFatEntry (Cluster, &Value);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (Cluster != Volume.Root && Value == 0 && --Count == 0) {
      return CTR_FAT_OK;
    }
    Cluster = Cluster == Volume.LastCluster ? 2 : Cluster + 1;
  } while (Cluster != Volume.NextFree);
  return CTR_FAT_NO_SPACE;
}

static enum CtrFatStatus
ExtendImageChain (struct CtrFatFile *File, struct FileEntry *Location, uint32_t Need)
{
  uint32_t Count = Need - File->Allocated;
  enum CtrFatStatus Status = CheckImageSpace (Count);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  if (!ForgetFreeCount (Volume.FsInfo) || !ForgetFreeCount (Volume.BackupFsInfo)) {
    return CTR_FAT_IO;
  }
  if ((Location->Bytes[12] & GROW_PENDING) == 0) {
    Location->Bytes[12] |= GROW_PENDING;
    Status = SaveFileEntry (Location);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
  }

  uint32_t Cursor = Volume.NextFree;
  uint32_t Tail = File->Tail;
  if (Tail != 0) {
    File->Cluster = Tail;
    File->ClusterIndex = File->Allocated - 1;
  }
  while (Count != 0) {
    struct FatChange Run = { 0 };
    uint32_t Start = Cursor;
    Status = FindFreeRun (&Cursor, Count, &Run);
    if (Status == CTR_FAT_NO_SPACE && Start != 2) {
      Cursor = 2;
      Status = FindFreeRun (&Cursor, Count, &Run);
    }
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    Status = AppendRun (Tail, Run, Location);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (Tail == 0) {
      File->First = File->Cluster = Run.First;
      if (File->Index != NULL) {
        IndexFile (File, File->Index);
      }
    }
    Tail = Run.First + Run.Count - 1;
    File->Tail = Tail;
    File->Allocated += Run.Count;
    Volume.NextFree = Cursor > Volume.LastCluster ? 2 : Cursor;
    Count -= Run.Count;
  }
  return CTR_FAT_OK;
}

static enum CtrFatStatus
WriteImage (struct CtrFatFile *File, uint32_t Offset, const uint8_t *Buffer,
            size_t Count, bool Resize)
{
  struct FileEntry Entry;
  enum CtrFatStatus Status = RefreshWritable (File, &Entry);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  if (Count > UINT32_MAX - Offset) {
    return CTR_FAT_TOO_LARGE;
  }
  if (Resize && Offset < File->Size) {
    return CTR_FAT_UNSUPPORTED;
  }
  if (!Resize && Count == 0) {
    return CTR_FAT_OK;
  }
  uint32_t End = Offset + Count;
  uint32_t Target = End > File->Size ? End : File->Size;
  uint32_t Need = ImageClusters (Target);
  if (Need > File->Allocated) {
    Status = ExtendImageChain (File, &Entry, Need);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
  }
  if (Offset > File->Size) {
    Status = WriteAt (File, File->Size, NULL, Offset - File->Size);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
  }
  Status = WriteAt (File, Offset, Buffer, Count);
  if (Status != CTR_FAT_OK || Target == File->Size) {
    return Status;
  }
  if (Need == File->Allocated) {
    Entry.Bytes[12] &= ~GROW_PENDING;
  }
  Store32 (Entry.Bytes + 28, Target);
  Status = SaveFileEntry (&Entry);
  if (Status == CTR_FAT_OK) {
    File->Size = Target;
  }
  return Status;
}

static enum CtrFatStatus
ImageParent (const char *Path, uint32_t *Parent, const char **Name,
             unsigned *Length)
{
  *Parent = Volume.Root;
  const char *Part = Path + (*Path == '/');
  for (;;) {
    unsigned Count = 0;
    while (Part[Count] != 0 && Part[Count] != '/') {
      if (++Count > 255) {
        return CTR_FAT_FORMAT;
      }
    }
    if (Count == 0) {
      return CTR_FAT_FORMAT;
    }
    if (Part[Count] == 0) {
      *Name = Part;
      *Length = Count;
      return CTR_FAT_OK;
    }
    uint32_t Size;
    enum CtrFatStatus Status = FindEntry (*Parent, Part, Count, true, Parent, &Size, NULL);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    Part += Count + 1;
  }
}

static bool
ValidImageName (const char *Name, unsigned Length)
{
  if (Name[Length - 1] == '.' || Name[Length - 1] == ' ') {
    return false;
  }
  for (unsigned Index = 0; Index < Length; Index++) {
    static const char Forbidden[] = "\"*+:;<=>?[\\]|";
    unsigned Character = (unsigned char)Name[Index];
    if (Character < 0x20 || Character > 0x7e) {
      return false;
    }
    for (unsigned Check = 0; Check < sizeof (Forbidden) - 1; Check++) {
      if (Character == (unsigned char)Forbidden[Check]) {
        return false;
      }
    }
  }
  return true;
}

static enum CtrFatStatus
CheckNameAvailable (uint32_t Parent, const char *Name, unsigned Length)
{
  uint32_t Cluster, Size;
  for (unsigned Directory = 0; Directory < 2; Directory++) {
    enum CtrFatStatus Status = FindEntry (Parent, Name, Length, Directory,
                                          &Cluster, &Size, NULL);
    if (Status != CTR_FAT_NOT_FOUND) {
      return Status == CTR_FAT_OK ? CTR_FAT_EXISTS : Status;
    }
  }
  return CTR_FAT_OK;
}

static enum CtrFatStatus
ImageShortAlias (uint32_t Parent, const char *Name, unsigned Length, uint8_t *Alias)
{
  static const char Hex[] = "0123456789ABCDEF";
  unsigned Hash = 0;
  for (unsigned Index = 0; Index < Length; Index++) {
    Hash = 31 * Hash + UpperAscii (Name[Index]);
  }
  for (unsigned Attempt = 0; Attempt < 256; Attempt++) {
    char Short[] = "CTR00000.IMG";
    for (unsigned Index = 0; Index < 5; Index++) {
      Short[7 - Index] = Hex[((Hash + Attempt) >> (4 * Index)) & 15];
    }
    enum CtrFatStatus Status = CheckNameAvailable (Parent, Short, sizeof (Short) - 1);
    if (Status == CTR_FAT_OK) {
      ShortName (Short, sizeof (Short) - 1, Alias);
      return CTR_FAT_OK;
    }
    if (Status != CTR_FAT_EXISTS) {
      return Status;
    }
  }
  return CTR_FAT_NO_SPACE;
}

static enum CtrFatStatus
ExtendImageDirectory (uint32_t Tail, uint32_t *New)
{
  struct FatChange Run = { 0 };
  uint32_t Cursor = Volume.NextFree;
  enum CtrFatStatus Status = FindFreeRun (&Cursor, 1, &Run);
  if (Status == CTR_FAT_NO_SPACE && Volume.NextFree != 2) {
    Cursor = 2;
    Status = FindFreeRun (&Cursor, 1, &Run);
  }
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  if (!ForgetFreeCount (Volume.FsInfo) || !ForgetFreeCount (Volume.BackupFsInfo)) {
    return CTR_FAT_IO;
  }
  uint8_t Zero[SECTOR_SIZE] = { 0 };
  uint32_t Lba = ClusterSector (Run.First);
  for (unsigned Index = 0; Index < Volume.SectorsPerCluster; Index++) {
    if (!WriteSector (Lba + Index, Zero)) {
      return CTR_FAT_IO;
    }
  }
  Status = AppendRun (Tail, Run, NULL);
  if (Status == CTR_FAT_OK) {
    *New = Run.First;
    Volume.NextFree = Cursor > Volume.LastCluster ? 2 : Cursor;
  }
  return Status;
}

static enum CtrFatStatus
ImageDirectorySlots (uint32_t Cluster, unsigned Need, struct EntryLocation *Slots,
                     unsigned *Count)
{
  uint8_t Sector[SECTOR_SIZE];
  unsigned Seen = 0;
  bool End = false;
  *Count = 0;
  if (!ValidCluster (Cluster)) {
    return CTR_FAT_FORMAT;
  }
  for (;;) {
    uint32_t Lba = ClusterSector (Cluster);
    for (unsigned Index = 0; Index < Volume.SectorsPerCluster; Index++, Lba++) {
      if (Seen++ == DIR_SECTOR_LIMIT) {
        return CTR_FAT_NO_SPACE;
      }
      if (!End && !ReadSector (Lba, Sector)) {
        return CTR_FAT_IO;
      }
      for (unsigned Offset = 0; Offset < SECTOR_SIZE; Offset += DIRECTORY_ENTRY) {
        End = End || Sector[Offset] == 0;
        if (End || Sector[Offset] == 0xe5) {
          Slots[(*Count)++] = (struct EntryLocation){ Lba, Offset };
          if (*Count == Need + End) {
            return CTR_FAT_OK;
          }
        } else {
          *Count = 0;
        }
      }
    }
    uint32_t Tail = Cluster;
    enum CtrFatStatus Status = NextCluster (&Cluster);
    if (Status != CTR_FAT_OK) {
      return Status;
    }
    if (Cluster >= FAT_END) {
      Status = ExtendImageDirectory (Tail, &Cluster);
      if (Status != CTR_FAT_OK) {
        return Status;
      }
    }
  }
}

static void
StoreLongImageName (uint8_t *Entry, const char *Name, unsigned Length,
                    unsigned Ordinal, unsigned Last, uint8_t Checksum)
{
  static const uint8_t Offsets[] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
  Entry[0] = Ordinal | (Ordinal == Last ? 0x40 : 0);
  Entry[11] = 0x0f;
  Entry[13] = Checksum;
  unsigned Position = (Ordinal - 1) * 13;
  for (unsigned Index = 0; Index < sizeof (Offsets); Index++, Position++) {
    Store16 (Entry + Offsets[Index], Position < Length ? (uint8_t)Name[Position] :
                                   Position == Length ? 0 : 0xffff);
  }
}

static enum CtrFatStatus
WriteImageDirectory (const struct EntryLocation *Slots, unsigned Count,
                     uint8_t Entries[][DIRECTORY_ENTRY])
{
  struct {
    uint32_t Lba;
    uint8_t Original[SECTOR_SIZE];
    uint8_t Updated[SECTOR_SIZE];
  } Edits[3];
  unsigned Used = 0;
  for (unsigned Index = 0; Index < Count; Index++) {
    if (Used == 0 || Edits[Used - 1].Lba != Slots[Index].Lba) {
      if (Used == sizeof (Edits) / sizeof (Edits[0])) {
        return CTR_FAT_FORMAT;
      }
      Edits[Used].Lba = Slots[Index].Lba;
      if (!ReadSector (Edits[Used].Lba, Edits[Used].Original)) {
        return CTR_FAT_IO;
      }
      for (unsigned Byte = 0; Byte < SECTOR_SIZE; Byte++) {
        Edits[Used].Updated[Byte] = Edits[Used].Original[Byte];
      }
      Used++;
    }
    for (unsigned Byte = 0; Byte < DIRECTORY_ENTRY; Byte++) {
      Edits[Used - 1].Updated[Slots[Index].Offset + Byte] = Entries[Index][Byte];
    }
  }
  for (unsigned Index = 0; Index < Used; Index++) {
    if (!WriteSector (Edits[Index].Lba, Edits[Index].Updated)) {
      do {
        (void)WriteSector (Edits[Index].Lba, Edits[Index].Original);
      } while (Index-- != 0);
      return CTR_FAT_IO;
    }
  }
  return CTR_FAT_OK;
}

static enum CtrFatStatus
CreateImage (const char *Path, struct CtrFatFile *File)
{
  if (!Volume.Mounted) {
    return CTR_FAT_IO;
  }
  uint32_t Parent;
  const char *Name;
  unsigned Length;
  enum CtrFatStatus Status = ImageParent (Path, &Parent, &Name, &Length);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  if (!ValidImageName (Name, Length)) {
    return CTR_FAT_FORMAT;
  }
  uint8_t Short[11];
  if (Parent == Volume.Root && ShortName (Name, Length, Short) &&
      MatchShortName (Short, (const uint8_t *)"CTRBOOT SWP")) {
    return CTR_FAT_READ_ONLY;
  }
  Status = CheckNameAvailable (Parent, Name, Length);
  if (Status != CTR_FAT_OK) {
    return Status;
  }

  uint8_t Entries[22][DIRECTORY_ENTRY] = { { 0 } };
  unsigned Long = (Length + 12) / 13;
  uint8_t *Entry = Entries[Long];
  Status = ImageShortAlias (Parent, Name, Length, Entry);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  Entry[11] = 0x20;
  Store16 (Entry + 16, 0x0021);
  Store16 (Entry + 18, 0x0021);
  Store16 (Entry + 24, 0x0021);
  uint8_t Checksum = ShortNameChecksum (Entry);
  for (unsigned Index = 0; Index < Long; Index++) {
    StoreLongImageName (Entries[Index], Name, Length, Long - Index, Long, Checksum);
  }
  struct EntryLocation Slots[22];
  unsigned Count;
  Status = ImageDirectorySlots (Parent, Long + 1, Slots, &Count);
  if (Status != CTR_FAT_OK) {
    return Status;
  }
  Status = WriteImageDirectory (Slots, Count, Entries);
  if (Status == CTR_FAT_OK) {
    *File = (struct CtrFatFile){
      .Mount = Volume.Mount,
      .EntryLba = Slots[Long].Lba,
      .EntryOffset = Slots[Long].Offset,
      .Writable = true,
    };
  }
  return Status;
}
#endif

enum CtrFatStatus
ctr_fat_open_writable (const char *Path, struct CtrFatFile *File)
{
  enum CtrFatStatus Status = CTR_FAT_READ_ONLY;
#ifdef CTR_SD_WRITE
  if (LockVolume != NULL) {
    LockVolume ();
  }
  Status = Open (Path, File, true);
  if (Status == CTR_FAT_OK) {
    struct FileEntry Swap = { 0 };
    Status = FindSwapEntry (&Swap);
    if (Status == CTR_FAT_NOT_FOUND || (Status == CTR_FAT_OK &&
        (Swap.Lba != File->EntryLba || Swap.Offset != File->EntryOffset))) {
      Status = RefreshWritable (File, NULL);
    } else if (Status == CTR_FAT_OK) {
      Status = CTR_FAT_READ_ONLY;
    }
  }
  if (Status == CTR_FAT_IO) {
    InvalidateChangedVolume ();
  }
  if (Status != CTR_FAT_OK) {
    File->Writable = false;
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
#else
  (void)Path;
  (void)File;
#endif
  return Status;
}

enum CtrFatStatus
ctr_fat_create_writable (const char *Path, struct CtrFatFile *File)
{
#ifdef CTR_SD_WRITE
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = CreateImage (Path, File);
  if (Status == CTR_FAT_IO) {
    InvalidateChangedVolume ();
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
#else
  (void)Path;
  (void)File;
  return CTR_FAT_READ_ONLY;
#endif
}

enum CtrFatStatus
ctr_fat_get_size (struct CtrFatFile *File, uint32_t *Size)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = Volume.Mounted && File->Mount == Volume.Mount ?
                             CTR_FAT_OK : CTR_FAT_IO;
#ifdef CTR_SD_WRITE
  if (Status == CTR_FAT_OK && File->Writable) {
    Status = RefreshWritable (File, NULL);
  }
#endif
  if (Status == CTR_FAT_OK) {
    *Size = File->Size;
  } else if (Status == CTR_FAT_IO) {
    InvalidateChangedVolume ();
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}

static enum CtrFatStatus
WriteImageLocked (struct CtrFatFile *File, uint32_t Offset, const void *Buffer,
                  size_t Size, bool Resize)
{
#ifdef CTR_SD_WRITE
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = WriteImage (File, Offset, Buffer, Size, Resize);
  if (Status == CTR_FAT_IO) {
    InvalidateChangedVolume ();
  }
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
#else
  (void)File;
  (void)Offset;
  (void)Buffer;
  (void)Size;
  (void)Resize;
  return CTR_FAT_READ_ONLY;
#endif
}

enum CtrFatStatus
ctr_fat_resize (struct CtrFatFile *File, uint32_t Size)
{
  return WriteImageLocked (File, Size, NULL, 0, true);
}

enum CtrFatStatus
ctr_fat_pwrite (struct CtrFatFile *File, uint32_t Offset, const void *Buffer, size_t Size)
{
  return WriteImageLocked (File, Offset, Buffer, Size, false);
}

enum CtrFatStatus
ctr_fat_read (const char *Path, void *Buffer, size_t Capacity, size_t *Size)
{
  if (LockVolume != NULL) {
    LockVolume ();
  }
  enum CtrFatStatus Status = ReadFile (Path, Buffer, Capacity, Size);
  if (UnlockVolume != NULL) {
    UnlockVolume ();
  }
  return Status;
}
