/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTRBOOT_TCG_GLIB_COMPAT_H
#define CTRBOOT_TCG_GLIB_COMPAT_H
typedef struct GHashTable GHashTable;
typedef struct GString GString;
typedef struct GArray GArray;
typedef struct GByteArray GByteArray;
typedef const void *gconstpointer;
typedef void *gpointer;
typedef unsigned int guint;
typedef int gboolean;
typedef gboolean (*GTraverseFunc)(gpointer, gpointer, gpointer);
typedef guint (*GHashFunc)(gconstpointer);
typedef gboolean (*GEqualFunc)(gconstpointer, gconstpointer);
_Noreturn void ctrboot_tcg_fail(void);
#define sigjmp_buf jmp_buf
#ifdef siglongjmp
#undef siglongjmp
#endif
#define siglongjmp(buf, val) ctrboot_tcg_fail()
#define g_assert(expr) do { if (!(expr)) { ctrboot_tcg_fail(); } } while (0)
#define g_assert_not_reached() ctrboot_tcg_fail()
#define G_NORETURN __attribute__((noreturn))
#define G_GNUC_UNUSED __attribute__((unused))
#define G_GNUC_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#define G_GNUC_FALLTHROUGH __attribute__((fallthrough))
#define G_GNUC_PRINTF(a,b) __attribute__((format(printf, a, b)))
#define G_SIZEOF_SIZE_T 4
#define G_SIZEOF_VOID_P 4
#define G_MAXUINT UINT_MAX
#define G_MAXSIZE SIZE_MAX
#define G_GNUC_MALLOC __attribute__((malloc))
#define G_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define G_LIKELY(x) __builtin_expect(!!(x), 1)
#define g_new0(type, count) ((type *)g_malloc0(sizeof(type) * (count)))
#define g_try_new0(type, count) g_new0(type, count)
#define g_renew(type, ptr, count) ((type *)realloc(ptr, sizeof(type) * (count)))
#define G_DEFINE_AUTOPTR_CLEANUP_FUNC(type, func)
void *g_malloc(size_t size);
void *g_malloc0(size_t size);
void g_free(void *ptr);
GHashTable *g_hash_table_new(GHashFunc hash, GEqualFunc equal);
gpointer g_hash_table_lookup(GHashTable *table, gconstpointer key);
gboolean g_hash_table_insert(GHashTable *table, gpointer key, gpointer value);
void g_hash_table_remove_all(GHashTable *table);
gboolean g_int64_equal(gconstpointer a, gconstpointer b);
guint g_int64_hash(gconstpointer key);
#define g_once_init_enter(ptr) (!*(ptr))
#define g_once_init_leave(ptr, val) (*(ptr) = (val))
#endif
