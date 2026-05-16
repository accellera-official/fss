/*
 * carrier.c — heap-backed carrier helpers.
 *
 * The carrier struct itself is fully described by its inline static
 * functions in fss/carrier.h.  This file implements the heap-backing
 * helpers (alloc / free).
 */

#include "fss/carrier.h"

#include <stdlib.h>
#include <string.h>

int
fss_carrier_alloc(fss_carrier_t *c, const fss_layout_t *layout)
{
    void *data = calloc(1, layout->data_size);
    if (!data) return -1;
    c->id        = layout->id;
    c->data_ptr  = data;
    c->data_size = layout->data_size;
    c->meta_ptr  = (void *)layout->meta_bytes;
    c->meta_size = layout->meta_bytes_len;
    return 0;
}

void
fss_carrier_free(fss_carrier_t *c)
{
    free(c->data_ptr);
    c->data_ptr  = NULL;
    c->data_size = 0;
    c->meta_ptr  = NULL;
    c->meta_size = 0;
}
