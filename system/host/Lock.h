/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTR_SYSTEM_LOCK_H
#define CTR_SYSTEM_LOCK_H

#include <stdbool.h>
#include <stdint.h>

struct CtrHostLock {
  uint32_t Held;
};

/* Hold only across operations which cannot schedule another host thread. */
static inline void
ctr_host_lock (struct CtrHostLock *Lock)
{
  for (;;) {
    uint32_t Expected = 0;
    if (__atomic_compare_exchange_n (&Lock->Held, &Expected, 1, false,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
      return;
    }
    while (__atomic_load_n (&Lock->Held, __ATOMIC_RELAXED) != 0) {
      __asm__ volatile ("nop");
    }
  }
}

static inline void
ctr_host_unlock (struct CtrHostLock *Lock)
{
  __atomic_store_n (&Lock->Held, 0, __ATOMIC_RELEASE);
}

#endif
