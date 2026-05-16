/*
 * carrier.c — heap-backed carrier helpers.
 */

#include "fss/carrier.h"

#include <stdlib.h>
#include <string.h>

int
fss_carrier_alloc(fss_carrier_t *c, const fss_layout_t *layout)
{
    c->layout_id    = layout->id;
    c->layout       = layout;
    c->payload      = calloc(1, layout->payload_size);
    if (!c->payload) return -1;
    c->payload_len  = layout->payload_size;
    c->payload_heap = true;
    return 0;
}

void
fss_carrier_free(fss_carrier_t *c)
{
    if (c->payload_heap) free(c->payload);
    c->payload      = NULL;
    c->payload_len  = 0;
    c->payload_heap = false;
}
