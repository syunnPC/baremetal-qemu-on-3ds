/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_SYS_STAT_H
#define CTR_SYSTEM_SYS_STAT_H

#include_next <sys/stat.h>

int lstat (const char *Path, struct stat *Stat);

#endif
