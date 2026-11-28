/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTR_SYSTEM_HOST_H
#define CTR_SYSTEM_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define CTR_HOST_MAX_FDS 32U
#define CTR_HOST_HID_PAD 0x10146000U
#ifndef CTR_HOST_HIGH_FCRAM_BASE
#define CTR_HOST_HIGH_FCRAM_BASE 0x28000000U
#endif
#ifndef CTR_HOST_HIGH_FCRAM_END
#define CTR_HOST_HIGH_FCRAM_END  0x30000000U
#endif
#ifndef CTR_HOST_HIGH_FCRAM_EXEC_BASE
#define CTR_HOST_HIGH_FCRAM_EXEC_BASE 0x30000000U
#endif
#define CTR_HOST_SECTION_SIZE (1U << 20)
#define CTR_HOST_MACHINE_RAM_BACKEND "memory-backend-ctrboot"

void ctr_host_init (void);
void ctr_host_file_events_init (void);
void ctr_host_start_secondaries (void);
void ctr_host_write_console (const char *Data, size_t Size);
void ctr_host_claim_display (void);
void ctr_host_boot_progress (const char *Text);
void ctr_host_clock_init (void);
unsigned ctr_host_core_id (void);
bool ctr_host_clock_accessible (void);
bool ctr_host_high_fcram_ready (void);
uint32_t ctr_host_watchdog_counter (void);
void ctr_host_clock_sample (void);
uint64_t ctr_host_monotonic_ns (void);
void ctr_host_set_rtc (uint64_t UnixSeconds);
void *ctr_host_alloc_pages (size_t Size, size_t Alignment);
void ctr_host_reserve_machine_ram (uint64_t Size);
void *ctr_host_alloc_machine_ram (size_t Size, size_t Alignment);
void *ctr_host_alloc_anon_ram (size_t Size, size_t Alignment);
void *ctr_host_alloc_tcg (size_t Size, size_t Alignment, void **Exec);
bool ctr_host_map_tcg (uintptr_t Address, size_t Size, bool Enable);
void ctr_host_free_pages (void *Memory);
void *ctr_host_copy_mapping (int Fd, off_t Offset, size_t Length, size_t Alignment);
void ctr_host_sync_code (void *Start, void *End);
void ctr_host_sync_code_alias (uintptr_t Rx, uintptr_t Rw, size_t Size);

#endif
