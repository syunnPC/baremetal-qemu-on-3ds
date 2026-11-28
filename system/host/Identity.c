/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <sys/utsname.h>

int
uname (struct utsname *Name)
{
  if (Name == NULL) {
    errno = EFAULT;
    return -1;
  }
  *Name = (struct utsname) {
    .sysname = "CtrBoot",
    .nodename = "ctrboot",
    .machine = "armv6k"
  };
  return 0;
}


int
gethostname (char *Name, size_t Length)
{
  struct utsname Info;
  uname (&Info);
  size_t Needed = strlen (Info.nodename) + 1;
  if (Needed > Length) {
    errno = ENAMETOOLONG;
    return -1;
  }
  memcpy (Name, Info.nodename, Needed);
  return 0;
}
