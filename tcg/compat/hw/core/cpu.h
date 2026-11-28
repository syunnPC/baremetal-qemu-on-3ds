/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTRBOOT_TCG_CPU_H
#define CTRBOOT_TCG_CPU_H
#include "exec/tlb-common.h"
/* The flat guest rejects MMU translation. */
typedef struct CPUNegativeOffsetState {
    struct {
        CPUTLBDescFast f[1];
    } tlb;
} CPUNegativeOffsetState;
static inline int mmuidx_to_fast_index(int mmu_idx)
{
    ctrboot_tcg_fail();
}
#endif
