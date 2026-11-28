/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_SEMAPHORE_H
#define CTR_SYSTEM_SEMAPHORE_H

#include <limits.h>
#include <time.h>

typedef unsigned int sem_t;
#define SEM_VALUE_MAX INT_MAX

int sem_init (sem_t *Sem, int ProcessShared, unsigned Value);
int sem_destroy (sem_t *Sem);
int sem_wait (sem_t *Sem);
int sem_trywait (sem_t *Sem);
int sem_timedwait (sem_t *Sem, const struct timespec *Time);
int sem_post (sem_t *Sem);
int sem_getvalue (sem_t *Sem, int *Value);

#endif
