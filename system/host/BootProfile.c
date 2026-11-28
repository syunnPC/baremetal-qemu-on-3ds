/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <CtrArm11Clock.h>

#include <stdio.h>
#include <string.h>

#include "BootProfile.h"
#include "Host.h"
#include "L2Cache.h"
#include "Lock.h"
#include "SdFat.h"
#include "diagnostic.h"

static struct CtrHostLock ProfileLock;
struct CtrBootStats {
  uint64_t SpanTicks[CtrBootSpanCount];
  uint64_t CpuNs;
  uint64_t SdTicks;
  uint64_t BoardNs;
  uint64_t GuestNs;
  uint64_t IsoNs;
  unsigned SdReads;
  unsigned SdWrites;
};
static struct CtrBootStats Profile;
bool ctr_boot_profile_enabled;

static void
RecordSd (bool Write, uint32_t Ticks)
{
  ctr_host_lock (&ProfileLock);
  Profile.SdTicks += Ticks;
  if (Write) {
    Profile.SdWrites++;
  } else {
    Profile.SdReads++;
  }
  ctr_host_unlock (&ProfileLock);
}

void
ctr_boot_profile_enable (void)
{
  ctr_fat_watch_requests (RecordSd);
  __atomic_store_n (&ctr_boot_profile_enabled, true, __ATOMIC_RELAXED);
}

void
ctr_boot_profile_progress (const char *Text)
{
  bool Board = strcmp (Text, "CREATING GUEST BOARD") == 0;
  if (Board || strcmp (Text, "GUEST VCPU RUNNING") == 0) {
    uint64_t Now = ctr_host_monotonic_ns ();
    ctr_host_lock (&ProfileLock);
    uint64_t *Stage = Board ? &Profile.BoardNs : &Profile.GuestNs;
    if (*Stage == 0) {
      *Stage = Now;
    }
    ctr_host_unlock (&ProfileLock);
  }
}

void
ctr_boot_profile_first_iso (void)
{
  uint64_t Now = ctr_host_monotonic_ns ();
  ctr_host_lock (&ProfileLock);
  if (Profile.IsoNs == 0) {
    Profile.IsoNs = Now;
  }
  ctr_host_unlock (&ProfileLock);
}

void
ctr_boot_profile_cpu (uint64_t Ns)
{
  ctr_host_lock (&ProfileLock);
  Profile.CpuNs += Ns;
  ctr_host_unlock (&ProfileLock);
}

void
ctr_boot_profile_record (enum CtrBootSpan Span, uint32_t Ticks)
{
  ctr_host_lock (&ProfileLock);
  Profile.SpanTicks[Span] += Ticks;
  ctr_host_unlock (&ProfileLock);
}

static unsigned long
Milliseconds (uint64_t Ticks)
{
  return Ticks / CtrWatchdogHz * 1000 + Ticks % CtrWatchdogHz * 1000 / CtrWatchdogHz;
}

static const char *
HostClockMode (void)
{
  switch (ctr_arm11_clock_mode ()) {
    case CtrMode268MhzOld:
    case CtrMode268MhzLgr1:
    case CtrMode268MhzLgr2:
      return "268 MHZ";
    case CtrMode536Mhz:
      return "536 MHZ";
    case CtrMode804Mhz:
    case CtrMode804MhzAlias:
      return "804 MHZ";
    default:
      return "UNKNOWN";
  }
}

void
ctr_boot_profile_show (void)
{
  uint64_t Now = ctr_host_monotonic_ns ();
  ctr_host_lock (&ProfileLock);
  const struct CtrBootStats Stats = Profile;
  ctr_host_unlock (&ProfileLock);

  unsigned Control;
  __asm__ volatile ("mrc p15, 0, %0, c1, c0, 0" : "=r" (Control));
  int L2 = ctr_host_l2_status ();
  char Text[480];
  int Size = snprintf (Text, sizeof (Text),
                       "QEMU BOOT PROFILE MS\n"
                       "PAYLOAD WALL %lu\n"
                       "BOARD START %lu\n"
                       "GUEST START %lu\n"
                       "FIRST ISO READ %lu\n"
                       "VCPU INCLUSIVE %lu\n"
                       "TRANSLATION %lu\n"
                       "SD MAILBOX MS %lu\n"
                       "SD READS %u\n"
                       "SD WRITES %u\n"
                       "LCD RENDER %lu\n"
                       "TIMES CAN OVERLAP\n"
                       "HOST MODE %s CORE %u\n"
                       "L1I %s L1D %s L2 %s",
                       (unsigned long)(Now / 1000000), (unsigned long)(Stats.BoardNs / 1000000),
                       (unsigned long)(Stats.GuestNs / 1000000), (unsigned long)(Stats.IsoNs / 1000000),
                       (unsigned long)(Stats.CpuNs / 1000000),
                       Milliseconds (Stats.SpanTicks[CtrBootTranslate]), Milliseconds (Stats.SdTicks),
                       Stats.SdReads, Stats.SdWrites, Milliseconds (Stats.SpanTicks[CtrBootLcd]),
                       HostClockMode (),
                       ctr_host_core_id (), Control & (1U << 12) ? "ON" : "OFF",
                       Control & (1U << 2) ? "ON" : "OFF",
                       L2 < 0 ? "UNK" : (L2 ? "ON" : "OFF"));
  ctrboot_diag_reset ();
  if (Size > 0 && (unsigned)Size < sizeof (Text)) {
    ctrboot_diag_write (Text, Size);
  }
}
