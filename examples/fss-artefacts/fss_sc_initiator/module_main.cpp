/*
 * fss_sc_initiator — FSS-binding wrap of example-models/sc_min_initiator.
 *
 * The mirror of fss_sc_spi_memory: that wraps a TLM *target* socket (an
 * endpoint that RECEIVES carriers); this wraps a TLM *initiator* socket (an
 * endpoint that SENDS carriers).  The federation author does the same
 * get_endpoint+bind for either — the socket kind decides carrier flow.
 *
 * The model (sc_min_initiator) is FSS-independent: it just drives a write+read
 * over its socket.  Here we wrap it as an FSS artefact; the wrapper binds its
 * initiator socket to an outbound bridge, so b_transport becomes a Path-1 TLM
 * carrier delivered to whatever peer the host bound "socket" to.
 */
#include "fss/systemc_tlm/artefact.h"
#include "fss/artefact_abi.h"

#include "sc_min_initiator.h"

using artefact_t = fss::systemc_tlm::artefact<sc_min_initiator>;

extern "C" FSS_EXPORT fss_node_t *
fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *
fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* "socket" is the initiator socket directly under top; "fss/sim" is the
     * binding-provided control port.  Both resolve through the wrapper. */
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(endpoint_name);
}

extern "C" FSS_EXPORT void
fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
