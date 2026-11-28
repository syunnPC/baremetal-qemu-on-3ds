/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "tcg/tcg-op-common.h"

#include "block.h"
#include "smoke.h"

struct SmokeState {
    uint32_t input;
    uint32_t result;
};

static int generate_smoke_block(TranslationBlock **block)
{
    TCGv_i32 value, shifted;
    TranslationBlock *tb;

    ctrboot_tcg_reset_blocks();
    tb = ctrboot_tcg_begin_block();
    if (tb == NULL) {
        return 1;
    }

    value = tcg_temp_new_i32();
    tcg_gen_ld_i32(value, tcg_env, offsetof(struct SmokeState, input));
    shifted = tcg_temp_new_i32();
    tcg_gen_shli_i32(shifted, value, 2);
    tcg_gen_add_i32(value, value, shifted);
    tcg_gen_st_i32(value, tcg_env, offsetof(struct SmokeState, result));
    if (!ctrboot_tcg_end_block(tb)) {
        return 2;
    }
    *block = tb;
    return 0;
}

int ctrboot_tcg_smoke(void)
{
    static const uint32_t inputs[] = {7, 12, UINT32_MAX};
    static const uint32_t expected[] = {35, 60, UINT32_MAX - 4};
    TranslationBlock *tb;
    int status = generate_smoke_block(&tb);

    if (status != 0) {
        return status;
    }

    for (unsigned int i = 0; i < ARRAY_SIZE(inputs); i++) {
        struct SmokeState state = { .input = inputs[i] };
        if (tcg_qemu_tb_exec((CPUArchState *)&state, tb->tc.ptr) != 0 ||
            state.result != expected[i]) {
            return 3;
        }
    }

    return 0;
}
