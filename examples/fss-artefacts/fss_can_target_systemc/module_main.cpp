/*
 * fss_can_target_systemc — FSS-binding wrap of the can_systemc can_target model.
 *
 * The SystemC CAN device of the platform matrix.  The model is a standard
 * TLM-2.0 target (address = CAN id, data_length = dlc, data = payload); the
 * generic systemc_tlm binding maps an inbound can::frame carrier (txn:: fields
 * with INLINE txn::Data) onto its target socket "can_rx" — the same inbound
 * endpoint name as the Rust/FMI CAN targets.  No model scaffolding.
 */
#include "fss/systemc_tlm/artefact.h"
#include "fss/artefact_abi.h"

#include "can_target_fss.h"

using artefact_t = fss::systemc_tlm::artefact<can_target_fss>;

extern "C" FSS_EXPORT fss_node_t *
fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *
fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* "can_rx" is the model's target socket; "fss/sim" is the control port. */
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(endpoint_name);
}

extern "C" FSS_EXPORT void
fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
