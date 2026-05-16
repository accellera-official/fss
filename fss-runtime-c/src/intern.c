/*
 * intern.c — qname intern table (open-addressed hash, FNV-1a).
 *
 * Insert-only by design: once a qname is interned, its pointer never
 * moves and never expires until fss_intern_shutdown().  This is the
 * property that makes pointer-equality safe.
 */

#include "fss/intern.h"

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define FSS_INTERN_INITIAL_CAP 256

static pthread_mutex_t   g_lock     = PTHREAD_MUTEX_INITIALIZER;
static const char      **g_table    = NULL;   /* NULL slot = empty */
static size_t            g_size     = 0;
static size_t            g_capacity = 0;

static uint64_t
fnv1a_str(const char *s)
{
    uint64_t h = 0xcbf29ce484222325ULL;
    while (*s) {
        h ^= (uint8_t)*s++;
        h *= 0x100000001b3ULL;
    }
    return h;
}

static void
init_locked(void)
{
    if (g_table) return;
    g_capacity = FSS_INTERN_INITIAL_CAP;
    g_table    = calloc(g_capacity, sizeof *g_table);
}

static void
grow_locked(void)
{
    size_t        old_cap = g_capacity;
    const char **old      = g_table;
    g_capacity *= 2;
    g_table     = calloc(g_capacity, sizeof *g_table);
    for (size_t i = 0; i < old_cap; i++) {
        if (!old[i]) continue;
        size_t j = fnv1a_str(old[i]) & (g_capacity - 1);
        while (g_table[j]) j = (j + 1) & (g_capacity - 1);
        g_table[j] = old[i];
    }
    free(old);
}

fss_qname_t
fss_intern(const char *qname)
{
    pthread_mutex_lock(&g_lock);
    init_locked();
    if ((g_size + 1) * 2 >= g_capacity) grow_locked();

    size_t i = fnv1a_str(qname) & (g_capacity - 1);
    while (g_table[i] && strcmp(g_table[i], qname) != 0) {
        i = (i + 1) & (g_capacity - 1);
    }
    if (!g_table[i]) {
        g_table[i] = strdup(qname);
        g_size++;
    }
    const char *result = g_table[i];
    pthread_mutex_unlock(&g_lock);
    return result;
}

void
fss_intern_shutdown(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_table) {
        for (size_t i = 0; i < g_capacity; i++) {
            free((void *)g_table[i]);
        }
        free(g_table);
        g_table    = NULL;
        g_capacity = 0;
        g_size     = 0;
    }
    pthread_mutex_unlock(&g_lock);
}
