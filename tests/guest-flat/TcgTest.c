/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Display.h"
#include "guest.h"
#include "smoke.h"

#include <stddef.h>

enum { GuestBase = 0x1000 };
static _Alignas(4) uint8_t Ram[1024];
static struct ctrboot_guest_result Result;

extern _Noreturn void CtrTcgHalt (void);

#define CASE(name) extern const uint8_t name[], name##_end[]
CASE (Flags);
CASE (RegShifts);
CASE (Transfers);
CASE (StoreFetch);
CASE (DataFault);
CASE (Unsupported);
CASE (Infinite);
#undef CASE

static enum ctrboot_guest_status
Run (const uint8_t *Start, const uint8_t *End, uint32_t Budget)
{
  size_t Size = (uintptr_t)End - (uintptr_t)Start;

  for (size_t Index = 0; Index < Size; Index++) {
    Ram[Index] = Start[Index];
  }
  return ctrboot_guest_run (Ram, Size, GuestBase, GuestBase, Budget, &Result);
}

static unsigned
Test (void)
{
  if (ctrboot_tcg_smoke () != 0) {
    return 1;
  }

  if (Run (Flags, Flags_end, 30) != CTRBOOT_GUEST_HALTED ||
      Result.regs[0] != 0x80000000 || Result.regs[1] != 1 ||
      Result.regs[2] != 2 || Result.regs[3] != 3 || Result.regs[4] != 1 ||
      Result.regs[5] != 5 || Result.regs[6] != 6 ||
      Result.regs[7] != 0x80000000 || Result.regs[8] != 2 ||
      Result.cpsr != 0xa0000000 || Result.instructions != 14 ||
      Result.regs[15] != GuestBase + 56) {
    return 2;
  }

  if (Run (Transfers, Transfers_end, 30) != CTRBOOT_GUEST_HALTED ||
      Result.regs[2] != 0xffffff80 || Result.regs[3] != 0xffff8000 ||
      Result.regs[4] != 0x8000 || Result.regs[5] != 0x80008000) {
    return 3;
  }

  if (Run (StoreFetch, StoreFetch_end, 30) != CTRBOOT_GUEST_HALTED ||
      Result.regs[0] != 2 || Result.regs[1] != 1) {
    return 4;
  }

  if (Run (DataFault, DataFault_end, 30) != CTRBOOT_GUEST_MEMORY_FAULT ||
      Result.fault_address != GuestBase + 9 || Result.regs[0] != GuestBase + 8 ||
      Result.regs[15] != GuestBase + 12 || Result.instructions != 4) {
    return 5;
  }

  if (Run (Unsupported, Unsupported_end, 30) != CTRBOOT_GUEST_UNSUPPORTED ||
      Result.instruction != 0xef000001 || Result.regs[15] != GuestBase + 8 ||
      Result.instructions != 3) {
    return 6;
  }

  if (Run (Infinite, Infinite_end, 29) != CTRBOOT_GUEST_BUDGET_EXHAUSTED ||
      Result.regs[15] != GuestBase || Result.instructions != 29) {
    return 7;
  }

  if (ctrboot_guest_run (Ram, 3, GuestBase, GuestBase, 10, &Result) !=
      CTRBOOT_GUEST_MEMORY_FAULT || Result.fault_address != GuestBase ||
      Result.instructions != 0) {
    return 8;
  }

  for (unsigned Index = 0; Index < 256; Index++) {
    /* mov r0, #Index */
    Ram[4 * Index] = Index;
    Ram[4 * Index + 1] = 0;
    Ram[4 * Index + 2] = 0xa0;
    Ram[4 * Index + 3] = 0xe3;
  }
  if (ctrboot_guest_run (Ram, sizeof (Ram), GuestBase, GuestBase, 300, &Result) !=
      CTRBOOT_GUEST_MEMORY_FAULT || Result.fault_address != GuestBase + sizeof (Ram) ||
      Result.instructions != 256 || Result.regs[0] != 255) {
    return 9;
  }

  if (Run (RegShifts, RegShifts_end, 30) != CTRBOOT_GUEST_HALTED ||
      Result.regs[2] != 1 || Result.regs[3] != 1 ||
      Result.regs[4] != 0x80000001 || Result.regs[5] != 5 ||
      Result.regs[6] != 0 || Result.regs[7] != 0xffffffff ||
      Result.regs[8] != 1 || Result.regs[9] != 0x80000001 ||
      Result.regs[10] != 1 || Result.cpsr != 0xa0000000) {
    return 11;
  }

  return ctrboot_tcg_smoke () != 0 ? 10 : 0;
}

void
CtrTcgMain (void)
{
  unsigned Status;

  ctr_display_init ();
  Status = Test ();
  ctr_display_fill (CTR_DISPLAY_TOP, Status, Status ? 0 : 255, Status ? 255 : 0);
}

_Noreturn void
ctrboot_tcg_fatal (void)
{
  ctr_display_fill (CTR_DISPLAY_TOP, 255, 0, 255);
  CtrTcgHalt ();
}
