/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "tcg/tcg-op-common.h"

#include "block.h"

void ctrboot_tcg_reset_blocks(void)
{
    static void *block_start;

    if (block_start == NULL) {
        tcg_init(0, 0, 1);
        tcg_prologue_init();
        block_start = tcg_ctx->code_gen_ptr;
    }
    tcg_ctx->code_gen_ptr = block_start;
}

TranslationBlock *ctrboot_tcg_begin_block(void)
{
    TCGContext *s = tcg_ctx;
    TranslationBlock *tb = tcg_tb_alloc(s);
    TCGOp *op;

    if (tb == NULL) {
        return NULL;
    }

    memset(tb, 0, sizeof(*tb));
    tcg_func_start(s);
    s->gen_tb = tb;
    tb->icount = 1;
    tb->tc.ptr = tcg_splitwx_to_rx(s->code_gen_ptr);

    op = tcg_emit_op(INDEX_op_insn_start,
                     INSN_START_WORDS * 64 / TCG_TARGET_REG_BITS);
    for (unsigned int i = 0; i < INSN_START_WORDS; i++) {
        tcg_set_insn_start_param(op, i, 0);
    }
    return tb;
}

bool ctrboot_tcg_end_block(TranslationBlock *tb)
{
    TCGContext *s = tcg_ctx;
    int size;

    tcg_gen_exit_tb(NULL, 0);
    size = tcg_gen_code(s, tb, 0);
    if (size <= 0) {
        return false;
    }

    tb->tc.size = size;
    s->code_gen_ptr = s->code_ptr;
    return true;
}
