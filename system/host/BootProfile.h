/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTRBOOT_BOOT_PROFILE_H
#define CTRBOOT_BOOT_PROFILE_H

#include <stdbool.h>
#include <stdint.h>

enum CtrBootSpan {
  CtrBootTranslate,
  CtrBootLcd,
  CtrBootSpanCount
};

extern bool ctr_boot_profile_enabled;

static inline bool
ctr_boot_profile_active (void)
{
  return __atomic_load_n (&ctr_boot_profile_enabled, __ATOMIC_RELAXED);
}

void ctr_boot_profile_enable (void);
void ctr_boot_profile_progress (const char *Text);
void ctr_boot_profile_first_iso (void);
void ctr_boot_profile_cpu (uint64_t Ns);
void ctr_boot_profile_record (enum CtrBootSpan Span, uint32_t Ticks);
void ctr_boot_profile_show (void);

#endif
