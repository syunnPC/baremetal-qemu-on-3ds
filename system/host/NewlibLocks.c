/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <sys/lock.h>

#ifdef _RETARGETABLE_LOCKING

#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <sys/stdio.h>

#include "Lock.h"

struct __lock {
  uint32_t Owner;
  unsigned Depth;
  bool Allocated;
};

struct __lock __lock___sfp_recursive_mutex;
struct __lock __lock___atexit_recursive_mutex;
struct __lock __lock___at_quick_exit_mutex;
struct __lock __lock___malloc_recursive_mutex;
struct __lock __lock___env_recursive_mutex;
struct __lock __lock___tz_mutex;
struct __lock __lock___dd_hash_mutex;
struct __lock __lock___arc4random_mutex;

static struct __lock DynamicLocks[256];
static struct CtrHostLock PoolLock;

_Noreturn void CtrTcgHalt (void);

static uint32_t
OwnerId (void)
{
  _Static_assert (sizeof (pthread_t) <= sizeof (uint32_t), "ARM11 pthread identity");
  uint32_t Id = (uint32_t)pthread_self ();
  if (Id == UINT32_MAX) {
    CtrTcgHalt ();
  }
  return Id + 1;
}

void
__retarget_lock_init (_LOCK_T *Lock)
{
  ctr_host_lock (&PoolLock);
  for (unsigned Index = 0; Index < sizeof (DynamicLocks) / sizeof (DynamicLocks[0]); Index++) {
    if (!DynamicLocks[Index].Allocated) {
      DynamicLocks[Index] = (struct __lock){ .Allocated = true };
      *Lock = &DynamicLocks[Index];
      ctr_host_unlock (&PoolLock);
      return;
    }
  }
  ctr_host_unlock (&PoolLock);
  CtrTcgHalt ();
}

void
__retarget_lock_init_recursive (_LOCK_T *Lock)
{
  __retarget_lock_init (Lock);
}

void
__retarget_lock_close (_LOCK_T Lock)
{
  if (Lock == NULL) {
    return;
  }
  if ((uintptr_t)Lock < (uintptr_t)DynamicLocks ||
      (uintptr_t)Lock >= (uintptr_t)(DynamicLocks + sizeof (DynamicLocks) / sizeof (DynamicLocks[0]))) {
    CtrTcgHalt ();
  }
  ctr_host_lock (&PoolLock);
  if (!Lock->Allocated || __atomic_load_n (&Lock->Owner, __ATOMIC_RELAXED) != 0) {
    CtrTcgHalt ();
  }
  Lock->Allocated = false;
  ctr_host_unlock (&PoolLock);
}

void
__retarget_lock_close_recursive (_LOCK_T Lock)
{
  __retarget_lock_close (Lock);
}

static int
TryAcquire (_LOCK_T Lock, bool Recursive)
{
  uint32_t Owner = OwnerId ();
  if (Recursive && __atomic_load_n (&Lock->Owner, __ATOMIC_RELAXED) == Owner) {
    if (Lock->Depth == UINT_MAX) {
      CtrTcgHalt ();
    }
    Lock->Depth++;
    return 1;
  }

  uint32_t Expected = 0;
  if (!__atomic_compare_exchange_n (&Lock->Owner, &Expected, Owner, false,
                                   __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
    return 0;
  }
  Lock->Depth = 1;
  return 1;
}

int
__retarget_lock_try_acquire (_LOCK_T Lock)
{
  return TryAcquire (Lock, false);
}

int
__retarget_lock_try_acquire_recursive (_LOCK_T Lock)
{
  return TryAcquire (Lock, true);
}

void
__retarget_lock_acquire (_LOCK_T Lock)
{
  while (!TryAcquire (Lock, false)) {
    sched_yield ();
  }
}

void
__retarget_lock_acquire_recursive (_LOCK_T Lock)
{
  while (!TryAcquire (Lock, true)) {
    sched_yield ();
  }
}

void
__retarget_lock_release (_LOCK_T Lock)
{
  if (__atomic_load_n (&Lock->Owner, __ATOMIC_RELAXED) != OwnerId () || Lock->Depth == 0) {
    CtrTcgHalt ();
  }
  if (--Lock->Depth == 0) {
    __atomic_store_n (&Lock->Owner, 0, __ATOMIC_RELEASE);
  }
}

void
__retarget_lock_release_recursive (_LOCK_T Lock)
{
  __retarget_lock_release (Lock);
}

void
flockfile (FILE *File)
{
  _flockfile (File);
}

void
funlockfile (FILE *File)
{
  _funlockfile (File);
}

#endif
