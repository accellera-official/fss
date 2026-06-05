/*
 * fss_spi_controller_systemc — FSS-binding wrap of example-models/spi_controller.
 *
 * A BRIDGE artefact: it exposes BOTH endpoint directions of one model.
 *   "in"  -> the controller's TARGET socket  (an endpoint that RECEIVES carriers
 *            from an upstream initiator; dispatched to spi_controller::b_transport)
 *   "out" -> the controller's INITIATOR socket (an endpoint that SENDS carriers
 *            to a downstream target; the wrapper binds it to an outbound bridge)
 *
 * So in a federation the controller sits in the middle: a carrier arriving on
 * "in" runs spi_controller::b_transport, which (for the memory region) forwards
 * it out the initiator socket -> "out" -> the downstream memory artefact. The
 * synchronous response rides back up the same chain.
 *
 * The model carries no FSS scaffolding.  The wrapper binds each socket's local
 * counterpart at get_endpoint() so both are bound SystemC ports: a bw stub on
 * the target socket ("in") and an outbound fw stub on the initiator socket
 * ("out").  The real initiator/target are the remote FSS peers.
 */
#include "fss/systemc_tlm/artefact.h"
#include "fss/artefact_abi.h"

#include "spi_controller_systemc.h"

#include <cstring>

class fss_spi_controller_top : public sc_core::sc_module {
public:
    spi_controller_systemc bridge;

    explicit fss_spi_controller_top(sc_core::sc_module_name n)
        : sc_core::sc_module(n), bridge("bridge")
    {
    }
};

using artefact_t = fss::systemc_tlm::artefact<fss_spi_controller_top>;

extern "C" FSS_EXPORT fss_node_t *
fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *
fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* Friendly endpoint names -> the controller's socket hierarchy.
     * "fss/sim" and anything else pass through to the wrapper unchanged. */
    const char *local = endpoint_name;
    if (std::strcmp(endpoint_name, "in") == 0)
        local = "bridge.target_socket";
    else if (std::strcmp(endpoint_name, "out") == 0)
        local = "bridge.initiator_socket";
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(local);
}

extern "C" FSS_EXPORT void
fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
