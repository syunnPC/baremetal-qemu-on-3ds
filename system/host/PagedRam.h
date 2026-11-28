/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTR_SYSTEM_PAGED_RAM_H
#define CTR_SYSTEM_PAGED_RAM_H

#include <stdint.h>

#include "qemu/typedefs.h"

MemoryRegion *ctr_paged_ram_create (Object *Owner, uint64_t Size, Error **Errp);

#endif
