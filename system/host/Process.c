/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <errno.h>
#include <unistd.h>

#include "diagnostic.h"

_Noreturn void CtrTcgHalt (void);

int
_getpid (void)
{
  return 1;
}

pid_t
getppid (void)
{
  return 0;
}

int
_kill (int Pid, int Signal)
{
  if (Pid != 1) {
    errno = ESRCH;
    return -1;
  }
  if (Signal == 0) {
    return 0;
  }
  errno = ENOSYS;
  return -1;
}

_Noreturn void
_exit (int Status)
{
  if (Status != 0) {
    ctrboot_diag_dec ("QEMU EXIT ", Status);
  }
  CtrTcgHalt ();
}
