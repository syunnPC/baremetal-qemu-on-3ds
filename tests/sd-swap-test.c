/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <CtrSdMailbox.h>

static CTR_SD_MAILBOX TestMailbox;
static volatile CTR_SD_MAILBOX *const Mailbox = &TestMailbox;

#define CTR_SD_FAT_TEST
#include "../platform/arm11/SdFat.c"

enum {
  Fat = 1,
  Root = 513,
  Iso = 540,
  LastLba = Root + 65525 - 1,
  PageSize = 4096
};

static const uint32_t SwapLbas[] = {
  515, 516, 526, 520, 521, 524, 517, 518,
  529, 530, 531, 523, 525, 527, 522, 528,
};
static uint8_t Card[Iso + 1][SECTOR_SIZE];
static uint32_t Generation = 1;
static uint32_t Time = 10000;
static unsigned Writes;
static unsigned FailAtWrite;
static bool FailOneWrite;
static bool LegacyFirmware;
static FILE *Image;
static uint32_t ImageLastLba;
static unsigned FatReads;
static uint32_t RequestTicks;
static uint32_t PreviousSample;
static uint64_t SampledTicks;
static unsigned Samples, TimedPolls;
static bool FinishAtDeadline;

static void
Put32 (uint8_t *Base, uint32_t Value)
{
  for (unsigned Index = 0; Index < 4; Index++) {
    Base[Index] = Value >> (8 * Index);
  }
}

static void
SetNext (uint32_t Lba, uint32_t Next)
{
  Put32 (&Card[Fat][(Lba - Root + 2) * 4], Next);
}

static bool
IsSwapLba (uint32_t Lba)
{
  for (size_t Index = 0; Index < sizeof (SwapLbas) / sizeof (SwapLbas[0]); Index++) {
    if (SwapLbas[Index] == Lba) {
      return true;
    }
  }
  return false;
}

static uint32_t
FakeCounter (void)
{
  uint32_t Request = TestMailbox.Request;
  uint32_t Lba = TestMailbox.Lba;

  if (Request == CTR_SD_IDLE) {
    return --Time;
  }

  TestMailbox.LastLba = Image ? ImageLastLba : LastLba;
  TestMailbox.Generation = Generation;
  TestMailbox.Result = CTR_SD_OK;
  if (Request == CTR_SD_READ || Request == CTR_SD_WRITE) {
    uint8_t Sector[SECTOR_SIZE];
    uint8_t *Data = Sector;

    if (!Image) {
      assert (Lba <= Iso);
      Data = Card[Lba];
    } else {
      assert (Lba <= ImageLastLba);
      assert (fseek (Image, (long)Lba * SECTOR_SIZE, SEEK_SET) == 0);
    }
    if (Request == CTR_SD_READ) {
      if (Image && Volume.Mounted && Lba >= Volume.FirstFat && Lba < Volume.DataStart) {
        FatReads++;
      }
      if (Image) {
        assert (fread (Data, 1, SECTOR_SIZE, Image) == SECTOR_SIZE);
      }
      for (unsigned Index = 0; Index < SECTOR_SIZE / 4; Index++) {
        TestMailbox.Data[Index] = Le32 (&Data[Index * 4]);
      }
    } else if (LegacyFirmware) {
      TestMailbox.Result = CTR_SD_IO_ERROR;
    } else if (TestMailbox.WriteGeneration != Generation) {
      TestMailbox.Result = CTR_SD_CHANGED;
    } else if (FailAtWrite == Writes + 1) {
      if (FailOneWrite) {
        FailAtWrite = 0;
      }
      TestMailbox.Result = CTR_SD_IO_ERROR;
    } else {
      assert (Image || IsSwapLba (Lba));
      for (unsigned Index = 0; Index < SECTOR_SIZE / 4; Index++) {
        Put32 (&Data[Index * 4], TestMailbox.Data[Index]);
      }
      if (Image) {
        assert (fwrite (Data, 1, SECTOR_SIZE, Image) == SECTOR_SIZE);
      }
      Writes++;
    }
  } else {
    assert (Request == CTR_SD_PROBE);
  }
  TestMailbox.Request = CTR_SD_IDLE;
  Time -= RequestTicks ? RequestTicks : 1;
  return Time;
}

static void
SampleClockAtRequest (void)
{
  assert (TestMailbox.Request == CTR_SD_IDLE);
  SampledTicks += PreviousSample - Time;
  PreviousSample = Time;
  Samples++;
}

static uint32_t
DeadlineCounter (void)
{
  assert (TestMailbox.Request == CTR_SD_PROBE);
  if (TimedPolls++ == 0) {
    return 10;
  }
  if (FinishAtDeadline) {
    TestMailbox.Result = CTR_SD_OK;
    TestMailbox.Request = CTR_SD_IDLE;
  }
  return 10U - SD_TIMEOUT_TICKS;
}

static void
TestRequestDeadline (void)
{
  ctr_fat_set_host (NULL, NULL, DeadlineCounter, NULL);
  assert (!Submit (CTR_SD_PROBE, 0));
  assert (TimedPolls == 2 && TestMailbox.Request == CTR_SD_PROBE);
  TestMailbox.Request = CTR_SD_IDLE;
  TimedPolls = 0;
  FinishAtDeadline = true;
  assert (Submit (CTR_SD_PROBE, 0));
  assert (TimedPolls == 2);
}

static void
TestRequestClockSampling (struct CtrFatSwap *Swap)
{
  uint8_t Data[PageSize * 2];
  RequestTicks = SD_TIMEOUT_TICKS - 1;
  PreviousSample = Time;
  Volume.FatCached = false;
  ctr_fat_set_host (NULL, NULL, FakeCounter, SampleClockAtRequest);
  assert (ctr_fat_swap_pread (Swap, 0, Data, sizeof (Data)) == CTR_FAT_OK);
  assert (Samples >= sizeof (Data) / SECTOR_SIZE);
  assert (ReadSector (Iso, Data));
  assert (SampledTicks + (PreviousSample - Time) == (uint64_t)Samples * RequestTicks);
  assert (SampledTicks + (PreviousSample - Time) > UINT32_MAX);
  RequestTicks = 0;
  ctr_fat_set_host (NULL, NULL, FakeCounter, NULL);
}

static void
BuildCard (void)
{
  Card[0][0] = 0xeb;
  Card[0][11] = 0;
  Card[0][12] = 2;
  Card[0][13] = 1;
  Card[0][14] = 1;
  Card[0][16] = 1;
  Card[0][510] = 0x55;
  Card[0][511] = 0xaa;
  Put32 (&Card[0][32], LastLba + 1);
  Put32 (&Card[0][36], 512);
  Put32 (&Card[0][44], 2);
  SetNext (Root, FAT_END);
  SetNext (Iso, FAT_END);
  memcpy (&Card[Root][0], "CTRBOOT SWP", 11);
  Card[Root][11] = 0x20;
  /* First cluster is 4. */
  Card[Root][26] = SwapLbas[0] - Root + 2;
  Put32 (&Card[Root][28], PageSize * 2);
  memcpy (&Card[Root][32], "ARMBOOT ISO", 11);
  Card[Root][43] = 0x20;
  Card[Root][58] = Iso - Root + 2;
  Put32 (&Card[Root][60], SECTOR_SIZE);
  for (size_t Index = 0; Index < sizeof (SwapLbas) / sizeof (SwapLbas[0]); Index++) {
    uint32_t Next = Index + 1 < sizeof (SwapLbas) / sizeof (SwapLbas[0])
      ? SwapLbas[Index + 1] - Root + 2 : FAT_END;
    SetNext (SwapLbas[Index], Next);
    memset (Card[SwapLbas[Index]], 0xa7, SECTOR_SIZE);
  }
  memset (Card[Iso], 0xe6, SECTOR_SIZE);
}

static int
TestWritableImage (const char *Mode)
{
  bool Create = !strcmp (Mode, "image-create");
  bool Full = !strcmp (Mode, "image-full");
  const char *Path = Create ? "/An image across a directory sector.qcow2" :
                             "/DISKS/Test writable.qcow2";
  struct CtrFatFile File, Alias, ReadOnly;
  uint8_t Buffer[SECTOR_SIZE];
  size_t Read;
  uint32_t CurrentSize;

  assert (ctr_fat_open_writable ("/CTRBOOT.SWP", &ReadOnly) == CTR_FAT_READ_ONLY);
  assert (ctr_fat_open_writable ("/LOCKED.QCOW2", &ReadOnly) == CTR_FAT_READ_ONLY);
  assert (ctr_fat_open ("/ARMBOOT.ISO", &ReadOnly) == CTR_FAT_OK);
  assert (ctr_fat_pwrite (&ReadOnly, 0, Buffer, 1) == CTR_FAT_READ_ONLY);
  if (Create) {
    assert (ctr_fat_create_writable (Path, &File) == CTR_FAT_OK);
    assert (ctr_fat_create_writable (Path, &Alias) == CTR_FAT_EXISTS);
  } else {
    assert (ctr_fat_open_writable (Path, &File) == CTR_FAT_OK);
  }
  assert (ctr_fat_open_writable (Path, &Alias) == CTR_FAT_OK);
  assert (Alias.EntryLba == File.EntryLba && Alias.EntryOffset == File.EntryOffset);
  assert (ctr_fat_get_size (&Alias, &CurrentSize) == CTR_FAT_OK);
  assert (CurrentSize == (Create ? 0 : 701));
  assert (ctr_fat_pwrite (&File, UINT32_MAX, Buffer, 1) == CTR_FAT_TOO_LARGE);
  if (!strcmp (Mode, "image-incremental")) {
    uint32_t Target = 2 * 1024 * 1024;
    assert (ctr_fat_resize (&File, Target) == CTR_FAT_OK);
    unsigned BeforeFatReads = FatReads;
    for (unsigned Step = 0; Step < 8; Step++) {
      Target += 64 * 1024;
      assert (ctr_fat_resize (&File, Target) == CTR_FAT_OK);
    }
    assert (FatReads - BeforeFatReads < 8 * 20);
    return 0;
  }
  unsigned Before = Writes;
  if (Full) {
    assert (ctr_fat_resize (&File, 4 * PageSize) == CTR_FAT_NO_SPACE);
    assert (Before == Writes);
    return 0;
  }

  unsigned Offset = 2 * PageSize - 1;
  memset (Buffer, 0x5c, sizeof (Buffer));
  if (!strcmp (Mode, "image-retry")) {
    FailAtWrite = Writes + 9;
    FailOneWrite = true;
    assert (ctr_fat_pwrite (&File, Offset, Buffer, 3) == CTR_FAT_IO);
    assert (FailAtWrite == 0);
    assert (ctr_fat_get_size (&Alias, &CurrentSize) == CTR_FAT_OK);
    assert (CurrentSize == 701);
  }
  assert (ctr_fat_pwrite (&File, Offset, Buffer, 3) == CTR_FAT_OK);
  assert (ctr_fat_pread (&Alias, Offset - 2, Buffer, 6, &Read) == CTR_FAT_OK);
  assert (Read == 5 && Buffer[0] == 0 && Buffer[1] == 0 &&
          Buffer[2] == 0x5c && Buffer[3] == 0x5c && Buffer[4] == 0x5c);
  assert (ctr_fat_resize (&Alias, 3 * PageSize) == CTR_FAT_OK);
  Buffer[0] = 0x34;
  assert (ctr_fat_pwrite (&File, 3 * PageSize - 1, Buffer, 1) == CTR_FAT_OK);
  assert (ctr_fat_resize (&File, 0) == CTR_FAT_UNSUPPORTED);
  assert (ctr_fat_get_size (&File, &CurrentSize) == CTR_FAT_OK && CurrentSize == 3 * PageSize);
  Generation++;
  assert (ctr_fat_pwrite (&File, 0, Buffer, 1) == CTR_FAT_IO);
  assert (ctr_fat_mount () == CTR_FAT_OK);
  assert (ctr_fat_open_writable (Path, &File) == CTR_FAT_OK);
  assert (ctr_fat_pread (&File, 3 * PageSize - 2, Buffer, 2, &Read) == CTR_FAT_OK);
  assert (Read == 2 && Buffer[0] == 0 && Buffer[1] == 0x34);
  return 0;
}

static int
TestImage (const char *Path, const char *Mode)
{
  struct CtrFatSwap Swap;
  struct CtrFatFile File;
  uint8_t Original[SECTOR_SIZE];
  uint8_t Data[SECTOR_SIZE];
  uint32_t Requested = !strcmp (Mode, "reuse") ? PageSize : PageSize * 2;
  long Length;
  size_t Read;

  Image = fopen (Path, "r+b");
  assert (Image != NULL);
  assert (fseek (Image, 0, SEEK_END) == 0);
  Length = ftell (Image);
  assert (Length > 0 && Length % SECTOR_SIZE == 0);
  ImageLastLba = Length / SECTOR_SIZE - 1;
  ctr_fat_set_host (NULL, NULL, FakeCounter, NULL);
  assert (ctr_fat_mount () == CTR_FAT_OK);
  assert (ctr_fat_open ("ARMBOOT.ISO", &File) == CTR_FAT_OK);
  assert (ctr_fat_pread (&File, 0, Original, sizeof (Original), &Read) == CTR_FAT_OK);
  assert (Read == sizeof (Original) && Writes == 0);

  if (!strncmp (Mode, "image-", 6)) {
    assert (TestWritableImage (Mode) == 0);
  } else if (strcmp (Mode, "readonly") != 0) {
    bool Reject = !strcmp (Mode, "full") || !strcmp (Mode, "full-grow") ||
                  !strcmp (Mode, "writefail");

    if (!strcmp (Mode, "writefail")) {
      FailAtWrite = 1;
    }
    if (Reject) {
      enum CtrFatStatus Expected = FailAtWrite ? CTR_FAT_IO : CTR_FAT_NO_SPACE;

      assert (ctr_fat_swap_open (Requested, &Swap) == Expected);
      assert (Writes == 0);
    } else {
      if (!strncmp (Mode, "retry-", 6)) {
        FailAtWrite = strtoul (strchr (Mode, ':') + 1, NULL, 10);
        FailOneWrite = true;
        assert (ctr_fat_swap_open (Requested, &Swap) == CTR_FAT_IO);
        assert (FailAtWrite == 0);
        Volume.Mounted = false;
        assert (ctr_fat_mount () == CTR_FAT_OK);
      }
      assert (ctr_fat_swap_open (Requested, &Swap) == CTR_FAT_OK);
      assert ((!strcmp (Mode, "reuse")) == (Writes == 0));
      assert (ctr_fat_swap_pread (&Swap, Requested - 1, Data, 2) == CTR_FAT_TOO_LARGE);
      assert (ctr_fat_swap_pwrite (&Swap, Requested - 1, Data, 2) == CTR_FAT_TOO_LARGE);
      memset (Data, 0x3b, sizeof (Data));
      assert (ctr_fat_swap_pwrite (&Swap, Requested - SECTOR_SIZE, Data, sizeof (Data)) == CTR_FAT_OK);
    }
  }

  assert (ctr_fat_open ("ARMBOOT.ISO", &File) == CTR_FAT_OK);
  assert (ctr_fat_pread (&File, 0, Data, sizeof (Data), &Read) == CTR_FAT_OK);
  assert (Read == sizeof (Data) && memcmp (Data, Original, sizeof (Data)) == 0);
  assert (fclose (Image) == 0);
  return 0;
}

int
main (int Argc, char **Argv)
{
  struct CtrFatSwap Swap;
  struct CtrFatSwap Reopened;
  uint8_t Page[PageSize];
  uint8_t Readback[PageSize + 2];
  uint8_t Metadata[3][SECTOR_SIZE];
  uint8_t Tail[PageSize];

  if (Argc == 3) {
    return TestImage (Argv[1], Argv[2]);
  }
  assert (Argc == 1);
  TestRequestDeadline ();
  BuildCard ();
  ctr_fat_set_host (NULL, NULL, FakeCounter, NULL);
  assert (ctr_fat_mount () == CTR_FAT_OK);
  assert (ctr_fat_swap_open (PageSize, &Swap) == CTR_FAT_OK);
  assert (ctr_fat_swap_pread (&Swap, PageSize - 1, Readback, 2) == CTR_FAT_TOO_LARGE);
  assert (ctr_fat_swap_pwrite (&Swap, PageSize - 1, Readback, 2) == CTR_FAT_TOO_LARGE);
  assert (Writes == 0);
  memset (Readback, 0x39, SECTOR_SIZE);
  assert (ctr_fat_swap_pwrite (&Swap, PageSize - SECTOR_SIZE, Readback, SECTOR_SIZE) == CTR_FAT_OK);
  assert (Writes == 1);
  assert (ctr_fat_swap_open (PageSize * 2, &Swap) == CTR_FAT_OK);
  TestRequestClockSampling (&Swap);
  assert (ctr_fat_swap_pread (&Swap, PageSize, Tail, sizeof (Tail)) == CTR_FAT_OK);
  for (size_t Index = 0; Index < sizeof (Tail); Index++) {
    assert (Tail[Index] == 0xa7);
  }
  Writes = 0;
  Card[Root][11] |= 1;
  assert (ctr_fat_swap_open (PageSize * 2, &Swap) != CTR_FAT_OK);
  Card[Root][11] &= ~1;
  assert (ctr_fat_swap_open (PageSize * 2, &Swap) == CTR_FAT_OK);

  memcpy (Metadata[0], Card[Fat], SECTOR_SIZE);
  memcpy (Metadata[1], Card[Root], SECTOR_SIZE);
  memcpy (Metadata[2], Card[Iso], SECTOR_SIZE);

  for (size_t Index = 0; Index < sizeof (Page); Index++) {
    Page[Index] = (uint8_t)(13 * Index + 7);
  }
  assert (ctr_fat_swap_pwrite (&Swap, 1, Page, sizeof (Page)) == CTR_FAT_OK);
  assert (Writes == 9);
  assert (ctr_fat_swap_pread (&Swap, 0, Readback, sizeof (Readback)) == CTR_FAT_OK);
  assert (Readback[0] == 0xa7 && Readback[sizeof (Readback) - 1] == 0xa7);
  assert (memcmp (Readback + 1, Page, sizeof (Page)) == 0);

  /* An aligned dirty page write persists across reopen. */
  memset (Page, 0x3e, sizeof (Page));
  assert (ctr_fat_swap_pwrite (&Swap, PageSize, Page, sizeof (Page)) == CTR_FAT_OK);
  assert (Writes == 17);
  assert (ctr_fat_swap_open (PageSize * 2, &Reopened) == CTR_FAT_OK);
  assert (ctr_fat_swap_pread (&Reopened, PageSize, Readback, sizeof (Page)) == CTR_FAT_OK);
  assert (memcmp (Readback, Page, sizeof (Page)) == 0);

  assert (ctr_fat_swap_pwrite (&Swap, 2 * PageSize - 1, Page, 2) != CTR_FAT_OK);
  assert (ctr_fat_swap_pread (&Swap, 2 * PageSize - 1, Readback, 2) != CTR_FAT_OK);
  assert (Writes == 17);

  FailAtWrite = Writes + 2;
  assert (ctr_fat_swap_pwrite (&Swap, PageSize, Page, sizeof (Page)) == CTR_FAT_IO);
  assert (Writes == 18);
  FailAtWrite = 0;

  Generation++;
  assert (ctr_fat_swap_pwrite (&Reopened, 0, Page, sizeof (Page)) == CTR_FAT_IO);
  assert (ctr_fat_swap_pread (&Reopened, 0, Readback, sizeof (Readback)) == CTR_FAT_IO);
  assert (Writes == 18);
  assert (memcmp (Metadata[0], Card[Fat], SECTOR_SIZE) == 0);
  assert (memcmp (Metadata[1], Card[Root], SECTOR_SIZE) == 0);
  assert (memcmp (Metadata[2], Card[Iso], SECTOR_SIZE) == 0);

  assert (ctr_fat_mount () == CTR_FAT_OK);
  assert (ctr_fat_swap_pwrite (&Swap, 0, Page, sizeof (Page)) == CTR_FAT_IO);
  assert (ctr_fat_swap_open (PageSize * 2, &Reopened) == CTR_FAT_OK);
  LegacyFirmware = true;
  assert (ctr_fat_swap_pwrite (&Reopened, 0, Page, sizeof (Page)) == CTR_FAT_IO);
  assert (Writes == 18);
  LegacyFirmware = false;

  assert (Mount () == CTR_FAT_OK);
  SetNext (SwapLbas[12], FAT_END);
  assert (ctr_fat_swap_open (PageSize, &Swap) == CTR_FAT_FORMAT);
  SetNext (SwapLbas[12], SwapLbas[13] - Root + 2);

  assert (Mount () == CTR_FAT_OK);
  SetNext (SwapLbas[4], SwapLbas[0] - Root + 2);
  assert (ctr_fat_swap_open (PageSize * 2, &Swap) == CTR_FAT_FORMAT);
  return 0;
}
