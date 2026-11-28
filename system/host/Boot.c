/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "Boot.h"
#include "SdFat.h"
#include "boot_options.h"
#include "diagnostic.h"

#define CONFIG_PATH "/QEMU.CFG"

int main (int Argc, char **Argv);

static char ProgramName[] = CTRBOOT_QEMU_NAME;
static char Config[CTRBOOT_CONFIG_MAX_BYTES + 1];
static char *Args[CTRBOOT_CONFIG_MAX_BYTES / 2 + 32];

static bool
IsSpace (char C)
{
  return C == ' ' || C == '\t' || C == '\r' || C == '\n';
}

static bool
ParseConfig (size_t Size, size_t *Count)
{
  char *Read = Config;
  char *Write = Config;
  char *End = Config + Size;

  if (Size >= 3 && (unsigned char)Read[0] == 0xef &&
      (unsigned char)Read[1] == 0xbb && (unsigned char)Read[2] == 0xbf) {
    Read += 3;
  }
  while (Read < End) {
    if (IsSpace (*Read)) {
      Read++;
      continue;
    }
    if (*Read == '#') {
      while (Read < End && *Read != '\r' && *Read != '\n') {
        if (*Read++ == '\0') {
          return false;
        }
      }
      continue;
    }
    if (*Count == sizeof (Args) / sizeof (Args[0]) - 1) {
      return false;
    }
    Args[(*Count)++] = Write;
    char Quote = '\0';
    while (Read < End) {
      char C = *Read++;
      if (Quote == '\0' && IsSpace (C)) {
        break;
      }
      if (C == '\0') {
        return false;
      }
      if (C == Quote) {
        Quote = '\0';
      } else if (Quote == '\0' && (C == '\'' || C == '"')) {
        Quote = C;
      } else if (C == '\\' && Quote != '\'') {
        if (Read == End || *Read == '\0') {
          return false;
        }
        *Write++ = *Read++;
      } else {
        *Write++ = C;
      }
    }
    if (Quote != '\0') {
      return false;
    }
    *Write++ = '\0';
  }
  return true;
}

void
ctr_qemu_boot (void)
{
  size_t Size;
  size_t Count = 1;
  enum CtrFatStatus Status;

  ctrboot_diag_progress ("MOUNTING SD CARD");
  Status = ctr_fat_mount ();
  if (Status == CTR_FAT_OK) {
    ctrboot_diag_progress ("READING QEMU.CFG");
    Status = ctr_fat_read (CONFIG_PATH, Config, sizeof (Config) - 1, &Size);
  }
  switch (Status) {
    case CTR_FAT_OK:
      break;
    case CTR_FAT_EXISTS:
    case CTR_FAT_READ_ONLY:
    case CTR_FAT_UNSUPPORTED:
    case CTR_FAT_NO_SPACE:
    case CTR_FAT_IO:
      ctrboot_diag_line ("SD READ FAILED");
      return;
    case CTR_FAT_FORMAT:
      ctrboot_diag_line ("INVALID OR UNSUPPORTED FAT32 VOLUME");
      return;
    case CTR_FAT_NOT_FOUND:
      ctrboot_diag_line ("QEMU.CFG MISSING");
      return;
    case CTR_FAT_TOO_LARGE:
      ctrboot_diag_line ("QEMU.CFG TOO LARGE");
      return;
  }
  Args[0] = ProgramName;
  if (!ParseConfig (Size, &Count)) {
    ctrboot_diag_line ("QEMU.CFG MALFORMED");
    return;
  }
  Args[Count] = NULL;
  ctrboot_diag_progress ("STARTING QEMU SYSTEM");
  int StatusCode = main ((int)Count, Args);
  ctrboot_diag_dec ("QEMU EXIT ", (unsigned)StatusCode);
}
