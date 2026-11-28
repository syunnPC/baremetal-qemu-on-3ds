/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>

#include <CtrArm11Clock.h>
#include <CtrMpHandoff.h>

#include "L2Cache.h"

#ifndef CTR_MP_MAILBOX
#define CTR_MP_MAILBOX CTR_MP_HANDOFF_ADDRESS
#endif

enum {
  LgrControl = 0x10141304,
  RetailNew3ds = (1U << 1) | (1U << 2),
  L2Power = 1U << 8,

  CacheBase = 0x17e10000,
  CacheId = CacheBase,
  Pl310R3p3 = 0x410000c9,
  CacheControl = CacheBase + 0x100,
  CacheAux = CacheBase + 0x104,
  CacheClear = CacheBase + 0x220,
  CacheSync = CacheBase + 0x730,
  CacheInvalidateWays = CacheBase + 0x77c,
  CacheEnabled = 1,
  CacheAssoc16 = 1U << 16,
  CachePolls = 1U << 22,
};

#ifndef CTR_HOST_L2_TEST
static uint32_t
Read32 (uintptr_t Address)
{
  return *(const volatile uint32_t *)Address;
}

static uint16_t
Read16 (uintptr_t Address)
{
  return *(const volatile uint16_t *)Address;
}

static void
Write32 (uintptr_t Address, uint32_t Value)
{
  *(volatile uint32_t *)Address = Value;
}

static void
Barrier (void)
{
  __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" :: "r" (0) : "memory");
}

static bool
MmuAndL1Off (void)
{
  uint32_t Control;
  __asm__ volatile ("mrc p15, 0, %0, c1, c0, 0" : "=r" (Control));
  return (Control & ((1U << 12) | (1U << 2) | 1U)) == 0;
}
#endif

static bool Accessible;

static bool
WaitClear (uintptr_t Register, uint32_t Mask)
{
  for (unsigned Poll = 0; Poll < CachePolls; Poll++) {
    if ((Read32 (Register) & Mask) == 0) {
      return true;
    }
  }
  return false;
}

void
ctr_host_l2_init (void)
{
  const uint32_t Required = CTR_MP_DIAG_RUNTIME_FAST_CLOCK | CTR_MP_DIAG_RUNTIME_L2_REQUESTED;

  /* Initialize L2 with the secondary cores parked and the primary MMU and L1 caches off. */
  if (Read32 (CTR_MP_MAILBOX + CTR_MP_HANDOFF_MAGIC_OFFSET) != CTR_MP_HANDOFF_MAGIC) {
    return;
  }
  Barrier ();
  if (Read32 (CTR_MP_MAILBOX + CTR_MP_HANDOFF_SIZE + CTR_MP_DIAG_VERSION_OFFSET) < 2 ||
      (Read32 (CTR_MP_MAILBOX + CTR_MP_HANDOFF_SIZE + CTR_MP_DIAG_FLAGS_OFFSET) & Required) != Required ||
      Read32 (CTR_MP_MAILBOX + CTR_MP_HANDOFF_RELEASE_OFFSET) != 0 ||
      !MmuAndL1Off () ||
      (Read16 (CtrSocInfo) & RetailNew3ds) != RetailNew3ds) {
    return;
  }
  unsigned Mode = ctr_arm11_current_mode (Read32 (CtrSocMode));
  if ((Mode != CtrMode804Mhz && Mode != CtrMode804MhzAlias) ||
      (Read16 (LgrControl) & L2Power) == 0 ||
      Read32 (CacheId) != Pl310R3p3) {
    return;
  }
  Accessible = true;

  if (Read32 (CacheControl) & CacheEnabled) {
    return;
  }

  /* Keep the board's latency and policy registers. Invalidating only a
     disabled controller avoids dropping dirty lines inherited from firmware. */
  uint32_t Ways = (Read32 (CacheAux) & CacheAssoc16) ? 0xffff : 0xff;
  if (!WaitClear (CacheInvalidateWays, Ways)) {
    return;
  }
  Write32 (CacheClear, 0x1ff);
  Write32 (CacheInvalidateWays, Ways);
  if (!WaitClear (CacheInvalidateWays, Ways)) {
    return;
  }
  Write32 (CacheSync, 0);
  if (!WaitClear (CacheSync, 1)) {
    return;
  }
  Barrier ();
  Write32 (CacheControl, CacheEnabled);
  Barrier ();
  (void)Read32 (CacheControl);
}

int
ctr_host_l2_status (void)
{
  return Accessible ? (int)(Read32 (CacheControl) & CacheEnabled) : -1;
}
