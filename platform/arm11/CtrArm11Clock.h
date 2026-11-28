/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_ARM11_CLOCK_H
#define CTR_ARM11_CLOCK_H

#include <stdint.h>

enum {
  CtrSocInfo = 0x10140ffc,
  CtrSocMode = 0x10141300,
  CtrSocInfoLgr1 = 1U << 1,
  CtrSocModeCurrentShift = 16,
  CtrSocModeMask = 7,
  CtrMode268MhzOld = 0,
  CtrMode268MhzLgr2 = 1,
  CtrMode268MhzLgr1 = 2,
  CtrMode536Mhz = 3,
  CtrMode804Mhz = 5,
  CtrMode804MhzAlias = 7,

  CtrWatchdogHz = 134055928,
  CtrWatchdogPrescalerShift = 8,
  CtrWatchdogControlMask = 0x0000ff0f,
  CtrWatchdogEnableAutoReload = 0x03,
};

#define CTR_WATCHDOG_LOAD    (*(volatile uint32_t *)0x17e00620U)
#define CTR_WATCHDOG_COUNTER (*(volatile uint32_t *)0x17e00624U)
#define CTR_WATCHDOG_CONTROL (*(volatile uint32_t *)0x17e00628U)
#define CTR_WATCHDOG_DISABLE (*(volatile uint32_t *)0x17e00634U)

static inline unsigned
ctr_arm11_current_mode (uint32_t SocMode)
{
  return (SocMode >> CtrSocModeCurrentShift) & CtrSocModeMask;
}

static inline unsigned
ctr_arm11_clock_mode (void)
{
  if ((*(const volatile uint16_t *)CtrSocInfo & CtrSocInfoLgr1) == 0) {
    return CtrMode268MhzOld;
  }
  return ctr_arm11_current_mode (*(const volatile uint32_t *)CtrSocMode);
}

static inline uint32_t
ctr_arm11_watchdog_control (unsigned Mode)
{
  /* Prescale half the CPU clock to 134 MHz in all supported modes. */
  unsigned Prescaler = 0;
  switch (Mode) {
    case CtrMode804Mhz:
    case CtrMode804MhzAlias:
      Prescaler = 2;
      break;
    case CtrMode536Mhz:
      Prescaler = 1;
      break;
  }
  return CtrWatchdogEnableAutoReload | (Prescaler << CtrWatchdogPrescalerShift);
}

static inline void
ctr_arm11_watchdog_start (uint32_t Control)
{
  CTR_WATCHDOG_DISABLE = 0x12345678U;
  CTR_WATCHDOG_DISABLE = 0x87654321U;
  CTR_WATCHDOG_CONTROL = 0;
  CTR_WATCHDOG_LOAD = UINT32_MAX;
  CTR_WATCHDOG_CONTROL = Control;
}

static inline void
ctr_arm11_watchdog_init (void)
{
  uint32_t Control = ctr_arm11_watchdog_control (ctr_arm11_clock_mode ());
  if ((CTR_WATCHDOG_CONTROL & CtrWatchdogControlMask) != Control ||
      CTR_WATCHDOG_LOAD != UINT32_MAX) {
    ctr_arm11_watchdog_start (Control);
  }
}

#endif
