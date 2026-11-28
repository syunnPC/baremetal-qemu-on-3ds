/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "elf.h"
#include "qemu/cacheflush.h"
#include "qemu/cacheinfo.h"
#include "qemu/error-report.h"
#include "exec/translation-block.h"
#include "qemu/int128.h"
#include "tcg/tcg.h"
#include "tcg/tcg-ldst.h"
#include "tcg-internal.h"

#include "smoke.h"

enum { ARM11_CACHE_LINE_SIZE = 32 };

static _Alignas(ARM11_CACHE_LINE_SIZE) uint8_t code_buffer[16 * 1024];
static _Alignas(max_align_t) uint8_t arena[64 * 1024];
static size_t arena_used;

struct GHashTable {
    unsigned int count;
    GEqualFunc equal;
    struct {
        gconstpointer key;
        gpointer value;
    } entries[TCG_MAX_TEMPS];
};

int qemu_icache_linesize = ARM11_CACHE_LINE_SIZE;

void *g_malloc(size_t size)
{
    size_t start = ROUND_UP(arena_used, _Alignof(max_align_t));
    if (size > sizeof(arena) - start) {
        ctrboot_tcg_fail();
    }
    arena_used = start + size;
    return arena + start;
}

void *g_malloc0(size_t size)
{
    return memset(g_malloc(size), 0, size);
}

/* TCG reuses the pool allocations across translations. */
void g_free(void *ptr)
{
    if (ptr != NULL) {
        ctrboot_tcg_fail();
    }
}

GHashTable *g_hash_table_new(GHashFunc hash, GEqualFunc equal)
{
    GHashTable *table = g_malloc0(sizeof(*table));
    table->equal = equal;
    return table;
}

static unsigned int find_entry(const GHashTable *table, gconstpointer key)
{
    for (unsigned int i = 0; i < table->count; i++) {
        if (table->equal(table->entries[i].key, key)) {
            return i;
        }
    }
    return table->count;
}

gpointer g_hash_table_lookup(GHashTable *table, gconstpointer key)
{
    unsigned int index = find_entry(table, key);
    return index < table->count ? table->entries[index].value : NULL;
}

gboolean g_hash_table_insert(GHashTable *table, gpointer key, gpointer value)
{
    unsigned int index = find_entry(table, key);
    if (index < table->count) {
        table->entries[index].value = value;
        return false;
    }
    if (index >= ARRAY_SIZE(table->entries)) {
        ctrboot_tcg_fail();
    }
    table->entries[index].key = key;
    table->entries[index].value = value;
    table->count++;
    return true;
}

void g_hash_table_remove_all(GHashTable *table)
{
    table->count = 0;
}

gboolean g_int64_equal(gconstpointer a, gconstpointer b)
{
    return *(const int64_t *)a == *(const int64_t *)b;
}

guint g_int64_hash(gconstpointer key)
{
    return (guint)*(const int64_t *)key;
}

unsigned long qemu_getauxval(unsigned long type)
{
    switch (type) {
    case AT_HWCAP:
    case AT_PLATFORM:
        /* ARM11 lacks NEON and IDIV. */
        return 0;
    default:
        ctrboot_tcg_fail();
    }
}

void tcg_region_init(size_t size, int splitwx, unsigned int threads)
{
    if (size > sizeof(code_buffer) || splitwx != 0 || threads != 1) {
        ctrboot_tcg_fail();
    }
    tcg_region_initial_alloc(tcg_ctx);
}

void tcg_region_initial_alloc(TCGContext *s)
{
    s->code_gen_buffer = code_buffer;
    s->code_gen_ptr = code_buffer;
    s->code_gen_buffer_size = sizeof(code_buffer);
    s->code_gen_highwater = code_buffer + sizeof(code_buffer) - TCG_HIGHWATER;
}

bool tcg_region_alloc(TCGContext *s)
{
    /* TCG reports region exhaustion when this returns true. */
    return true;
}

void tcg_region_prologue_set(TCGContext *s)
{
    qatomic_set(&s->code_gen_ptr, s->code_ptr);
}

bool in_code_gen_buffer(const void *ptr)
{
    return (uintptr_t)ptr - (uintptr_t)code_buffer < sizeof(code_buffer);
}

const void *tcg_splitwx_to_rx(void *rw)
{
    if (rw != NULL && !in_code_gen_buffer(rw)) {
        ctrboot_tcg_fail();
    }
    return rw;
}

void *tcg_splitwx_to_rw(const void *rx)
{
    return (void *)tcg_splitwx_to_rx((void *)rx);
}

void flush_idcache_range(uintptr_t rx, uintptr_t rw, size_t len)
{
    if (rx != rw || !in_code_gen_buffer((void *)rw) ||
        len > ((uintptr_t)code_buffer + sizeof(code_buffer)) - rw) {
        ctrboot_tcg_fail();
    }
    ctrboot_tcg_sync_code((void *)rw, (void *)(rw + len));
}

_Noreturn void ctrboot_tcg_fail(void)
{
    ctrboot_tcg_fatal();
}

void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    ctrboot_tcg_fail();
}

void error_report(const char *fmt, ...)
{
    ctrboot_tcg_fail();
}

_Noreturn void exit(int status)
{
    ctrboot_tcg_fail();
}

/* Guest address-space accesses require a machine and MMU model. */
#define UNSUPPORTED_LOAD(name, type)                                     \
    type helper_##name##_mmu(CPUArchState *env, uint64_t addr,             \
                              MemOpIdx oi, uintptr_t retaddr)             \
    {                                                                    \
        ctrboot_tcg_fail();                                              \
    }

#define UNSUPPORTED_STORE(name, type)                                    \
    void helper_##name##_mmu(CPUArchState *env, uint64_t addr, type val,   \
                              MemOpIdx oi, uintptr_t retaddr)             \
    {                                                                    \
        ctrboot_tcg_fail();                                              \
    }

UNSUPPORTED_LOAD(ldub, tcg_target_ulong)
UNSUPPORTED_LOAD(lduw, tcg_target_ulong)
UNSUPPORTED_LOAD(ldul, tcg_target_ulong)
UNSUPPORTED_LOAD(ldsb, tcg_target_ulong)
UNSUPPORTED_LOAD(ldsw, tcg_target_ulong)
UNSUPPORTED_LOAD(ldq, uint64_t)
UNSUPPORTED_STORE(stb, uint32_t)
UNSUPPORTED_STORE(stw, uint32_t)
UNSUPPORTED_STORE(stl, uint32_t)
UNSUPPORTED_STORE(stq, uint64_t)
