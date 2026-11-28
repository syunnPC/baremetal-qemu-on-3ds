/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_SYS_UTSNAME_H
#define CTR_SYSTEM_SYS_UTSNAME_H

#include <stddef.h>

#define HOST_NAME_MAX 31

struct utsname {
  char sysname[32];
  char nodename[32];
  char release[32];
  char version[32];
  char machine[32];
};

int gethostname (char *Name, size_t Length);
int uname (struct utsname *Name);

#endif
