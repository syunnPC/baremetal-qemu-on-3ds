/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTRBOOT_TCG_GUEST_H
#define CTRBOOT_TCG_GUEST_H

#include <stdint.h>

enum ctrboot_guest_status {
    CTRBOOT_GUEST_HALTED,
    CTRBOOT_GUEST_UNSUPPORTED,
    CTRBOOT_GUEST_MEMORY_FAULT,
    CTRBOOT_GUEST_BUDGET_EXHAUSTED,
    CTRBOOT_GUEST_TRANSLATION_FAILED,
};

struct ctrboot_guest_result {
    uint32_t regs[16];
    uint32_t cpsr;
    uint32_t instructions;
    uint32_t instruction;
    uint32_t fault_address;
};

/* Run little-endian A32 code in flat RAM. SVC #0 returns to the caller. */
enum ctrboot_guest_status ctrboot_guest_run(void *ram, uint32_t ram_size,
    uint32_t ram_base, uint32_t entry, uint32_t instruction_budget,
    struct ctrboot_guest_result *result);

#endif
