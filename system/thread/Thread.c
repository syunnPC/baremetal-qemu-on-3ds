/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <limits.h>
#include <malloc.h>
#include <pthread.h>
#include <reent.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "Context.h"
#include "Host.h"
#include "Thread.h"

enum { CoreCount = 4, ThreadCount = 32, KeyCount = 64, DefaultStack = 128 * 1024 };
enum { TimesliceNs = 1000000, SecondNs = 1000000000 };
enum State { Free, Preparing, Runnable, Running, Waiting, Exited };

struct Thread {
  struct CtrContext Context;
  enum State State;
  pthread_t Id;
  unsigned Core;
  bool Detached;
  bool JoinPending;
  bool PinNextToBootCore;
  bool TimedOut;
  uint64_t Deadline;
  const void *Channel;
  void *Stack;
  void *Tls;
  struct _reent *Reent;
  void *(*Start)(void *);
  void *Argument;
  void *Result;
  void *Keys[KeyCount];
  sigset_t SignalMask;
  struct _pthread_cleanup_context *Cleanup;
};

struct Key {
  bool InUse;
  void (*Destructor)(void *);
};

extern char __ctr_tls_start[], __ctr_tls_data_end[], __ctr_tls_end[];
extern char __ctr_tls_align[];
struct _reent *__getreent (void);

struct Core {
  struct Thread *Active;
  struct Thread Idle;
  struct _reent Bootstrap;
  uint64_t SliceStart;
  unsigned BlocksSinceClockCheck;
  unsigned GuardDepth;
};

static struct Thread Threads[ThreadCount];
static struct Key Keys[KeyCount];
static struct Core Cores[CoreCount];
static _Alignas (8) uint8_t MainIdleStack[8192];
static pthread_t NextId = CoreCount + 2;
static uint32_t AdmittedCores;
static uint32_t OnlineCores;
static volatile uint32_t SchedulerLock;
void *CtrThreadPointer[CoreCount];

static unsigned
CoreId (void)
{
  unsigned Id;
  __asm__ ("mrc p15, 0, %0, c0, c0, 5" : "=r" (Id));
  return Id & (CoreCount - 1U);
}

#define Current (Cores[CoreId ()].Active)

struct _reent *
__getreent (void)
{
  struct Core *Cpu = &Cores[CoreId ()];
  return Cpu->Active != NULL && Cpu->Active->Reent != NULL ?
         Cpu->Active->Reent : &Cpu->Bootstrap;
}

static void
AcquireScheduler (void)
{
  if (Cores[CoreId ()].GuardDepth++ == 0) {
    while (__atomic_exchange_n (&SchedulerLock, 1, __ATOMIC_ACQUIRE) != 0) {
    }
  }
}

static void
ReleaseScheduler (void)
{
  if (--Cores[CoreId ()].GuardDepth == 0) {
    __atomic_store_n (&SchedulerLock, 0, __ATOMIC_RELEASE);
  }
}

static void
LeaveScheduler (bool *Acquired)
{
  if (*Acquired) {
    ReleaseScheduler ();
  }
}

#define GUARD_SCHEDULER \
  bool Acquired __attribute__ ((cleanup (LeaveScheduler))) = (AcquireScheduler (), true)

static _Noreturn void IdleLoop (void);

static bool
InitTls (struct Thread *T)
{
  size_t Align = (uintptr_t)__ctr_tls_align;
  size_t Offset = Align < 8 ? 8 : Align;
  size_t DataSize = (uintptr_t)__ctr_tls_data_end - (uintptr_t)__ctr_tls_start;
  size_t Size = (uintptr_t)__ctr_tls_end - (uintptr_t)__ctr_tls_start;
  T->Tls = memalign (Offset, Size + Offset);
  if (T->Tls == NULL) {
    return false;
  }
  memset (T->Tls, 0, Size + Offset);
  memcpy ((char *)T->Tls + Offset, __ctr_tls_start, DataSize);
  return true;
}

void
ctr_thread_init (void)
{
  unsigned Core = CoreId ();
  struct Core *Cpu = &Cores[Core];

  _REENT_INIT_PTR_ZEROED (&Cpu->Bootstrap);
  Cpu->Active = Threads;
  Current->Id = CoreCount + 1;
#ifdef __DYNAMIC_REENT__
  Current->Reent = &Cpu->Bootstrap;
#else
  Current->Reent = _impure_ptr;
#endif
  if (!InitTls (Current) || !InitTls (&Cpu->Idle)) {
    abort ();
  }
  Current->Core = Core;
  Current->State = Running;
  Cpu->Idle.Core = Core;
  Cpu->Idle.Id = Core + 1;
  Cpu->Idle.Reent = &Cpu->Bootstrap;
  Cpu->Idle.Context.Sp = (uintptr_t)MainIdleStack + sizeof (MainIdleStack);
  Cpu->Idle.Context.Lr = (uintptr_t)IdleLoop;
  CtrThreadPointer[Core] = Current->Tls;
  Cpu->SliceStart = ctr_host_monotonic_ns ();
  AdmittedCores = OnlineCores = UINT32_C (1) << Core;
}

int
ctr_thread_admit_cores (uint32_t Mask)
{
  GUARD_SCHEDULER;
  if (Current != Threads || (Mask >> CoreCount) != 0 || (Mask & OnlineCores) != OnlineCores) {
    return EINVAL;
  }
#ifndef __DYNAMIC_REENT__
  if (Mask != OnlineCores) {
    return ENOTSUP;
  }
#endif
  AdmittedCores = Mask;
  return 0;
}

void
ctr_thread_close_admission (void)
{
  GUARD_SCHEDULER;
  AdmittedCores = OnlineCores;
}

int
ctr_thread_secondary_online (void)
{
  unsigned Core = CoreId ();
  struct Core *Cpu = &Cores[Core];
  uint32_t Bit = UINT32_C (1) << Core;
  AcquireScheduler ();
  if ((AdmittedCores & Bit) == 0 || (OnlineCores & Bit) != 0 ||
      !ctr_host_clock_accessible ()) {
    ReleaseScheduler ();
    return EINVAL;
  }
  _REENT_INIT_PTR_ZEROED (&Cpu->Bootstrap);
  Cpu->Idle.Core = Core;
  Cpu->Idle.Id = Core + 1;
  Cpu->Idle.Reent = &Cpu->Bootstrap;
  Cpu->Active = &Cpu->Idle;
  ReleaseScheduler ();
  if (!InitTls (Cpu->Active)) {
    Cpu->Active = NULL;
    return ENOMEM;
  }
  AcquireScheduler ();
  if ((AdmittedCores & Bit) == 0) {
    ReleaseScheduler ();
    free (Cpu->Idle.Tls);
    Cpu->Idle.Tls = NULL;
    Cpu->Active = NULL;
    return EINVAL;
  }
  CtrThreadPointer[Core] = Cpu->Idle.Tls;
  Cpu->SliceStart = ctr_host_monotonic_ns ();
  OnlineCores |= Bit;
  ReleaseScheduler ();
  IdleLoop ();
}

uint32_t
ctr_thread_online_cores (void)
{
  GUARD_SCHEDULER;
  return OnlineCores;
}

unsigned
ctr_thread_online_count (void)
{
  uint32_t Mask = ctr_thread_online_cores ();
  unsigned Count = 0;
  while (Mask != 0) {
    Mask &= Mask - 1;
    Count++;
  }
  return Count != 0 ? Count : 1;
}

static void
FreeThread (struct Thread *T)
{
  bool Reclaim = T->State == Exited;
  T->State = Preparing;
  ReleaseScheduler ();
  if (Reclaim) {
    _reclaim_reent (T->Reent);
  }
  free (T->Reent);
  free (T->Tls);
  free (T->Stack);
  AcquireScheduler ();
  *T = (struct Thread){ 0 };
}

static bool
Schedule (void)
{
  unsigned Core = CoreId ();
  struct Core *Cpu = &Cores[Core];
  struct Thread *Previous = Cpu->Active;
  bool IsIdle = Previous == &Cpu->Idle;
  unsigned Start = IsIdle ? ThreadCount - 1 : Previous - Threads;
  uint64_t Now = ctr_host_monotonic_ns ();
  bool HaveDeadline = false;
  struct Thread *Next = &Cpu->Idle;

  if (!IsIdle && Previous->State == Running) {
    Previous->State = Runnable;
  }
  for (unsigned Offset = 1; Offset <= ThreadCount; Offset++) {
    struct Thread *T = &Threads[(Start + Offset) % ThreadCount];
    if (T->Core != Core) {
      continue;
    }
    if (T->State == Waiting && T->Deadline != UINT64_MAX) {
      if (Now >= T->Deadline) {
        T->TimedOut = true;
        T->State = Runnable;
      } else {
        HaveDeadline = true;
      }
    }
    if (T->State == Runnable && Next == &Cpu->Idle) {
      Next = T;
    }
  }
  Cpu->SliceStart = Now;
  Cpu->BlocksSinceClockCheck = 0;
  if (Next != &Cpu->Idle) {
    Next->State = Running;
  }
  if (Next != Previous) {
    unsigned Depth = Cpu->GuardDepth;
    Cpu->Active = Next;
    CtrThreadPointer[Core] = Next->Tls;
#ifndef __DYNAMIC_REENT__
    _impure_ptr = Next->Reent;
#endif
    Cpu->GuardDepth = 0;
    ctr_thread_switch (&Previous->Context, &Next->Context, &SchedulerLock);
    AcquireScheduler ();
    Cpu->GuardDepth = Depth;
  }
  return HaveDeadline;
}

static _Noreturn void
IdleLoop (void)
{
  for (;;) {
    AcquireScheduler ();
    bool HaveDeadline = Schedule ();
    ReleaseScheduler ();
    if (!HaveDeadline && CoreId () != Threads[0].Core) {
      __asm__ volatile ("wfe" ::: "memory");
    }
  }
}

static int
WaitOn (const void *Channel, uint64_t Deadline)
{
  Current->Channel = Channel;
  Current->Deadline = Deadline;
  Current->TimedOut = false;
  Current->State = Waiting;
  Schedule ();
  Current->Channel = NULL;
  return Current->TimedOut ? ETIMEDOUT : 0;
}

static void
Wake (const void *Channel, bool All)
{
  for (struct Thread *T = Threads; T < Threads + ThreadCount; T++) {
    if (T->State == Waiting && T->Channel == Channel) {
      T->State = Runnable;
      __asm__ volatile ("sev" ::: "memory");
      if (!All) {
        return;
      }
    }
  }
}

int
sched_yield (void)
{
  if (Current != NULL) {
    GUARD_SCHEDULER;
    Schedule ();
  }
  return 0;
}

bool
ctr_thread_timeslice_elapsed (void)
{
  return ctr_host_monotonic_ns () - Cores[CoreId ()].SliceStart >= TimesliceNs;
}

bool
ctr_thread_guest_timeslice_elapsed (void)
{
  struct Core *Cpu = &Cores[CoreId ()];
  if (++Cpu->BlocksSinceClockCheck < CTR_THREAD_TB_BATCH) {
    return false;
  }
  Cpu->BlocksSinceClockCheck = 0;
  return ctr_thread_timeslice_elapsed ();
}

void
ctr_thread_check_timeslice (void)
{
  if (ctr_thread_timeslice_elapsed ()) {
    sched_yield ();
  }
}

void
ctr_thread_sleep_until (uint64_t Deadline)
{
  GUARD_SCHEDULER;
  if (Deadline > ctr_host_monotonic_ns ()) {
    WaitOn (NULL, Deadline == UINT64_MAX ? UINT64_MAX - 1 : Deadline);
  }
}

static struct Thread *
FindThread (pthread_t Id)
{
  for (struct Thread *T = Threads; T < Threads + ThreadCount; T++) {
    if (T->State != Free && T->State != Preparing && T->Id == Id) {
      return T;
    }
  }
  return NULL;
}

static _Noreturn void
StartThread (void)
{
  pthread_exit (Current->Start (Current->Argument));
}

void
ctr_thread_pin_next_to_boot_core (void)
{
  Current->PinNextToBootCore = true;
}

int
pthread_create (pthread_t *Id, const pthread_attr_t *Attr,
                void *(*Start)(void *), void *Arg)
{
  GUARD_SCHEDULER;
  bool Pin = Current->PinNextToBootCore;
  Current->PinNextToBootCore = false;
  struct Thread *T = Threads + 1;
  while (T != Threads + ThreadCount && T->State != Free) {
    if (T != Current && T->State == Exited && T->Detached) {
      FreeThread (T);
      break;
    }
    T++;
  }
  if (T == Threads + ThreadCount || NextId == 0) {
    return EAGAIN;
  }
  unsigned Creator = CoreId ();
  unsigned Population[CoreCount] = { 0 };
  unsigned Assigned = Creator;
  for (struct Thread *Other = Threads; Other < Threads + ThreadCount; Other++) {
    if (Other->State == Runnable || Other->State == Running || Other->State == Waiting) {
      Population[Other->Core]++;
    }
  }
  for (unsigned Offset = 1; Offset < CoreCount; Offset++) {
    unsigned Cpu = (Creator + Offset) % CoreCount;
    if ((OnlineCores & (UINT32_C (1) << Cpu)) && Population[Cpu] < Population[Assigned]) {
      Assigned = Cpu;
    }
  }
  T->State = Preparing;
  T->Core = Pin ? Threads[0].Core : Assigned;
  T->Id = NextId++;
  ReleaseScheduler ();
  size_t Size = Attr != NULL && Attr->stacksize > 0 ? (size_t)Attr->stacksize : DefaultStack;
  T->Stack = malloc (Size);
  T->Reent = calloc (1, sizeof (*T->Reent));
  bool Allocated = T->Stack != NULL && T->Reent != NULL && InitTls (T);
  AcquireScheduler ();
  if (!Allocated) {
    FreeThread (T);
    return EAGAIN;
  }
  _REENT_INIT_PTR_ZEROED (T->Reent);
  T->Context.Sp = ((uintptr_t)T->Stack + Size) & ~(uintptr_t)7;
  T->Context.Lr = (uintptr_t)StartThread;
  T->State = Runnable;
  T->Start = Start;
  T->Argument = Arg;
  T->SignalMask = Current->SignalMask;
  T->Detached = Attr != NULL && Attr->detachstate == PTHREAD_CREATE_DETACHED;
  *Id = T->Id;
  __asm__ volatile ("sev" ::: "memory");
  return 0;
}

int
pthread_detach (pthread_t Id)
{
  GUARD_SCHEDULER;
  struct Thread *T = FindThread (Id);
  if (T == NULL) {
    return ESRCH;
  }
  if (T->Detached || T->JoinPending || T == Threads) {
    return EINVAL;
  }
  T->Detached = true;
  if (T != Current && T->State == Exited) {
    FreeThread (T);
  }
  return 0;
}

int
pthread_join (pthread_t Id, void **Result)
{
  GUARD_SCHEDULER;
  struct Thread *T = FindThread (Id);
  if (T == NULL) {
    return ESRCH;
  }
  if (T == Current) {
    return EDEADLK;
  }
  if (T->Detached || T->JoinPending || T == Threads) {
    return EINVAL;
  }
  T->JoinPending = true;
  while (T->State != Exited) {
    WaitOn (T, UINT64_MAX);
  }
  if (Result != NULL) {
    *Result = T->Result;
  }
  FreeThread (T);
  return 0;
}

pthread_t
pthread_self (void)
{
  unsigned Core = CoreId ();
  struct Thread *T = Cores[Core].Active;
  return T != NULL ? T->Id : Core + 1;
}

int
pthread_equal (pthread_t First, pthread_t Second)
{
  return First == Second;
}

_Noreturn void
pthread_exit (void *Result)
{
  while (Current->Cleanup != NULL) {
    _pthread_cleanup_pop (Current->Cleanup, 1);
  }
  GUARD_SCHEDULER;
  for (unsigned Pass = 0; Pass < 4; Pass++) {
    bool Destructed = false;
    for (unsigned Index = 0; Index < KeyCount; Index++) {
      if (Current->Keys[Index] != NULL && Keys[Index].Destructor != NULL) {
        void *Value = Current->Keys[Index];
        void (*Destroy)(void *) = Keys[Index].Destructor;
        Current->Keys[Index] = NULL;
        ReleaseScheduler ();
        Destroy (Value);
        AcquireScheduler ();
        Destructed = true;
      }
    }
    if (!Destructed) {
      break;
    }
  }
  Current->Result = Result;
  Current->State = Exited;
  Wake (Current, true);
  Schedule ();
  abort ();
}

void
_pthread_cleanup_push (struct _pthread_cleanup_context *Context,
                       void (*Destroy)(void *), void *Arg)
{
  Context->_routine = Destroy;
  Context->_arg = Arg;
  Context->_previous = Current->Cleanup;
  Current->Cleanup = Context;
}

void
_pthread_cleanup_pop (struct _pthread_cleanup_context *Context, int Invoke)
{
  Current->Cleanup = Context->_previous;
  if (Invoke) {
    Context->_routine (Context->_arg);
  }
}

int
pthread_attr_init (pthread_attr_t *Attr)
{
  *Attr = (pthread_attr_t){ .is_initialized = 1, .detachstate = PTHREAD_CREATE_JOINABLE,
                         .stacksize = DefaultStack, .inheritsched = PTHREAD_INHERIT_SCHED };
  return 0;
}

int
pthread_attr_destroy (pthread_attr_t *Attr)
{
  Attr->is_initialized = 0;
  return 0;
}

int
pthread_attr_setdetachstate (pthread_attr_t *Attr, int State)
{
  if (State != PTHREAD_CREATE_JOINABLE && State != PTHREAD_CREATE_DETACHED) {
    return EINVAL;
  }
  Attr->detachstate = State;
  return 0;
}

int
pthread_attr_setstacksize (pthread_attr_t *Attr, size_t Size)
{
  if (Size < 16384 || Size > INT_MAX) {
    return EINVAL;
  }
  Attr->stacksize = Size;
  return 0;
}

int
pthread_attr_setinheritsched (pthread_attr_t *Attr, int Policy)
{
  if (Policy != PTHREAD_INHERIT_SCHED && Policy != PTHREAD_EXPLICIT_SCHED) {
    return EINVAL;
  }
  Attr->inheritsched = Policy;
  return 0;
}

int
pthread_key_create (pthread_key_t *Key, void (*Destructor)(void *))
{
  GUARD_SCHEDULER;
  for (unsigned Index = 0; Index < KeyCount; Index++) {
    if (!Keys[Index].InUse) {
      Keys[Index] = (struct Key){ true, Destructor };
      *Key = Index;
      return 0;
    }
  }
  return EAGAIN;
}

int
pthread_key_delete (pthread_key_t Key)
{
  GUARD_SCHEDULER;
  if (Key >= KeyCount || !Keys[Key].InUse) {
    return EINVAL;
  }
  Keys[Key] = (struct Key){ 0 };
  for (struct Thread *T = Threads; T < Threads + ThreadCount; T++) {
    T->Keys[Key] = NULL;
  }
  return 0;
}

int
pthread_setspecific (pthread_key_t Key, const void *Value)
{
  GUARD_SCHEDULER;
  if (Key >= KeyCount || !Keys[Key].InUse) {
    return EINVAL;
  }
  Current->Keys[Key] = (void *)Value;
  return 0;
}

void *
pthread_getspecific (pthread_key_t Key)
{
  GUARD_SCHEDULER;
  return Key < KeyCount && Keys[Key].InUse ? Current->Keys[Key] : NULL;
}

static void
ResetOnce (void *Arg)
{
  GUARD_SCHEDULER;
  pthread_once_t *Once = Arg;
  Once->init_executed = 0;
  Wake (Once, true);
}

int
pthread_once (pthread_once_t *Once, void (*Init)(void))
{
  GUARD_SCHEDULER;
  while (Once->init_executed == 2) {
    WaitOn (Once, UINT64_MAX);
  }
  if (Once->init_executed == 0) {
    Once->init_executed = 2;
    pthread_cleanup_push (ResetOnce, Once);
    ReleaseScheduler ();
    Init ();
    AcquireScheduler ();
    pthread_cleanup_pop (0);
    Once->init_executed = 1;
    Wake (Once, true);
  }
  return 0;
}

int
pthread_sigmask (int How, const sigset_t *Set, sigset_t *Old)
{
  sigset_t Mask = Set != NULL ? *Set : 0;
  if (Old != NULL) {
    *Old = Current->SignalMask;
  }
  if (Set == NULL) {
    return 0;
  }
  switch (How) {
    case SIG_SETMASK: Current->SignalMask = Mask; break;
    case SIG_BLOCK: Current->SignalMask |= Mask; break;
    case SIG_UNBLOCK: Current->SignalMask &= ~Mask; break;
    default: return EINVAL;
  }
  return 0;
}

enum { MutexOwnerBits = 6, MutexCountInc = 1 << MutexOwnerBits };
#define MUTEX_OWNER (MutexCountInc - 1U)
#define MUTEX_RECURSIVE (UINT32_C(1) << 31)
#define MUTEX_ERRORCHECK (UINT32_C(1) << 30)
#define MUTEX_DEPTH (MUTEX_ERRORCHECK - MutexCountInc)

static unsigned
CurrentSlot (void)
{
  unsigned Core = CoreId ();
  struct Thread *T = Cores[Core].Active;
  return T == NULL || T == &Cores[Core].Idle ? Core + 1 :
         (unsigned)(T - Threads) + CoreCount + 1;
}

int
pthread_mutexattr_init (pthread_mutexattr_t *Attr)
{
  *Attr = (pthread_mutexattr_t){ .is_initialized = 1, .type = PTHREAD_MUTEX_DEFAULT };
  return 0;
}

int
pthread_mutexattr_destroy (pthread_mutexattr_t *Attr)
{
  Attr->is_initialized = 0;
  return 0;
}

int
pthread_mutexattr_settype (pthread_mutexattr_t *Attr, int Type)
{
  if (Type != PTHREAD_MUTEX_NORMAL && Type != PTHREAD_MUTEX_RECURSIVE &&
      Type != PTHREAD_MUTEX_ERRORCHECK && Type != PTHREAD_MUTEX_DEFAULT) {
    return EINVAL;
  }
  Attr->type = Type;
  return 0;
}

int
pthread_mutex_init (pthread_mutex_t *Mutex, const pthread_mutexattr_t *Attr)
{
  GUARD_SCHEDULER;
  *Mutex = 0;
  if (Attr != NULL) {
    if (Attr->type == PTHREAD_MUTEX_RECURSIVE) {
      *Mutex = MUTEX_RECURSIVE;
    } else if (Attr->type == PTHREAD_MUTEX_ERRORCHECK) {
      *Mutex = MUTEX_ERRORCHECK;
    }
  }
  return 0;
}

int
pthread_mutex_destroy (pthread_mutex_t *Mutex)
{
  GUARD_SCHEDULER;
  if (*Mutex != PTHREAD_MUTEX_INITIALIZER && (*Mutex & MUTEX_OWNER) != 0) {
    return EBUSY;
  }
  *Mutex = PTHREAD_MUTEX_INITIALIZER;
  return 0;
}

int
pthread_mutex_trylock (pthread_mutex_t *Mutex)
{
  GUARD_SCHEDULER;
  if (*Mutex == PTHREAD_MUTEX_INITIALIZER) {
    *Mutex = 0;
  }
  unsigned Owner = *Mutex & MUTEX_OWNER;
  if (Owner == 0) {
    *Mutex |= CurrentSlot () + MutexCountInc;
    return 0;
  }
  if (Owner != CurrentSlot () || (*Mutex & MUTEX_RECURSIVE) == 0) {
    return EBUSY;
  }
  if ((*Mutex & MUTEX_DEPTH) == MUTEX_DEPTH) {
    return EAGAIN;
  }
  *Mutex += MutexCountInc;
  return 0;
}

int
pthread_mutex_lock (pthread_mutex_t *Mutex)
{
  GUARD_SCHEDULER;
  int Error;
  while ((Error = pthread_mutex_trylock (Mutex)) == EBUSY) {
    if ((*Mutex & MUTEX_ERRORCHECK) && (*Mutex & MUTEX_OWNER) == CurrentSlot ()) {
      return EDEADLK;
    }
    WaitOn (Mutex, UINT64_MAX);
  }
  return Error;
}

int
pthread_mutex_unlock (pthread_mutex_t *Mutex)
{
  GUARD_SCHEDULER;
  if ((*Mutex & MUTEX_OWNER) != CurrentSlot ()) {
    return EPERM;
  }
  *Mutex -= MutexCountInc;
  if ((*Mutex & MUTEX_DEPTH) == 0) {
    *Mutex &= ~MUTEX_OWNER;
    Wake (Mutex, false);
  }
  return 0;
}

int
pthread_condattr_init (pthread_condattr_t *Attr)
{
  *Attr = (pthread_condattr_t){ .is_initialized = 1, .clock = CLOCK_REALTIME };
  return 0;
}

int
pthread_condattr_destroy (pthread_condattr_t *Attr)
{
  Attr->is_initialized = 0;
  return 0;
}

int
pthread_condattr_setclock (pthread_condattr_t *Attr, clockid_t Clock)
{
  if (Clock != CLOCK_REALTIME && Clock != CLOCK_MONOTONIC) {
    return EINVAL;
  }
  Attr->clock = Clock;
  return 0;
}

int
pthread_cond_init (pthread_cond_t *Cond, const pthread_condattr_t *Attr)
{
  GUARD_SCHEDULER;
  *Cond = Attr != NULL ? Attr->clock : CLOCK_REALTIME;
  return 0;
}

int
pthread_cond_destroy (pthread_cond_t *Cond)
{
  GUARD_SCHEDULER;
  for (struct Thread *T = Threads; T < Threads + ThreadCount; T++) {
    if (T->Channel == Cond) {
      return EBUSY;
    }
  }
  *Cond = PTHREAD_COND_INITIALIZER;
  return 0;
}

static int
CondWait (pthread_cond_t *Cond, pthread_mutex_t *Mutex, uint64_t Deadline)
{
  GUARD_SCHEDULER;
  int Error = pthread_mutex_unlock (Mutex);
  if (Error != 0) {
    return Error;
  }
  Error = WaitOn (Cond, Deadline);
  int LockError = pthread_mutex_lock (Mutex);
  return LockError != 0 ? LockError : Error;
}

int
pthread_cond_wait (pthread_cond_t *Cond, pthread_mutex_t *Mutex)
{
  return CondWait (Cond, Mutex, UINT64_MAX);
}

static int
DeadlineFromTime (clockid_t Clock, const struct timespec *Time, uint64_t *Result)
{
  if (Time->tv_nsec < 0 || Time->tv_nsec >= SecondNs) {
    return EINVAL;
  }
  struct timespec Now;
  if (clock_gettime (Clock, &Now) != 0) {
    return errno;
  }
  uint64_t Deadline = ctr_host_monotonic_ns ();
  if (Time->tv_sec > Now.tv_sec ||
      (Time->tv_sec == Now.tv_sec && Time->tv_nsec > Now.tv_nsec)) {
    uint64_t Seconds = Time->tv_sec - (uint64_t)Now.tv_sec;
    long Ns = Time->tv_nsec - Now.tv_nsec;
    if (Ns < 0) {
      Seconds--;
      Ns += SecondNs;
    }
    uint64_t Limit = UINT64_MAX - 1 - Deadline;
    if ((uint64_t)Ns > Limit || Seconds > (Limit - (uint64_t)Ns) / SecondNs) {
      Deadline = UINT64_MAX - 1;
    } else {
      Deadline += Seconds * SecondNs + Ns;
    }
  }
  *Result = Deadline;
  return 0;
}

int
pthread_cond_timedwait (pthread_cond_t *Cond, pthread_mutex_t *Mutex,
                        const struct timespec *Time)
{
  GUARD_SCHEDULER;
  uint64_t Deadline;
  clockid_t Clock = *Cond == PTHREAD_COND_INITIALIZER ? CLOCK_REALTIME : (clockid_t)*Cond;
  int Error = DeadlineFromTime (Clock, Time, &Deadline);
  return Error == 0 ? CondWait (Cond, Mutex, Deadline) : Error;
}

int
pthread_cond_signal (pthread_cond_t *Cond)
{
  GUARD_SCHEDULER;
  Wake (Cond, false);
  return 0;
}

int
pthread_cond_broadcast (pthread_cond_t *Cond)
{
  GUARD_SCHEDULER;
  Wake (Cond, true);
  return 0;
}

#define RWLOCK_WRITER (UINT32_C(1) << 31)

int
pthread_rwlock_init (pthread_rwlock_t *Lock, const pthread_rwlockattr_t *Attr)
{
  GUARD_SCHEDULER;
  (void)Attr;
  *Lock = 0;
  return 0;
}

int
pthread_rwlock_destroy (pthread_rwlock_t *Lock)
{
  GUARD_SCHEDULER;
  if (*Lock != 0 && *Lock != PTHREAD_RWLOCK_INITIALIZER) {
    return EBUSY;
  }
  *Lock = PTHREAD_RWLOCK_INITIALIZER;
  return 0;
}

int
pthread_rwlock_tryrdlock (pthread_rwlock_t *Lock)
{
  GUARD_SCHEDULER;
  if (*Lock == PTHREAD_RWLOCK_INITIALIZER) {
    *Lock = 0;
  }
  if (*Lock & RWLOCK_WRITER) {
    return EBUSY;
  }
  if (*Lock == RWLOCK_WRITER - 1) {
    return EAGAIN;
  }
  (*Lock)++;
  return 0;
}

int
pthread_rwlock_rdlock (pthread_rwlock_t *Lock)
{
  GUARD_SCHEDULER;
  int Error;
  while ((Error = pthread_rwlock_tryrdlock (Lock)) == EBUSY) {
    WaitOn (Lock, UINT64_MAX);
  }
  return Error;
}

int
pthread_rwlock_trywrlock (pthread_rwlock_t *Lock)
{
  GUARD_SCHEDULER;
  if (*Lock != 0 && *Lock != PTHREAD_RWLOCK_INITIALIZER) {
    return EBUSY;
  }
  *Lock = RWLOCK_WRITER | CurrentSlot ();
  return 0;
}

int
pthread_rwlock_wrlock (pthread_rwlock_t *Lock)
{
  GUARD_SCHEDULER;
  int Error;
  while ((Error = pthread_rwlock_trywrlock (Lock)) == EBUSY) {
    if (*Lock == (RWLOCK_WRITER | CurrentSlot ())) {
      return EDEADLK;
    }
    WaitOn (Lock, UINT64_MAX);
  }
  return Error;
}

int
pthread_rwlock_unlock (pthread_rwlock_t *Lock)
{
  GUARD_SCHEDULER;
  if (*Lock & RWLOCK_WRITER) {
    if (*Lock != (RWLOCK_WRITER | CurrentSlot ())) {
      return EPERM;
    }
    *Lock = 0;
  } else if (*Lock != 0) {
    (*Lock)--;
  } else {
    return EPERM;
  }
  if (*Lock == 0) {
    Wake (Lock, true);
  }
  return 0;
}

int
sem_init (sem_t *Sem, int ProcessShared, unsigned Value)
{
  if (ProcessShared != 0 || Value > SEM_VALUE_MAX) {
    errno = ProcessShared != 0 ? ENOTSUP : EINVAL;
    return -1;
  }
  *Sem = Value;
  return 0;
}

int
sem_destroy (sem_t *Sem)
{
  GUARD_SCHEDULER;
  for (struct Thread *T = Threads; T < Threads + ThreadCount; T++) {
    if (T->Channel == Sem) {
      errno = EBUSY;
      return -1;
    }
  }
  *Sem = 0;
  return 0;
}

static int
SemWait (sem_t *Sem, uint64_t Deadline)
{
  while (*Sem == 0) {
    int Error = WaitOn (Sem, Deadline);
    if (Error != 0) {
      errno = Error;
      return -1;
    }
  }
  (*Sem)--;
  return 0;
}

int
sem_wait (sem_t *Sem)
{
  GUARD_SCHEDULER;
  return SemWait (Sem, UINT64_MAX);
}

int
sem_trywait (sem_t *Sem)
{
  GUARD_SCHEDULER;
  if (*Sem == 0) {
    errno = EAGAIN;
    return -1;
  }
  (*Sem)--;
  return 0;
}

int
sem_timedwait (sem_t *Sem, const struct timespec *Time)
{
  GUARD_SCHEDULER;
  uint64_t Deadline = UINT64_MAX;
  if (*Sem == 0) {
    int Error = DeadlineFromTime (CLOCK_REALTIME, Time, &Deadline);
    if (Error != 0) {
      errno = Error;
      return -1;
    }
  }
  return SemWait (Sem, Deadline);
}

int
sem_post (sem_t *Sem)
{
  GUARD_SCHEDULER;
  if (*Sem == SEM_VALUE_MAX) {
    errno = EOVERFLOW;
    return -1;
  }
  (*Sem)++;
  Wake (Sem, false);
  return 0;
}

int
sem_getvalue (sem_t *Sem, int *Value)
{
  GUARD_SCHEDULER;
  *Value = *Sem;
  return 0;
}
