/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_HOST_L2_CACHE_H
#define CTR_SYSTEM_HOST_L2_CACHE_H

void ctr_host_l2_init (void);
/* -1 means unavailable, 0 means verified off, 1 means enabled. */
int ctr_host_l2_status (void);

#endif
