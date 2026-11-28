/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <CtrMpHandoff.h>
#include <CtrSdMailbox.h>

#include "Host.h"
#include "Thread.h"

#ifndef CTR_MP_MAILBOX
#define CTR_MP_MAILBOX CTR_MP_HANDOFF_ADDRESS
#endif
#ifndef CTR_MP_SCU_BASE
#define CTR_MP_SCU_BASE 0x17e00000U
#endif
#ifndef CTR_MP_RAM_BASE
#define CTR_MP_RAM_BASE 0x20000000U
#endif
#ifndef CTR_MP_RAM_END
#define CTR_MP_RAM_END 0x28000000U
#endif

enum {
  CacheLineSize = 32,
  SectionSize = 1 << 20,
  Section = 2,
  SectionPrivileged = 1 << 10,
  SectionShareable = 1 << 16,
  SectionWriteBackAllocate = (1 << 12) | (1 << 3) | (1 << 2),
  SectionExecuteNever = 1 << 4,
  SectionReadOnly = 1 << 15,
  ScuEnable = 1,
  ScuTimerAlias = 1 << 9,
  ScuSmpCore = 1 << 4,
  AdmissionTimeoutNs = 50000000,
  AdmissionStalledPolls = 1 << 20,
};

#define SCU_CONTROL (*(volatile uint32_t *)(CTR_MP_SCU_BASE + 0x00U))
#define SCU_CONFIG (*(const volatile uint32_t *)(CTR_MP_SCU_BASE + 0x04U))
#define SCU_INVALIDATE (*(volatile uint32_t *)(CTR_MP_SCU_BASE + 0x0cU))

_Alignas (16384) uint32_t CtrArm11PageTable[4096];
/* Keep this word away from mutable data while secondaries read it uncached. */
_Alignas (CacheLineSize) uint32_t CtrArm11LaunchMask[CacheLineSize / sizeof (uint32_t)];

void CtrArm11Secondary (void);
void CtrArm11EnableMmu (bool Shared);
static bool PrimaryMmu;
static unsigned PrimaryCore;
void CtrArm11SecondaryMain (void);

static void
DrainWrites (void)
{
  __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" :: "r" (0) : "memory");
}

static void
MapSection (uint32_t Address, uint32_t Attributes)
{
  unsigned Index = Address / SectionSize;
  CtrArm11PageTable[Index] = Index * SectionSize | Section | SectionPrivileged | Attributes;
}

bool
ctr_host_high_fcram_ready (void)
{
  const volatile uint32_t *Handoff =
    (const volatile uint32_t *)CTR_MP_MAILBOX;
  const volatile uint32_t *Diag =
    (const volatile uint32_t *)(CTR_MP_MAILBOX + CTR_MP_HANDOFF_SIZE);

  if (Handoff[CTR_MP_HANDOFF_MAGIC_OFFSET / 4] != CTR_MP_HANDOFF_MAGIC) {
    return false;
  }
  DrainWrites ();
  return Diag[CTR_MP_DIAG_VERSION_OFFSET / 4] >= 2 &&
         (Diag[CTR_MP_DIAG_FLAGS_OFFSET / 4] & CTR_MP_DIAG_FCRAM_EXT_READY) != 0;
}

static void
PreparePageTable (bool Upper)
{
  for (uint32_t Address = CTR_MP_RAM_BASE; Address < CTR_MP_RAM_END; Address += SectionSize) {
    MapSection (Address, SectionShareable | SectionWriteBackAllocate);
  }
  if (Upper) {
    for (uint32_t Address = CTR_HOST_HIGH_FCRAM_BASE;
         Address < CTR_HOST_HIGH_FCRAM_END; Address += SectionSize) {
      MapSection (Address, SectionShareable | SectionWriteBackAllocate | SectionExecuteNever);
    }
  }
  MapSection (CTR_HOST_HID_PAD, SectionExecuteNever);
  MapSection (CTR_MP_SCU_BASE, SectionExecuteNever);
  MapSection (CTR_MP_MAILBOX, SectionExecuteNever);
  MapSection (CTR_SD_MAILBOX_ADDRESS, SectionExecuteNever);
  for (uint32_t Address = 0x18000000U; Address < 0x18600000U; Address += SectionSize) {
    MapSection (Address, SectionExecuteNever);
  }
}

static void
PreparePrimaryOnly (bool Upper)
{
  PreparePageTable (Upper);
  DrainWrites ();
  CtrArm11EnableMmu (false);
  PrimaryMmu = true;
}

bool
ctr_host_map_tcg (uintptr_t Address, size_t Size, bool Enable)
{
  if (!PrimaryMmu || ctr_host_core_id () != PrimaryCore ||
      Address < CTR_HOST_HIGH_FCRAM_BASE ||
      Address >= CTR_HOST_HIGH_FCRAM_END ||
      (Size == 0 || Size > CTR_HOST_HIGH_FCRAM_END - Address) ||
      ((Address | Size) & (SectionSize - 1)) != 0) {
    return false;
  }

  /* Round-robin TCG emits and executes code on the boot core. */
  for (uintptr_t Physical = Address; Physical < Address + Size;
       Physical += SectionSize) {
    uintptr_t Exec = CTR_HOST_HIGH_FCRAM_EXEC_BASE + Physical - CTR_HOST_HIGH_FCRAM_BASE;
    uint32_t *Entry = &CtrArm11PageTable[Exec / SectionSize];
    *Entry = Enable ? Physical | Section | SectionPrivileged |
                      SectionShareable | SectionWriteBackAllocate | SectionReadOnly : 0;
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" :: "r" (Entry) : "memory");
    DrainWrites ();
    __asm__ volatile ("mcr p15, 0, %0, c8, c7, 1" :: "r" (Exec) : "memory");
  }
  __asm__ volatile ("mcr p15, 0, %0, c7, c5, 0\n\t"
                    "mcr p15, 0, %0, c7, c10, 4\n\t"
                    "mcr p15, 0, %0, c7, c5, 4" :: "r" (0) : "memory");
  return true;
}

void
ctr_host_start_secondaries (void)
{
  volatile uint32_t *Handoff = (volatile uint32_t *)CTR_MP_MAILBOX;
  unsigned BootCore = ctr_host_core_id ();
  bool Upper = ctr_host_high_fcram_ready ();
  PrimaryCore = BootCore;

  uintptr_t Table = (uintptr_t)CtrArm11PageTable;
  uint32_t Sctlr;
  __asm__ volatile ("mrc p15, 0, %0, c1, c0, 0" : "=r" (Sctlr));
  if (BootCore >= CTR_MP_HANDOFF_CORE_COUNT || (Sctlr & 1) != 0 ||
      Table - CTR_MP_RAM_BASE > CTR_MP_RAM_END - CTR_MP_RAM_BASE - sizeof (CtrArm11PageTable)) {
    return;
  }
  if (Handoff[CTR_MP_HANDOFF_MAGIC_OFFSET / 4] != CTR_MP_HANDOFF_MAGIC) {
    PreparePrimaryOnly (false);
    return;
  }
  DrainWrites ();
  if (Handoff[CTR_MP_HANDOFF_RELEASE_OFFSET / 4] != 0) {
    return;
  }
  if (Handoff[CTR_MP_HANDOFF_PARKED_OFFSET / 4 + BootCore] != 1) {
    PreparePrimaryOnly (Upper);
    return;
  }

  uint32_t BootBit = 1U << BootCore;
  unsigned Count = (SCU_CONFIG & 3U) + 1;
  uint32_t Mask = BootBit;
  uint32_t Invalidate = 0;
  for (unsigned Core = 0; Core < Count; ++Core) {
    if (Core != BootCore && Handoff[CTR_MP_HANDOFF_PARKED_OFFSET / 4 + Core] == 1) {
      Mask |= 1U << Core;
      Invalidate |= 0xfU << (Core * 4);
    }
  }
  if (Mask == BootBit || ctr_thread_admit_cores (Mask) != 0) {
    PreparePrimaryOnly (Upper);
    return;
  }

  PreparePageTable (Upper);
  CtrArm11LaunchMask[0] = Mask & ~BootBit;
  DrainWrites ();

  uint32_t Control = SCU_CONTROL;
  if ((Control & ScuEnable) == 0) {
    Invalidate |= 0xfU << (BootCore * 4);
  }
  SCU_INVALIDATE = Invalidate;
  SCU_CONTROL = Control | ScuEnable | ((Mask & ~BootBit) * ScuTimerAlias);
  DrainWrites ();
  if ((SCU_CONTROL & ScuEnable) != 0) {
    CtrArm11EnableMmu (true);
    PrimaryMmu = true;
    if ((SCU_CONFIG & (ScuSmpCore << BootCore)) != 0) {
      Handoff[CTR_MP_HANDOFF_RELEASE_OFFSET / 4] = (uintptr_t)CtrArm11Secondary;
      DrainWrites ();
      __asm__ volatile ("sev" ::: "memory");

      uint64_t Start = ctr_host_monotonic_ns ();
      uint64_t Previous = Start;
      unsigned Stalled = 0;
      while (ctr_thread_online_cores () != Mask) {
        uint64_t Now = ctr_host_monotonic_ns ();
        Stalled = Now == Previous ? Stalled + 1 : 0;
        if (Now - Start >= AdmissionTimeoutNs || Stalled >= AdmissionStalledPolls) {
          break;
        }
        Previous = Now;
      }
    }
  }
  if (!PrimaryMmu) {
    PreparePrimaryOnly (Upper);
  }
  ctr_thread_close_admission ();
}

void
CtrArm11SecondaryMain (void)
{
  unsigned Core = ctr_host_core_id ();
  if ((SCU_CONFIG & (ScuSmpCore << Core)) != 0) {
    ctr_thread_secondary_online ();
  }
}
