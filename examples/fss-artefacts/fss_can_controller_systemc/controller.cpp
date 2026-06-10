/*
 * controller.cpp — fss_can_controller_systemc: a KERNEL-BEARING SystemC CAN
 * controller.
 *
 * The faithful CAN controller: a TLM register-WRITE arrives on the target socket
 * "tx" (a CPU writing the transmit register — address = CAN id, data = payload,
 * length = dlc), the controller DERIVES a can::frame and broadcasts it ONE-WAY on
 * "can_tx".  Two carriers meet here: a TLM txn in, a can::frame out.
 *
 * Unlike the earlier kernel-less translate, this is a real SystemC module wrapped
 * by the systemc_tlm binding, so it owns a kernel and inherits the binding's
 * standard control ports — fss/sim (lifecycle) AND fss/time (the time-sync
 * window).  That makes it a first-class timing node, per the standard (every node
 * is kernel-bearing).  The binding delivers the inbound carrier to b_transport
 * (taking the live-gp fast path or the flat meta-walk, so both an in-proc live
 * GP and a flat wire carrier work), and the model emits the can::frame via the
 * fss_emitter hook (declare_outbound("can_tx")) — the binding can't auto-bridge a
 * non-TLM outbound, so the model owns it.
 *
 *   "tx"     inbound  — TLM register-write (round-trip; the WRITE is acked OK).
 *   "can_tx" outbound — can::frame (one-way); bound downstream by the host.
 */
#include "fss/systemc_tlm/artefact.h"     /* artefact<>, fss_model_hooks/fss_emitter */
#include "fss/artefact_abi.h"
#include "fss/endpoint.h"
#include "fss/known_carriers/can_id.h"    /* FSS_CAN_ID / FSS_CAN_META */

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_target_socket.h>

#include <cstdint>
#include <cstring>

namespace {

/* The controller's local clock advances by this per derived frame — it is a real
 * timing node now, so it consumes (a little) simulated time as it works. */
static const sc_core::sc_time CTRL_TICK(1, sc_core::SC_NS);

struct can_controller_module : sc_core::sc_module,
                               fss::systemc_tlm::fss_model_hooks {
    tlm_utils::simple_target_socket<can_controller_module> tx;  /* inbound "tx" */
    fss_endpoint_t *can_tx = nullptr;                           /* outbound, via hook */

    SC_CTOR(can_controller_module) : tx("tx") {
        tx.register_b_transport(this, &can_controller_module::b_transport);
    }

    /* Binding hook: declare the can::frame outbound the binding can't bridge. */
    void fss_attach(fss::systemc_tlm::fss_emitter &binding) override {
        can_tx = binding.declare_outbound("can_tx");
    }

    /* The register-write → derive a can::frame → (time passes) → emit it. */
    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time & /*delay*/) {
        uint32_t id  = static_cast<uint32_t>(gp.get_address());
        uint16_t dlc = static_cast<uint16_t>(gp.get_data_length());
        const uint8_t *payload = gp.get_data_ptr();
        uint16_t ncopy = dlc <= 8 ? dlc : 8;

        /* Build the can::frame {id u32@0, ide@4, op@5, dlc u16@6, data@8} now,
         * before advancing time (the inbound payload is valid for this call). */
        uint8_t frame[16];
        std::memset(frame, 0, sizeof(frame));
        std::memcpy(frame + 0, &id, 4);     /* txn::Locator  */
        frame[4] = 0;                        /* can::Ide=Standard    */
        frame[5] = 0;                        /* txn::Operation=Write */
        std::memcpy(frame + 6, &dlc, 2);    /* txn::Length          */
        if (payload && ncopy) std::memcpy(frame + 8, payload, ncopy);

        sc_core::wait(CTRL_TICK);            /* the controller's clock advances */

        if (can_tx && can_tx->send) {
            fss_carrier_t c;
            std::memset(&c, 0, sizeof(c));
            c.id        = FSS_CAN_ID;
            c.data_ptr  = frame;
            c.data_size = sizeof(frame);
            c.meta_ptr  = (void *)FSS_CAN_META;
            c.meta_size = sizeof(FSS_CAN_META);
            can_tx->send(can_tx->send_ctx, &c);
        }
        gp.set_response_status(tlm::TLM_OK_RESPONSE);   /* ack the initiator */
    }
};

} // namespace

using artefact_t = fss::systemc_tlm::artefact<can_controller_module>;

extern "C" FSS_EXPORT fss_node_t *fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* The binding resolves "tx" (target socket), "can_tx" (declared outbound),
     * and the standard "fss/sim" / "fss/time" / "fss/config" control ports. */
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(endpoint_name);
}

extern "C" FSS_EXPORT void fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
