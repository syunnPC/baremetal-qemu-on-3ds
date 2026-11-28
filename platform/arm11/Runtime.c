/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <CtrArm11Clock.h>

#include "Display.h"
#include "SdFat.h"
#include "boot_options.h"
#include "diagnostic.h"
#include "guest.h"

#define CONFIG_PATH "/QEMU.CFG"
#define GUEST_BUDGET 100000U

static _Alignas (32) uint8_t GuestRam[CTRBOOT_GUEST_MAX_MEMORY];
static char Config[CTRBOOT_CONFIG_MAX_BYTES];

_Noreturn void CtrTcgHalt (void);

static void
ReportStorage (enum CtrFatStatus Status, const char *Missing, const char *TooLarge)
{
  switch (Status) {
    case CTR_FAT_EXISTS:
    case CTR_FAT_READ_ONLY:
    case CTR_FAT_UNSUPPORTED:
    case CTR_FAT_NO_SPACE:
    case CTR_FAT_IO:
      ctrboot_diag_line ("SD READ FAILED");
      break;
    case CTR_FAT_FORMAT:
      ctrboot_diag_line ("INVALID OR UNSUPPORTED FAT32 VOLUME");
      break;
    case CTR_FAT_NOT_FOUND:
      ctrboot_diag_line (Missing);
      break;
    case CTR_FAT_TOO_LARGE:
      ctrboot_diag_line (TooLarge);
      break;
    case CTR_FAT_OK:
      break;
  }
}

void
CtrTcgMain (void)
{
  struct ctrboot_boot_options Options;
  struct ctrboot_option_error Error;
  size_t Size;

  ctr_display_init ();
  ctrboot_diag_reset ();

  ctr_arm11_watchdog_init ();
  enum CtrFatStatus Status = ctr_fat_mount ();
  if (Status == CTR_FAT_OK) {
    Status = ctr_fat_read (CONFIG_PATH, Config, sizeof (Config), &Size);
  }
  if (Status != CTR_FAT_OK) {
    ReportStorage (Status, "QEMU.CFG MISSING", "QEMU.CFG TOO LARGE");
    return;
  }

  if (ctrboot_parse_boot_options (Config, Size, &Options, &Error) != 0) {
    ctrboot_diag_line (Error.unsupported ? "QEMU.CFG UNSUPPORTED" : "QEMU.CFG MALFORMED");
    ctrboot_diag_line (Error.message);
    ctrboot_diag_dec ("LINE ", Error.line);
    ctrboot_diag_dec ("COLUMN ", Error.column);
    return;
  }

  Status = ctr_fat_read (Options.kernel, GuestRam, Options.memory_bytes, &Size);
  if (Status != CTR_FAT_OK) {
    ReportStorage (Status, "KERNEL FILE MISSING", "KERNEL EXCEEDS GUEST RAM");
    ctrboot_diag_line (Options.kernel);
    return;
  }
  if (Size < 4 ||
      (GuestRam[0] == 0x7f && GuestRam[1] == 'E' && GuestRam[2] == 'L' && GuestRam[3] == 'F')) {
    ctrboot_diag_line ("KERNEL MUST BE RAW A32 CODE");
    return;
  }

  struct ctrboot_guest_result Result;
  switch (ctrboot_guest_run (GuestRam, Options.memory_bytes, 0, 0, GUEST_BUDGET, &Result)) {
    case CTRBOOT_GUEST_HALTED:
      ctrboot_diag_hex ("GUEST R0  ", Result.regs[0]);
      return;
    case CTRBOOT_GUEST_UNSUPPORTED:
      ctrboot_diag_line ("UNSUPPORTED GUEST INSTRUCTION");
      ctrboot_diag_hex ("INSTRUCTION ", Result.instruction);
      break;
    case CTRBOOT_GUEST_MEMORY_FAULT:
      ctrboot_diag_line ("GUEST MEMORY FAULT");
      ctrboot_diag_hex ("ADDRESS ", Result.fault_address);
      break;
    case CTRBOOT_GUEST_BUDGET_EXHAUSTED:
      ctrboot_diag_line ("GUEST INSTRUCTION LIMIT");
      break;
    case CTRBOOT_GUEST_TRANSLATION_FAILED:
      ctrboot_diag_line ("GUEST TRANSLATION FAILED");
      break;
  }
  ctrboot_diag_hex ("PC ", Result.regs[15]);
}

_Noreturn void
ctrboot_tcg_fatal (void)
{
  ctrboot_diag_line ("TCG FATAL ERROR");
  CtrTcgHalt ();
}
