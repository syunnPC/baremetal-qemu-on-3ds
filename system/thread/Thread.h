/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_THREAD_H
#define CTR_SYSTEM_THREAD_H

#include <stdbool.h>
#include <stdint.h>

enum { CTR_THREAD_TB_BATCH = 32 };

void ctr_thread_init (void);
int ctr_thread_admit_cores (uint32_t Mask);
void ctr_thread_close_admission (void);
int ctr_thread_secondary_online (void);
uint32_t ctr_thread_online_cores (void);
unsigned ctr_thread_online_count (void);
void ctr_thread_sleep_until (uint64_t Deadline);
bool ctr_thread_guest_timeslice_elapsed (void);
bool ctr_thread_timeslice_elapsed (void);
void ctr_thread_check_timeslice (void);
void ctr_thread_pin_next_to_boot_core (void);
int sched_yield (void);

#endif
