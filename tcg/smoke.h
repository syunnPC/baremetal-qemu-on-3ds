/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTRBOOT_TCG_SMOKE_H
#define CTRBOOT_TCG_SMOKE_H
int ctrboot_tcg_smoke(void);
void ctrboot_tcg_sync_code(void *start, void *end);
_Noreturn void ctrboot_tcg_fatal(void);
#endif
