/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/coroutine_int.h"
#include "qemu/coroutine-tls.h"

#include "Context.h"

typedef struct {
    Coroutine parent;
    struct CtrContext context;
    void *stack;
} CtrCoroutine;

QEMU_DEFINE_STATIC_CO_TLS(Coroutine *, current);
QEMU_DEFINE_STATIC_CO_TLS(CtrCoroutine, leader);

static void coroutine_trampoline(void)
{
    Coroutine *self = qemu_coroutine_self();

    for (;;) {
        self->entry(self->entry_arg);
        qemu_coroutine_switch(self, self->caller, COROUTINE_TERMINATE);
    }
}

Coroutine *qemu_coroutine_new(void)
{
    CtrCoroutine *co = g_new0(CtrCoroutine, 1);

    co->stack = g_malloc(COROUTINE_STACK_SIZE);
    co->context.Sp = ((uintptr_t)co->stack + COROUTINE_STACK_SIZE) & ~(uintptr_t)7;
    co->context.Lr = (uintptr_t)coroutine_trampoline;
    return &co->parent;
}

void qemu_coroutine_delete(Coroutine *co)
{
    CtrCoroutine *ctr = container_of(co, CtrCoroutine, parent);

    g_free(ctr->stack);
    g_free(ctr);
}

CoroutineAction qemu_coroutine_switch(Coroutine *from, Coroutine *to,
                                      CoroutineAction action)
{
    CtrCoroutine *previous = container_of(from, CtrCoroutine, parent);
    CtrCoroutine *next = container_of(to, CtrCoroutine, parent);

    set_current(to);
    return ctr_context_switch(&previous->context, &next->context, action);
}

Coroutine *qemu_coroutine_self(void)
{
    Coroutine *self = get_current();

    if (self == NULL) {
        self = &get_ptr_leader()->parent;
        set_current(self);
    }
    return self;
}

bool qemu_in_coroutine(void)
{
    Coroutine *self = get_current();

    return self != NULL && self->caller != NULL;
}
