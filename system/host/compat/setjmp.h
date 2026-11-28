/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_SETJMP_H
#define CTR_SYSTEM_SETJMP_H

#include_next <setjmp.h>

/* Guest CPU exceptions unwind without a host asynchronous signal mask. */
typedef jmp_buf sigjmp_buf;
#define sigsetjmp(Env, SaveMask) setjmp (Env)
#define siglongjmp(Env, Value) longjmp (Env, Value)

#endif
