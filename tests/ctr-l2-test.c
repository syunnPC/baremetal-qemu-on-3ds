/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

static uint16_t Read16 (uintptr_t Address);
static uint32_t Read32 (uintptr_t Address);
static void Write32 (uintptr_t Address, uint32_t Value);
static void Barrier (void);
static bool MmuAndL1Off (void);

#define CTR_HOST_L2_TEST
#include "../system/host/L2Cache.c"

static uint32_t Magic, Version, Flags, Release, Id, Control, Aux, Ways, Mode;
static uint16_t Info, Power;
static bool CpuClean, InvalidateStuck, SyncStuck, IgnoreEnable;
static unsigned ControllerReads, Writes, Barriers;

static uint16_t
Read16 (uintptr_t Address)
{
  switch (Address) {
    case CtrSocInfo: return Info;
    case LgrControl: return Power;
    default: assert (false); return 0;
  }
}

static uint32_t
Read32 (uintptr_t Address)
{
  if (Address >= CacheBase && Address < CacheBase + 4096) {
    ControllerReads++;
  }
  switch (Address) {
    case CTR_MP_HANDOFF_ADDRESS: return Magic;
    case CTR_MP_HANDOFF_ADDRESS + CTR_MP_HANDOFF_RELEASE_OFFSET: return Release;
    case CTR_MP_DIAG_ADDRESS + CTR_MP_DIAG_VERSION_OFFSET: return Version;
    case CTR_MP_DIAG_ADDRESS + CTR_MP_DIAG_FLAGS_OFFSET: return Flags;
    case CtrSocMode: return Mode;
    case CacheId: return Id;
    case CacheControl: return Control;
    case CacheAux: return Aux;
    case CacheSync: return SyncStuck;
    case CacheInvalidateWays: return InvalidateStuck ? Ways : 0;
    default: assert (false); return 0;
  }
}

static void
Write32 (uintptr_t Address, uint32_t Value)
{
  static const uintptr_t Sequence[] = { CacheClear, CacheInvalidateWays, CacheSync, CacheControl };
  assert (Writes < sizeof (Sequence) / sizeof (Sequence[0]));
  assert (Sequence[Writes++] == Address);
  switch (Address) {
    case CacheClear: assert (Value == 0x1ff); break;
    case CacheInvalidateWays:
      assert (Value == ((Aux & CacheAssoc16) != 0 ? 0xffffU : 0xffU));
      Ways = Value;
      break;
    case CacheSync: assert (Value == 0); break;
    case CacheControl:
      assert (Value == CacheEnabled && Barriers >= 2);
      if (!IgnoreEnable) {
        Control = Value;
      }
      break;
  }
}

static void
Barrier (void)
{
  Barriers++;
}

static bool
MmuAndL1Off (void)
{
  return CpuClean;
}

static void
Reset (void)
{
  Magic = CTR_MP_HANDOFF_MAGIC;
  Version = CTR_MP_DIAG_VERSION;
  Flags = CTR_MP_DIAG_RUNTIME_FAST_CLOCK | CTR_MP_DIAG_RUNTIME_L2_REQUESTED;
  Release = 0;
  Info = RetailNew3ds;
  Mode = CtrMode804Mhz | (CtrMode804Mhz << CtrSocModeCurrentShift);
  Power = L2Power;
  Id = Pl310R3p3;
  Aux = CacheAssoc16;
  Control = Ways = 0;
  CpuClean = true;
  Accessible = InvalidateStuck = SyncStuck = IgnoreEnable = false;
  ControllerReads = Writes = Barriers = 0;
}

static void
Unavailable (void)
{
  ctr_host_l2_init ();
  assert (ctr_host_l2_status () == -1);
  assert (ControllerReads == 0 && Writes == 0);
}

static void
CheckWatchdogModes (void)
{
  assert (ctr_arm11_watchdog_control (CtrMode268MhzOld) == 0x003);
  assert (ctr_arm11_watchdog_control (CtrMode268MhzLgr2) == 0x003);
  assert (ctr_arm11_watchdog_control (CtrMode268MhzLgr1) == 0x003);
  assert (ctr_arm11_watchdog_control (CtrMode536Mhz) == 0x103);
  assert (ctr_arm11_watchdog_control (CtrMode804Mhz) == 0x203);
  assert (ctr_arm11_watchdog_control (CtrMode804MhzAlias) == 0x203);
}

int
main (void)
{
  CheckWatchdogModes ();
  Reset ();
  Info = 1;
  Unavailable ();
  Reset ();
  Flags = CTR_MP_DIAG_RUNTIME_FAST_CLOCK;
  Unavailable ();
  Reset ();
  Magic = 0;
  Unavailable ();
  Reset ();
  Version = 1;
  Unavailable ();
  Reset ();
  Power = 0;
  Unavailable ();
  Reset ();
  Mode = CtrMode804Mhz | (CtrMode268MhzLgr2 << CtrSocModeCurrentShift);
  Unavailable ();
  Reset ();
  Mode = CtrMode804Mhz;
  Unavailable ();
  Reset ();
  CpuClean = false;
  Unavailable ();
  Reset ();
  Release = 1;
  Unavailable ();

  Reset ();
  Id = 0;
  ctr_host_l2_init ();
  assert (ctr_host_l2_status () == -1 && ControllerReads == 1 && Writes == 0);

  Reset ();
  Control = CacheEnabled;
  ctr_host_l2_init ();
  assert (ctr_host_l2_status () == 1 && Writes == 0);

  Reset ();
  InvalidateStuck = true;
  ctr_host_l2_init ();
  assert (ctr_host_l2_status () == 0 && Writes == 2);

  Reset ();
  SyncStuck = true;
  ctr_host_l2_init ();
  assert (ctr_host_l2_status () == 0 && Writes == 3);

  Reset ();
  IgnoreEnable = true;
  ctr_host_l2_init ();
  assert (ctr_host_l2_status () == 0 && Writes == 4);

  Reset ();
  ctr_host_l2_init ();
  assert (ctr_host_l2_status () == 1 && Writes == 4 && Ways == 0xffff);
  Control = 0;
  assert (ctr_host_l2_status () == 0);

  Reset ();
  Aux = 0;
  Mode = CtrMode268MhzLgr2 | (CtrMode804MhzAlias << CtrSocModeCurrentShift);
  ctr_host_l2_init ();
  assert (ctr_host_l2_status () == 1 && Writes == 4 && Ways == 0xff);
  return 0;
}
