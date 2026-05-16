#include "fss/fast-path-tlm.h"
#include <string.h>

int
fss_bag_set_fastpath_tlm_handle(fss_bag_t *b,
                                const fss_fastpath_tlm_handle_t *v)
{
    return fss_bag_add(b,
        FSS_FASTPATH_TLM_HANDLE_QNAME,
        FSS_FASTPATH_TLM_VERSION,
        "raw", v, sizeof *v);
}

bool
fss_bag_get_fastpath_tlm_handle(const fss_bag_t *b,
                                fss_fastpath_tlm_handle_t *out)
{
    const fss_bag_field_t *f =
        fss_bag_lookup(b, FSS_FASTPATH_TLM_HANDLE_QNAME);
    if (!f || f->bytes_len != sizeof *out) return false;
    memcpy(out, f->bytes, sizeof *out);
    return true;
}
