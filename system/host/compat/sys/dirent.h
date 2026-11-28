/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_SYS_DIRENT_H
#define CTR_SYSTEM_SYS_DIRENT_H

#include <sys/types.h>

typedef struct CtrHostDirectory DIR;

struct dirent {
  ino_t d_ino;
  unsigned char d_type;
  char d_name[256];
};

#define DT_UNKNOWN 0
#define DT_DIR     4
#define DT_REG     8

#endif
