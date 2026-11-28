/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <pthread.h>
#include <stdint.h>

#include "Boot.h"
#include "CtrMpHandoff.h"
#include "Host.h"
#include "Thread.h"
#include "diagnostic.h"

static uint32_t ObservedCores;
static bool ReleaseWorkers;

static void
ReportFirmwareDiagnostics (void)
{
  const volatile uint32_t *Diag = (const volatile uint32_t *)CTR_MP_DIAG_ADDRESS;
  if (Diag[CTR_MP_DIAG_VERSION_OFFSET / 4] != CTR_MP_DIAG_VERSION) {
    return;
  }

  ctrboot_diag_hex ("MP FLAGS ", Diag[CTR_MP_DIAG_FLAGS_OFFSET / 4]);
  ctrboot_diag_hex ("SOCINFO ", Diag[CTR_MP_DIAG_SOCINFO_OFFSET / 4]);
  ctrboot_diag_hex ("SCU CONFIG ", Diag[CTR_MP_DIAG_SCU_CONFIG_OFFSET / 4]);
  ctrboot_diag_hex ("SCU STATUS ", Diag[CTR_MP_DIAG_SCU_STATUS_OFFSET / 4]);
  ctrboot_diag_hex ("SOCMODE ", Diag[CTR_MP_DIAG_SOCMODE_OFFSET / 4]);
  ctrboot_diag_hex ("LGR CNT ", Diag[CTR_MP_DIAG_LGR_CNT_OFFSET / 4]);
  ctrboot_diag_hex ("RESET OVERLAY ", Diag[CTR_MP_DIAG_OVERLAY_OFFSET / 4]);
  ctrboot_diag_hex ("CPU2 CONTROL ", Diag[CTR_MP_DIAG_CPU2_CONTROL_OFFSET / 4]);
  ctrboot_diag_hex ("CPU3 CONTROL ", Diag[CTR_MP_DIAG_CPU3_CONTROL_OFFSET / 4]);
}

static void *
RecordCore (void *Argument)
{
  (void)Argument;
  uint32_t Core = UINT32_C (1) << ctr_host_core_id ();
  __atomic_fetch_or (&ObservedCores, Core, __ATOMIC_RELAXED);
  while (!__atomic_load_n (&ReleaseWorkers, __ATOMIC_ACQUIRE)) {
    sched_yield ();
  }

  return NULL;
}

void
ctr_qemu_boot (void)
{
  pthread_t Threads[CTR_MP_HANDOFF_CORE_COUNT - 1];
  unsigned Count = ctr_thread_online_count ();
  uint32_t ExpectedCores = ctr_thread_online_cores ();
  unsigned Created = 0;
  bool Failed = false;

  const volatile uint32_t *Handoff = (const volatile uint32_t *)CTR_MP_HANDOFF_ADDRESS;
  bool HasHandoff = Handoff[CTR_MP_HANDOFF_MAGIC_OFFSET / 4] == CTR_MP_HANDOFF_MAGIC;
  if (HasHandoff) {
    uint32_t Parked = 0;
    for (unsigned Core = 0; Core < CTR_MP_HANDOFF_CORE_COUNT; ++Core) {
      if (Handoff[CTR_MP_HANDOFF_PARKED_OFFSET / 4 + Core] == 1) {
        Parked |= UINT32_C (1) << Core;
      }
    }
    ctrboot_diag_hex ("FIRM CORES ", Parked);
  } else {
    ctrboot_diag_line ("FIRM HANDOFF ABSENT");
  }

  ObservedCores = UINT32_C (1) << ctr_host_core_id ();
  ctrboot_diag_hex ("SCHEDULER CORES ", ExpectedCores);
  unsigned Workers = Count > 1 ? Count - 1 : 1;
  for (; Created < Workers; Created++) {
    if (pthread_create (&Threads[Created], NULL, RecordCore, NULL) != 0) {
      Failed = true;
      break;
    }
  }

  __atomic_store_n (&ReleaseWorkers, true, __ATOMIC_RELEASE);
  for (unsigned Index = 0; Index < Created; Index++) {
    if (pthread_join (Threads[Index], NULL) != 0) {
      Failed = true;
    }
  }

  uint32_t Mask = __atomic_load_n (&ObservedCores, __ATOMIC_RELAXED);
  ctrboot_diag_hex ("OBSERVED CORES ", Mask);
  ctrboot_diag_line (!Failed && Mask == ExpectedCores ? "PTHREAD PASS" : "PTHREAD FAIL");
  if (HasHandoff) {
    ReportFirmwareDiagnostics ();
  }
}
