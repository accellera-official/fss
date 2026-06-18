/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * fss_spi_controller_systemc — FSS-binding wrap of example-models/spi_controller.
 *
 * A BRIDGE artefact: it exposes BOTH socket directions of one model.
 *   "target_socket"    -> RECEIVES carriers (upstream initiator -> b_transport)
 *   "initiator_socket" -> SENDS carriers (forwarded downstream)
 *
 * So in a federation the controller sits in the middle: a carrier arriving on
 * "target_socket" runs spi_controller::b_transport, which (for the memory
 * region) forwards it out "initiator_socket" to the downstream memory artefact.
 * The synchronous response rides back up the same chain.
 *
 * The model carries no FSS scaffolding (it is wrapped directly).  The wrapper
 * binds each socket's local counterpart at get_endpoint() so both are bound
 * SystemC ports: a bw stub on the target socket and an outbound fw stub on the
 * initiator socket.  The real initiator/target are the remote FSS peers.
 */
#include "fss/systemc_tlm/artefact.h"
#include "fss/artefact_abi.h"

#include "spi_controller_systemc.h"

using artefact_t = fss::systemc_tlm::artefact<spi_controller_systemc>;

extern "C" FSS_EXPORT fss_node_t *
fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *
fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* Endpoints are the model's own socket names — "target_socket" (receives)
     * and "initiator_socket" (sends downstream); "fss/sim" is the control port. */
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(endpoint_name);
}

extern "C" FSS_EXPORT void
fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
