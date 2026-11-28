/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>

#include "Boot.h"
#include "CtrMpHandoff.h"
#include "Display.h"
#include "Host.h"
#include "Thread.h"
#include "diagnostic.h"

#define RESULT (*(volatile uint32_t *)0x00900000U)
#define CHECK(Condition, Code) do { if (!(Condition)) _exit (Code); } while (0)

enum {
  CountPerCore = 4096,
  SecondaryCount = __builtin_popcount (TEST_ONLINE_MASK & ~1U),
  WorkerCount = SecondaryCount != 0 ? SecondaryCount : 1,
  Mib = 1U << 20,
  TcgSize = 4 * Mib,
  UpperSize = CTR_HOST_HIGH_FCRAM_END - CTR_HOST_HIGH_FCRAM_BASE,
};

static __thread int Initial = 81;
static _Alignas (64) __thread int Zero;
static pthread_mutex_t Gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t Cond = PTHREAD_COND_INITIALIZER;
static pthread_once_t Once = PTHREAD_ONCE_INIT;
static pthread_key_t Key;
static sem_t Start;
static unsigned WaitingWorkers;
static bool MayExit;
static int OnceCount;
static int Destructed;
static uint32_t Ticks;
static uint32_t StartCount;
static uint32_t FinishedCount;
static uint32_t Counter;
static uint32_t *Upper;
static unsigned UpperBytes;

struct CodeTrial {
  uint32_t *Writable;
  uint32_t (*Execute) (void);
};

_Noreturn void CtrTcgHalt (void);
extern uint32_t CtrArm11PageTable[4096];

_Noreturn void
_exit (int Status)
{
  RESULT = 0xd6000000U | (uint32_t)Status;
  CtrTcgHalt ();
}

int _getpid (void) { return 1; }
int _kill (int Pid, int Signal) { (void)Pid; (void)Signal; return -1; }
int _close (int Fd) { (void)Fd; return 0; }
int _isatty (int Fd) { (void)Fd; return 1; }
int _lseek (int Fd, int Offset, int Mode) { (void)Fd; (void)Offset; (void)Mode; return 0; }
int _fstat (int Fd, struct stat *Stat) { (void)Fd; Stat->st_mode = S_IFCHR; return 0; }
int _read (int Fd, void *Bytes, size_t Size) { (void)Fd; (void)Bytes; (void)Size; return 0; }
int _write (int Fd, const void *Bytes, size_t Size) { (void)Fd; (void)Bytes; return Size; }

uint64_t
ctr_host_monotonic_ns (void)
{
  return (uint64_t)__atomic_add_fetch (&Ticks, 1, __ATOMIC_RELAXED) * 200U;
}

bool
ctr_host_clock_accessible (void)
{
  return true;
}

int
clock_gettime (clockid_t Clock, struct timespec *Time)
{
  (void)Clock;
  uint64_t Ns = ctr_host_monotonic_ns ();
  Time->tv_sec = Ns / 1000000000U;
  Time->tv_nsec = Ns % 1000000000U;
  return 0;
}

unsigned
ctr_host_core_id (void)
{
  unsigned Id;
  __asm__ ("mrc p15, 0, %0, c0, c0, 5" : "=r" (Id));
  return Id & 3;
}

static void
CountOperations (void)
{
  for (unsigned Index = 0; Index < CountPerCore; Index++) {
    __atomic_fetch_add (&Counter, 1, __ATOMIC_RELAXED);
  }
}

static void
DestroyKey (void *Value)
{
  CHECK (Value == (void *)8, 18);
  __atomic_fetch_add (&Destructed, 1, __ATOMIC_RELAXED);
}

static void
InitOnce (void)
{
  OnceCount++;
  sched_yield ();
}

static void *
RunCode (void *Arg)
{
  struct CodeTrial *Code = Arg;

  CHECK (ctr_host_core_id () == 0, 44);
  CHECK (Code->Execute () == 41, 45);
  Code->Writable[0] = 0xe3a0002a; /* mov r0, #42 */
  ctr_host_sync_code_alias ((uintptr_t)Code->Execute, (uintptr_t)Code->Writable, 8);
  CHECK (Code->Execute () == 42, 46);
  return NULL;
}

static void
CheckFragmentation (uint32_t *Code)
{
  const size_t Page = 4096;
  const size_t Alignment = 64 * 1024;
  uint8_t *First = ctr_host_alloc_anon_ram (Page, Page);
  uint8_t *Aligned = ctr_host_alloc_anon_ram (Page, Alignment);

  CHECK (First && Aligned && ((uintptr_t)Aligned % Alignment) == 0, 63);
  CHECK ((uintptr_t)First == (uintptr_t)Upper + UpperBytes, 64);
  CHECK (Aligned == First + Alignment, 65);
  uint8_t *Gap = ctr_host_alloc_anon_ram (Alignment - Page, Page);
  CHECK (Gap == First + Page, 66);
  *First = 0x27;
  *Gap = 0x53;
  *Aligned = 0xa9;
  ctr_host_free_pages (Gap);
  ctr_host_free_pages (Aligned);
  uint8_t *Joined = ctr_host_alloc_anon_ram (Alignment, Page);
  CHECK (Joined == Gap && *Joined == 0 && Joined[Alignment - Page] == 0, 67);
  CHECK (*First == 0x27, 68);
  ctr_host_free_pages (First);
  ctr_host_free_pages (Joined);

  size_t Largest = (uintptr_t)Code - (uintptr_t)First;
  CHECK (ctr_host_alloc_anon_ram (Largest + Page, Page) == NULL, 69);
  uint8_t *Whole = ctr_host_alloc_anon_ram (Largest, Page);
  CHECK (Whole == First && *Whole == 0 && Whole[Largest - 1] == 0, 70);
  ctr_host_free_pages (Whole);
}

static void
CheckUpperLayout (void)
{
  CHECK (ctr_host_high_fcram_ready () == (TEST_FCRAM_LAYOUT != 0), 41);
  for (uint32_t Address = CTR_HOST_HIGH_FCRAM_BASE;
       Address < CTR_HOST_HIGH_FCRAM_END; Address += Mib) {
    uint32_t Expected = TEST_FCRAM_LAYOUT ? Address | 0x1141e : 0;
    CHECK (CtrArm11PageTable[Address >> 20] == Expected, 42);
  }
  CHECK (CtrArm11PageTable[CTR_HOST_HIGH_FCRAM_END >> 20] == 0, 43);
  CHECK (ctr_host_alloc_machine_ram (UpperSize + Mib, 4096) == NULL, 47);

  void *Exec;
  CHECK (ctr_host_alloc_tcg (TcgSize, 4096, &Exec) == NULL, 48);
  if (!TEST_FCRAM_LAYOUT) {
    ctr_host_reserve_machine_ram (32 * Mib);
    CHECK (ctr_host_alloc_machine_ram (32 * Mib, 4096) == NULL, 49);
    CHECK (ctr_host_alloc_anon_ram (Mib, 4096) == NULL, 62);
    return;
  }

  ctr_host_reserve_machine_ram (UINT64_C (0x100000000) + 32 * Mib);
  CHECK (ctr_host_alloc_machine_ram (32 * Mib, 4096) == NULL, 74);
  UpperBytes = TEST_FCRAM_LAYOUT == 1 ? 32 * Mib :
               TEST_FCRAM_LAYOUT == 2 ? UpperSize : UpperSize - Mib;
  ctr_host_reserve_machine_ram (UpperBytes);

  /* Reserve guest RAM before allocating TCG code. */
  uint32_t *Code = ctr_host_alloc_tcg (TcgSize, 4096, &Exec);
  CHECK ((Code != NULL) == (TEST_FCRAM_LAYOUT == 1), 52);
  Upper = ctr_host_alloc_machine_ram (UpperBytes, 4096);
  CHECK ((uintptr_t)Upper == CTR_HOST_HIGH_FCRAM_BASE, 50);
  CHECK (Upper[0] == 0 && Upper[UpperBytes / 4 - 1] == 0, 51);
  Upper[0] = 0xa117ccab;
  Upper[UpperBytes / 4 - 1] = 0xb228ddbc;

  if (TEST_FCRAM_LAYOUT == 1) {
    CHECK ((uintptr_t)Code == CTR_HOST_HIGH_FCRAM_END - TcgSize &&
           (uintptr_t)Code >= CTR_HOST_HIGH_FCRAM_BASE + UpperBytes, 53);
    CHECK ((uintptr_t)Exec == CTR_HOST_HIGH_FCRAM_EXEC_BASE +
                             (uintptr_t)Code - CTR_HOST_HIGH_FCRAM_BASE, 54);
    uint32_t WriteSection = (uintptr_t)Code >> 20;
    uint32_t ExecSection = (uintptr_t)Exec >> 20;
    for (unsigned Offset = 0; Offset < TcgSize / Mib; ++Offset) {
      uint32_t Identity = CtrArm11PageTable[WriteSection + Offset];
      uint32_t Alias = CtrArm11PageTable[ExecSection + Offset];
      CHECK ((Identity & (1U << 4)) != 0 &&
             (Alias & (1U << 4)) == 0 &&
             (Alias & (1U << 15)) != 0 &&
             (Identity >> 20) == (Alias >> 20), 55);
    }
    CHECK (CtrArm11PageTable[ExecSection - 1] == 0 &&
           CtrArm11PageTable[ExecSection + TcgSize / Mib] == 0, 56);
    CheckFragmentation (Code);
  } else {
    Code = ctr_host_alloc_pages (TcgSize, 4096);
    CHECK (Code && (uintptr_t)Code < CTR_HOST_HIGH_FCRAM_BASE, 57);
    Exec = Code;
    void *Last = ctr_host_alloc_anon_ram (Mib, 4096);
    if (TEST_FCRAM_LAYOUT == 2) {
      CHECK (Last == NULL, 71);
    } else {
      CHECK ((uintptr_t)Last == CTR_HOST_HIGH_FCRAM_END - Mib, 72);
      CHECK (ctr_host_alloc_anon_ram (4096, 4096) == NULL, 73);
      ctr_host_free_pages (Last);
    }
  }

  Code[0] = 0xe3a00029; /* mov r0, #41 */
  Code[1] = 0xe12fff1e; /* bx lr */
  ctr_host_sync_code_alias ((uintptr_t)Exec, (uintptr_t)Code, 8);
  struct CodeTrial Trial = { Code, (uint32_t (*) (void))Exec };
  pthread_t Cpu;
  ctr_thread_pin_next_to_boot_core ();
  CHECK (pthread_create (&Cpu, NULL, RunCode, &Trial) == 0, 58);
  CHECK (pthread_join (Cpu, NULL) == 0, 59);
  CHECK (Upper[0] == 0xa117ccab && Upper[UpperBytes / 4 - 1] == 0xb228ddbc, 60);
  ctr_host_free_pages (Code);
  if (TEST_FCRAM_LAYOUT == 1) {
    CHECK (CtrArm11PageTable[(uintptr_t)Exec >> 20] == 0, 75);
    uint32_t *Again = ctr_host_alloc_tcg (TcgSize, 4096, &Exec);
    CHECK (Again == Code && Again[0] == 0 && Again[TcgSize / 4 - 1] == 0, 76);
    ctr_host_free_pages (Again);
  }
}

static void *
Worker (void *Arg)
{
  CHECK (ctr_host_core_id () == (uintptr_t)Arg, 25);
  if (TEST_FCRAM_LAYOUT != 0) {
    CHECK (Upper[0] == 0xa117ccab && Upper[UpperBytes / 4 - 1] == 0xb228ddbc, 61);
  }
  CHECK (Initial == 81 && Zero == 0 && errno == 0, 1);
  CHECK (((uintptr_t)&Zero & 63) == 0, 29);
  Initial = 37;
  Zero = 52;
  errno = ENOENT;
  CHECK (pthread_setspecific (Key, (void *)8) == 0, 2);
  CHECK (sem_wait (&Start) == 0, 32);
  if (SecondaryCount != 0) {
    while (!__atomic_load_n (&StartCount, __ATOMIC_ACQUIRE)) {
    }
    CountOperations ();
    __atomic_fetch_add (&FinishedCount, 1, __ATOMIC_ACQ_REL);
  }
  CHECK (pthread_mutex_lock (&Gate) == 0, 3);
  __atomic_fetch_add (&WaitingWorkers, 1, __ATOMIC_RELEASE);
  while (!MayExit) {
    CHECK (pthread_cond_wait (&Cond, &Gate) == 0, 4);
  }
  CHECK (pthread_mutex_unlock (&Gate) == 0, 5);
  CHECK (pthread_once (&Once, InitOnce) == 0, 6);
  CHECK (Initial == 37 && Zero == 52 && errno == ENOENT, 7);
  CHECK (pthread_getspecific (Key) == (void *)8, 8);
  return (void *)9;
}

void ctr_display_init (void) {}
void ctrboot_diag_reset (void) {}
void ctrboot_diag_progress (const char *Text) { (void)Text; }
void ctr_host_init (void) {}
void ctr_host_file_events_init (void) {}

void
ctr_qemu_boot (void)
{
  CHECK (ctr_host_core_id () == 0, 26);
  CHECK (ctr_thread_online_cores () == TEST_ONLINE_MASK, 27);
  uint32_t Sctlr;
  __asm__ volatile ("mrc p15, 0, %0, c1, c0, 0" : "=r" (Sctlr));
  CHECK ((Sctlr & 0x1005) == 0x1005, 68);
  CheckUpperLayout ();
  CHECK (Initial == 81 && Zero == 0, 12);
  CHECK (((uintptr_t)&Zero & 63) == 0, 30);
  Initial = 58;
  Zero = 100;
  errno = EINVAL;
  CHECK (pthread_key_create (&Key, DestroyKey) == 0, 9);
  CHECK (sem_init (&Start, 0, 0) == 0, 33);
  pthread_t Threads[WorkerCount];
  uint32_t WorkerCores = SecondaryCount != 0 ? TEST_ONLINE_MASK & ~1U : 1U;
  for (unsigned Index = 0; Index < WorkerCount; Index++) {
    uintptr_t ExpectedCore = __builtin_ctz (WorkerCores);
    WorkerCores &= WorkerCores - 1;
    CHECK (pthread_create (&Threads[Index], NULL, Worker, (void *)ExpectedCore) == 0, 10);
  }
  sched_yield ();
  for (unsigned Index = 0; Index < WorkerCount; Index++) {
    CHECK (sem_post (&Start) == 0, 34);
  }
  if (SecondaryCount != 0) {
    __atomic_store_n (&StartCount, 1, __ATOMIC_RELEASE);
    CountOperations ();
    while (__atomic_load_n (&FinishedCount, __ATOMIC_ACQUIRE) != WorkerCount) {
    }
    CHECK (__atomic_load_n (&Counter, __ATOMIC_RELAXED) == CountPerCore * (SecondaryCount + 1), 31);
  }
  while (__atomic_load_n (&WaitingWorkers, __ATOMIC_ACQUIRE) != WorkerCount) {
    sched_yield ();
  }
  CHECK (Initial == 58 && Zero == 100 && errno == EINVAL, 11);
  CHECK (pthread_mutex_lock (&Gate) == 0, 14);
  MayExit = true;
  CHECK (pthread_cond_broadcast (&Cond) == 0, 15);
  CHECK (pthread_mutex_unlock (&Gate) == 0, 16);
  CHECK (pthread_once (&Once, InitOnce) == 0, 17);
  for (unsigned Index = 0; Index < WorkerCount; Index++) {
    void *ThreadResult;
    CHECK (pthread_join (Threads[Index], &ThreadResult) == 0 && ThreadResult == (void *)9, 19);
  }
  CHECK (OnceCount == 1 && Destructed == WorkerCount, 20);
  CHECK (sem_destroy (&Start) == 0, 35);
  struct timespec Deadline;
  CHECK (clock_gettime (CLOCK_REALTIME, &Deadline) == 0, 21);
  Deadline.tv_nsec += 50000;
  if (Deadline.tv_nsec >= 1000000000) {
    Deadline.tv_nsec -= 1000000000;
    Deadline.tv_sec++;
  }
  CHECK (pthread_mutex_lock (&Gate) == 0, 22);
  CHECK (pthread_cond_timedwait (&Cond, &Gate, &Deadline) == ETIMEDOUT, 23);
  CHECK (pthread_mutex_unlock (&Gate) == 0, 24);
  volatile uint32_t *Handoff = (volatile uint32_t *)CTR_MP_MAILBOX;
  for (unsigned Core = 1; Core < CTR_MP_HANDOFF_CORE_COUNT; Core++) {
    if ((TEST_LATE_MASK & (1U << Core)) != 0) {
      while (Handoff[CTR_MP_HANDOFF_PARKED_OFFSET / 4 + Core] != 1) {
        sched_yield ();
      }
    }
  }
  CHECK (ctr_thread_online_cores () == TEST_ONLINE_MASK, 28);
  _exit (0);
}
