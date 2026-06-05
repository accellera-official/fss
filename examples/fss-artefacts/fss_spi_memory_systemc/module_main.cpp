/*
 * fss_spi_memory_systemc — FSS-binding form of the spi_memory_systemc model.
 *
 * The user's job: define a SystemC top module containing the model and
 * its sockets. The artefact wrapper auto-discovers TLM target sockets
 * on get_endpoint() and handles the cross-thread dispatch internally.
 *
 * The initiator socket is bound to spi_memory's target socket to satisfy
 * SystemC's port binding requirements (SC_ONE_OR_MORE_BOUND).  The
 * artefact wrapper's dispatch calls b_transport directly on the target
 * socket's fw interface — it does not use the initiator.
 */
#include "fss/systemc_tlm/artefact.h"
#include "fss/artefact_abi.h"

#include "spi_memory_systemc.h"

#include <tlm_utils/simple_initiator_socket.h>

#include <cstring>

class fss_spi_memory_top : public sc_core::sc_module {
public:
    spi_memory_systemc                                      mem;
    tlm_utils::simple_initiator_socket<fss_spi_memory_top> initiator;

    explicit fss_spi_memory_top(sc_core::sc_module_name n)
        : sc_core::sc_module(n), mem("mem"), initiator("initiator")
    {
        initiator.bind(mem.socket);
    }
};

using artefact_t = fss::systemc_tlm::artefact<fss_spi_memory_top>;

extern "C" FSS_EXPORT fss_node_t *
fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *
fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* "socket" is the canonical FSS name for spi_memory's target socket;
     * resolve to its hierarchical path within the top module. */
    const char *local_name = (std::strcmp(endpoint_name, "socket") == 0)
                             ? "mem.socket" : endpoint_name;
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(local_name);
}

extern "C" FSS_EXPORT void
fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
