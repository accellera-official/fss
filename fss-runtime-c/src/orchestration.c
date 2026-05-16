#include "fss/orchestration.h"
#include <string.h>

#define PARENT_QNAME       "fss-community:orchestration/parent"
#define CFG_SRC_QNAME      "fss-community:orchestration/config-source"
#define CONNECT_PORT_QNAME "fss-community:orchestration/connect-port"
#define VERSION            "0.1.0"
#define ENC_RAW            "raw"

static int
set_peer_ref(fss_bag_t *b, const char *qname,
             const fss_orch_peer_ref_t *v)
{
    return fss_bag_add(b, qname, VERSION, ENC_RAW, v, sizeof *v);
}

static bool
get_peer_ref(const fss_bag_t *b, const char *qname,
             fss_orch_peer_ref_t *out)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, qname);
    if (!f || f->bytes_len != sizeof *out) return false;
    memcpy(out, f->bytes, sizeof *out);
    return true;
}

int
fss_bag_set_orch_parent(fss_bag_t *b, const fss_orch_peer_ref_t *v)
{ return set_peer_ref(b, PARENT_QNAME, v); }

bool
fss_bag_get_orch_parent(const fss_bag_t *b, fss_orch_peer_ref_t *out)
{ return get_peer_ref(b, PARENT_QNAME, out); }

int
fss_bag_set_orch_config_source(fss_bag_t *b, const fss_orch_peer_ref_t *v)
{ return set_peer_ref(b, CFG_SRC_QNAME, v); }

bool
fss_bag_get_orch_config_source(const fss_bag_t *b, fss_orch_peer_ref_t *out)
{ return get_peer_ref(b, CFG_SRC_QNAME, out); }

int
fss_bag_set_orch_connect_port(fss_bag_t *b, const fss_orch_connect_port_t *v)
{
    return fss_bag_add(b, CONNECT_PORT_QNAME, VERSION, ENC_RAW,
                       v, sizeof *v);
}

bool
fss_bag_get_orch_connect_port(const fss_bag_t *b,
                              fss_orch_connect_port_t *out)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, CONNECT_PORT_QNAME);
    if (!f || f->bytes_len != sizeof *out) return false;
    memcpy(out, f->bytes, sizeof *out);
    return true;
}
