/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_CONTEXT_H
#define CTR_SYSTEM_CONTEXT_H

#include <stdint.h>

struct CtrContext {
  uintptr_t Registers[8];
  uintptr_t Sp;
  uintptr_t Lr;
};

void ctr_thread_switch (struct CtrContext *Old, const struct CtrContext *New,
                        volatile uint32_t *Lock);
unsigned ctr_context_switch (struct CtrContext *Old, const struct CtrContext *New,
                             unsigned Value);

#endif
