/** @file
  SPDX-License-Identifier: GPL-2.0-or-later
**/

#ifndef CTR_MP_HANDOFF_H
#define CTR_MP_HANDOFF_H

#define CTR_MP_HANDOFF_ADDRESS        0x1FFEF240
#define CTR_MP_HANDOFF_MAGIC          0x4354524D
#define CTR_MP_HANDOFF_MAGIC_OFFSET   0
#define CTR_MP_HANDOFF_RELEASE_OFFSET 4
#define CTR_MP_HANDOFF_PARKED_OFFSET  8
#define CTR_MP_HANDOFF_CORE_COUNT     4
#define CTR_MP_HANDOFF_SIZE           24

#define CTR_MP_DIAG_ADDRESS             (CTR_MP_HANDOFF_ADDRESS + CTR_MP_HANDOFF_SIZE)
#define CTR_MP_DIAG_VERSION             2
#define CTR_MP_DIAG_VERSION_OFFSET      0
#define CTR_MP_DIAG_FLAGS_OFFSET        4
#define CTR_MP_DIAG_SOCINFO_OFFSET      8
#define CTR_MP_DIAG_SCU_CONFIG_OFFSET   12
#define CTR_MP_DIAG_SCU_STATUS_OFFSET   16
/* Low halfword before configuration, high halfword on completion. */
#define CTR_MP_DIAG_SOCMODE_OFFSET      20
#define CTR_MP_DIAG_LGR_CNT_OFFSET      24
/* Low three bytes hold readbacks before setup, after request and after waiting. */
#define CTR_MP_DIAG_OVERLAY_OFFSET      28
#define CTR_MP_DIAG_CPU2_CONTROL_OFFSET 32
#define CTR_MP_DIAG_CPU3_CONTROL_OFFSET 36
#define CTR_MP_DIAG_SIZE                40

#define CTR_MP_DIAG_LGR1                (1 << 0)
#define CTR_MP_DIAG_FOUR_CORES          (1 << 1)
#define CTR_MP_DIAG_OVERLAY_FREE        (1 << 2)
#define CTR_MP_DIAG_WRAM_READY          (1 << 3)
#define CTR_MP_DIAG_CLOCK_READY         (1 << 4)
#define CTR_MP_DIAG_OVERLAY_READY       (1 << 5)
#define CTR_MP_DIAG_CORE2_REQUESTED     (1 << 6)
#define CTR_MP_DIAG_CORE3_REQUESTED     (1 << 7)
#define CTR_MP_DIAG_CORE2_PARKED        (1 << 8)
#define CTR_MP_DIAG_CORE3_PARKED        (1 << 9)
#define CTR_MP_DIAG_FAST_CLOCK_READY    (1 << 10)
#define CTR_MP_DIAG_SCU_NORMAL          (1 << 11)
#define CTR_MP_DIAG_TIMER_ENABLED       (1 << 12)
#define CTR_MP_DIAG_TIMER_PENDING       (1 << 13)
#define CTR_MP_DIAG_WATCHDOG_USED       (1 << 14)
#define CTR_MP_DIAG_WATCHDOG_UNAVAILABLE (1 << 15)
#define CTR_MP_DIAG_CLOCK_REQUESTED     (1 << 16)
#define CTR_MP_DIAG_CLOCK_ACK           (1 << 17)
#define CTR_MP_DIAG_CLOCK_TIMEOUT       (1 << 18)
#define CTR_MP_DIAG_CLOCK_POLL_LIMIT    (1 << 19)
#define CTR_MP_DIAG_CLOCK_IRQ_PENDING   (1 << 20)
#define CTR_MP_DIAG_FCRAM_EXT_READY     (1 << 21) /* Since version 2. */
#define CTR_MP_DIAG_RUNTIME_FAST_CLOCK  (1 << 22)
#define CTR_MP_DIAG_RUNTIME_CLOCK_FALLBACK (1 << 23)
#define CTR_MP_DIAG_RUNTIME_L2_REQUESTED (1 << 24)

#endif
