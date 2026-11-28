/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "Boot.h"
#include "Display.h"
#include "Host.h"
#include "L2Cache.h"
#include "Thread.h"
#include "diagnostic.h"

void __libc_init_array (void);

void
_init (void)
{
}

void
_fini (void)
{
}

void
CtrTcgMain (void)
{
  ctr_display_init ();
  ctrboot_diag_reset ();
  ctrboot_diag_progress ("STARTING HOST RUNTIME");
  ctr_host_init ();
  ctrboot_diag_progress ("STARTING THREAD RUNTIME");
  ctr_thread_init ();
  ctr_host_file_events_init ();
  ctr_host_l2_init ();
  ctrboot_diag_progress ("STARTING ARM11 CORES");
  ctr_host_start_secondaries ();
  ctrboot_diag_progress ("INITIALIZING QEMU RUNTIME");
  __libc_init_array ();
  ctr_qemu_boot ();
}
