/*
 * fss_can_initiator_systemc — FSS wrap of the can_systemc can_initiator model.
 *
 * The SystemC CAN initiator of the platform: a TLM-2.0 initiator that, once
 * Started, emits N CAN TX requests as standard b_transport WRITEs (address=id,
 * data=payload, length=dlc) on its initiator socket "socket".  The systemc_tlm
 * binding turns each b_transport into a live FSS_TLM_ID carrier (data_ptr IS the
 * gp), so an in-proc SystemC controller takes the zero-copy fast path.  The host
 * binds "socket" to the controller's "tx".
 */
#include "fss/systemc_tlm/artefact.h"
#include "fss/artefact_abi.h"

#include "can_initiator.h"

using artefact_t = fss::systemc_tlm::artefact<can_initiator>;

extern "C" FSS_EXPORT fss_node_t *
fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *
fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* "socket" is the model's initiator socket (outbound); "fss/sim" the control port. */
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(endpoint_name);
}

extern "C" FSS_EXPORT void
fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
