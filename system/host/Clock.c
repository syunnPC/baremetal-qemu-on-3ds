/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <CtrArm11Clock.h>

#include <errno.h>
#include <stdbool.h>
#include <sys/time.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#include "Host.h"
#include "Lock.h"
#include "Thread.h"

enum { NanosecondsPerSecond = 1000000000 };

#define SCU_CONTROL       (*(const volatile uint32_t *)0x17e00000U)
#define WATCHDOG_ALIAS    0x17e00724U
#define WATCHDOG_STRIDE   0x100U

static struct CtrHostLock ClockLock;
static uint64_t Ticks;
static uint32_t Previous;
static unsigned BootCore;
static uint64_t EpochSeconds;

unsigned
ctr_host_core_id (void)
{
  unsigned Id;
  __asm__ volatile ("mrc p15, 0, %0, c0, c0, 5" : "=r" (Id));
  return Id & 0xfU;
}

bool
ctr_host_clock_accessible (void)
{
  unsigned Core = ctr_host_core_id ();
  if (Core == BootCore) {
    return true;
  }
  if (Core >= 4 || (SCU_CONTROL & (1U << (9 + Core))) == 0) {
    return false;
  }

  const volatile uint32_t *Counter = (const volatile uint32_t *)
    (WATCHDOG_ALIAS + BootCore * WATCHDOG_STRIDE);
  uint32_t First = *Counter;
  for (unsigned Read = 0; Read < 256; ++Read) {
    if (*Counter != First) {
      return true;
    }
  }
  return false;
}

uint32_t
ctr_host_watchdog_counter (void)
{
  if (ctr_host_core_id () == BootCore) {
    return CTR_WATCHDOG_COUNTER;
  }
  return *(const volatile uint32_t *)(WATCHDOG_ALIAS + BootCore * WATCHDOG_STRIDE);
}

void
ctr_host_clock_init (void)
{
  ctr_arm11_watchdog_init ();
  BootCore = ctr_host_core_id ();
  Previous = CTR_WATCHDOG_COUNTER;
  Ticks = 0;
}

static void
SampleLocked (void)
{
  uint32_t Counter = ctr_host_watchdog_counter ();
  Ticks += (uint32_t)(Previous - Counter);
  Previous = Counter;
}

void
ctr_host_clock_sample (void)
{
  ctr_host_lock (&ClockLock);
  SampleLocked ();
  ctr_host_unlock (&ClockLock);
}

static uint64_t
ClockLocked (void)
{
  SampleLocked ();
  uint64_t Seconds = Ticks / CtrWatchdogHz;
  uint64_t Remainder = Ticks % CtrWatchdogHz;
  return Seconds * NanosecondsPerSecond + Remainder * NanosecondsPerSecond / CtrWatchdogHz;
}

uint64_t
ctr_host_monotonic_ns (void)
{
  ctr_host_lock (&ClockLock);
  uint64_t Ns = ClockLocked ();
  ctr_host_unlock (&ClockLock);
  return Ns;
}

void
ctr_host_set_rtc (uint64_t UnixSeconds)
{
  ctr_host_lock (&ClockLock);
  EpochSeconds = UnixSeconds;
  ctr_host_unlock (&ClockLock);
}

int
clock_gettime (clockid_t Clock, struct timespec *Time)
{
  if (Clock != CLOCK_MONOTONIC && Clock != CLOCK_REALTIME) {
    errno = EINVAL;
    return -1;
  }

  ctr_host_lock (&ClockLock);
  uint64_t Ns = ClockLocked ();
  uint64_t Epoch = EpochSeconds;
  ctr_host_unlock (&ClockLock);

  uint64_t Seconds = Ns / NanosecondsPerSecond;
  if (Clock == CLOCK_REALTIME) {
    if (Seconds > UINT64_MAX - Epoch) {
      errno = EOVERFLOW;
      return -1;
    }
    Seconds += Epoch;
  }

  if (Seconds > (sizeof (time_t) == 4 ? INT32_MAX : INT64_MAX)) {
    errno = EOVERFLOW;
    return -1;
  }
  Time->tv_sec = Seconds;
  Time->tv_nsec = Ns % NanosecondsPerSecond;
  return 0;
}

int
_gettimeofday (struct timeval *Time, void *Timezone)
{
  struct timespec Now;
  if (Timezone != NULL) {
    errno = EINVAL;
    return -1;
  }
  if (clock_gettime (CLOCK_REALTIME, &Now) < 0) {
    return -1;
  }
  Time->tv_sec = Now.tv_sec;
  Time->tv_usec = Now.tv_nsec / 1000;
  return 0;
}

int
nanosleep (const struct timespec *Time, struct timespec *Remaining)
{
  if (Time->tv_sec < 0 || Time->tv_nsec < 0 ||
      Time->tv_nsec >= NanosecondsPerSecond ||
      (uint64_t)Time->tv_sec > (UINT64_MAX - Time->tv_nsec) / NanosecondsPerSecond) {
    errno = EINVAL;
    return -1;
  }

  uint64_t Duration = (uint64_t)Time->tv_sec * NanosecondsPerSecond + Time->tv_nsec;
  uint64_t Start = ctr_host_monotonic_ns ();
  if (Duration > UINT64_MAX - Start) {
    errno = EINVAL;
    return -1;
  }
  ctr_thread_sleep_until (Start + Duration);
  if (Remaining != NULL) {
    *Remaining = (struct timespec){ 0 };
  }
  return 0;
}

unsigned
sleep (unsigned Seconds)
{
  const struct timespec Time = { .tv_sec = Seconds };
  return nanosleep (&Time, NULL) == 0 ? 0 : Seconds;
}

int
usleep (useconds_t Microseconds)
{
  const struct timespec Time = {
    .tv_sec = Microseconds / 1000000,
    .tv_nsec = Microseconds % 1000000 * 1000
  };
  return nanosleep (&Time, NULL);
}

clock_t
_times (struct tms *Times)
{
  (void)Times;
  errno = ENOTSUP;
  return (clock_t)-1;
}
