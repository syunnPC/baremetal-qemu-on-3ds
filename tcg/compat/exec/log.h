/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTRBOOT_TCG_LOG_H
#define CTRBOOT_TCG_LOG_H
#define CPU_LOG_TB_OUT_ASM 0
#define CPU_LOG_TB_OP 0
#define CPU_LOG_TB_OP_OPT 0
#define CPU_LOG_TB_OP_IND 0
#define qemu_loglevel_mask(mask) false
#define qemu_log_mask(mask, ...) ((void)0)
#define qemu_log_in_addr_range(addr) false
#define qemu_log_trylock() ((FILE *)0)
#define qemu_log_unlock(file) ((void)0)
#define disas(file, code, size) ((void)0)
#endif
