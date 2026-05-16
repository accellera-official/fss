/*
 * bench_baseline.c — bare function-pointer TLM, no FSS at all.
 *
 * Reference for "speed of light" of a virtual platform's TLM
 * b_transport-style call.  The work is intentionally similar to
 * what mem_plugin's on_tlm does (bounds check + memcpy) so the
 * comparison with the FSS variants is apples-to-apples.
 */

#include "bench_common.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MEM_BYTES 0x10000

typedef struct {
    uint8_t bytes[MEM_BYTES];
} mem_t;

typedef struct {
    int      direction;     /* 0 = read, 1 = write */
    uint64_t address;
    uint64_t size;
    uint8_t *data;          /* in for write, out for read */
    int      status;        /* 0 = ok */
} txn_t;

/* This is the function-pointer "transport" — same shape qbox `fssBusIf`
 * had, same shape an FSS plugin's stream-handler has, just without any
 * bag/struct wrapping. */
typedef void (*transport_t)(void *target, txn_t *t);

/* The "target" — a tiny memory.  Direct, no abstraction. */
static void
mem_handler(void *target, txn_t *t)
{
    mem_t *m = target;
    if (t->address + t->size > MEM_BYTES) { t->status = 1; return; }
    if (t->direction) {
        memcpy(m->bytes + t->address, t->data, t->size);
    } else {
        memcpy(t->data, m->bytes + t->address, t->size);
    }
    t->status = 0;
}

int
main(void)
{
    static mem_t mem;
    transport_t  transport = mem_handler;

    const uint64_t N = 10 * 1000 * 1000;
    uint8_t  data[1] = { 0xa5 };
    txn_t    t = { .direction = 1, .address = 0, .size = 1, .data = data };

    /* Warm caches. */
    for (uint64_t i = 0; i < 1000; i++) {
        t.address = i & 0x3fff;
        transport(&mem, &t);
    }

    uint64_t start = now_ns();
    for (uint64_t i = 0; i < N; i++) {
        t.address = (i & 0x3fff);
        transport(&mem, &t);
    }
    uint64_t elapsed = now_ns() - start;

    report("baseline (raw fnptr)", N, elapsed);
    return 0;
}
