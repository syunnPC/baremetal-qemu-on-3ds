/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTRBOOT_TCG_BLOCK_H
#define CTRBOOT_TCG_BLOCK_H

#include "exec/translation-block.h"
#include "tcg/startup.h"

void ctrboot_tcg_reset_blocks(void);
TranslationBlock *ctrboot_tcg_begin_block(void);
bool ctrboot_tcg_end_block(TranslationBlock *tb);

#endif
