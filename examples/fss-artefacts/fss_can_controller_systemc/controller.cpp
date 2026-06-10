/*
 * controller.cpp — fss_can_controller_systemc: a SystemC/TLM CAN controller.
 *
 * The faithful CAN controller: it receives a round-trip TLM register-WRITE on
 * "tx" (a CPU writing the transmit register — address = CAN id, data = payload,
 * length = dlc) and DERIVES a can::frame, which it broadcasts ONE-WAY on
 * "can_tx".  Two carriers meet here: a TLM txn in, a can::frame out — the
 * controller translates (it is not a verbatim relay).
 *
 * It is SystemC/TLM-ABI C++ but runs NO kernel: the derive is a pure translate,
 * so there is nothing to schedule.  That keeps the zero-copy fast path — when an
 * in-proc SystemC initiator hands over a LIVE tlm_generic_payload (FSS_TLM_ID,
 * data_ptr IS the gp), this static_casts it and reads the fields with no copy
 * (id-gate + typeid confirm, exactly as the systemc_tlm receiver does).  A flat
 * TLM carrier that crossed a wire/SHM transport is read via its meta instead.
 *
 *   "tx"     inbound  — TLM register-write (round-trip; the WRITE is acked OK).
 *   "can_tx" outbound — can::frame (one-way); bound downstream by the host.
 */
#include "fss/artefact_abi.h"
#include "fss/endpoint.h"
#include "fss/known_carriers/can_id.h"   /* FSS_CAN_ID / FSS_CAN_META */
#include "fss/known_carriers/tlm_id.h"   /* FSS_TLM_ID (the live carrier) */
#include "fss/c/meta.h"                  /* resolve txn fields on the flat path */

#include <tlm>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <typeinfo>

namespace {

struct can_controller_sc {
    fss_endpoint_t      tx;        /* inbound: TLM register-write (receive=derive) */
    fss_endpoint_t      can_tx;    /* outbound: can::frame; send installed by bind  */
    fss_meta_cache_t   *cache;     /* (id,qname)→offset cache for the flat path     */
    unsigned            fwd_count;
    sc_core::sc_time    sim_time;  /* local clock, advanced per derived frame       */
};

/* Seconds of simulated time the controller advances per transmit request.  Every
 * simulator has a notion of time; this controller runs no kernel (the derive is a
 * pure translate), so it keeps an sc_time it advances by hand when it derives a
 * frame.  Cross-node time sync is a separate, future concern. */
static const sc_core::sc_time CTRL_TICK(1, sc_core::SC_NS);

/* Build a can::frame {id u32@0, ide@4, op(Write)@5, dlc u16@6, data@8} from the
 * derived fields and broadcast it one-way on "can_tx".  Returns the downstream
 * send status. */
static int emit_frame(can_controller_sc *n, uint32_t id, uint16_t dlc, const uint8_t *payload)
{
    n->sim_time += CTRL_TICK;   /* the controller's local clock advances per frame */

    uint8_t frame[16];
    std::memset(frame, 0, sizeof(frame));
    std::memcpy(frame + 0, &id, 4);     /* txn::Locator (CAN id) */
    frame[4] = 0;                        /* can::Ide=Standard     */
    frame[5] = 0;                        /* txn::Operation=Write  */
    std::memcpy(frame + 6, &dlc, 2);    /* txn::Length (dlc)     */
    uint16_t ncopy = dlc <= 8 ? dlc : 8;
    if (payload && ncopy) std::memcpy(frame + 8, payload, ncopy);

    fss_carrier_t c;
    std::memset(&c, 0, sizeof(c));
    c.id        = FSS_CAN_ID;
    c.data_ptr  = frame;
    c.data_size = sizeof(frame);
    c.meta_ptr  = (void *)FSS_CAN_META;
    c.meta_size = sizeof(FSS_CAN_META);

    if (n->can_tx.send)
        return n->can_tx.send(n->can_tx.send_ctx, &c);
    return FSS_SEND_NO_RECEIVER;   /* downstream not bound yet */
}

/* Inbound on "tx": derive the CAN frame from the TLM register-write, then emit. */
static int tx_receive(void *self, fss_carrier_t *c)
{
    can_controller_sc *n = static_cast<can_controller_sc *>(self);
    if (!c || !c->data_ptr) return FSS_SEND_NO_RECEIVER;

    /* PATH 1 (fast): a same-process SystemC initiator's LIVE gp — zero copy.
     * The id-gate guarantees data_ptr is a live polymorphic object; the typeid
     * confirms it is our tlm_generic_payload (catches a cross-ABI DLL mismatch). */
    if (c->id == FSS_TLM_ID &&
        typeid(*static_cast<tlm::tlm_generic_payload *>(c->data_ptr))
            == typeid(tlm::tlm_generic_payload)) {
        auto *gp = static_cast<tlm::tlm_generic_payload *>(c->data_ptr);
        int rc = emit_frame(n,
                            static_cast<uint32_t>(gp->get_address()),
                            static_cast<uint16_t>(gp->get_data_length()),
                            gp->get_data_ptr());
        gp->set_response_status(tlm::TLM_OK_RESPONSE);   /* ack the initiator */
        n->fwd_count++;
        return rc;
    }

    /* PATH 2 (foreign): a flat TLM carrier that crossed a transport — resolve the
     * txn fields from the meta.  txn::Data is a pointer (the transport's
     * deserialize repointed it into a local buffer, valid for this call). */
    if (!c->meta_ptr) return FSS_SEND_NO_RECEIVER;
    uint8_t *region = static_cast<uint8_t *>(c->data_ptr);
    const void *m = c->meta_ptr; uint64_t ml = c->meta_size;
    uint32_t off_addr, off_len, off_data, off_status, sz;
    if (!fss_meta_resolve(n->cache, c->id, m, ml, "txn::Locator", &off_addr, &sz) ||
        !fss_meta_resolve(n->cache, c->id, m, ml, "txn::Length",  &off_len,  &sz) ||
        !fss_meta_resolve(n->cache, c->id, m, ml, "txn::Data",    &off_data, &sz)) {
        return FSS_SEND_NO_RECEIVER;   /* required field absent — reject */
    }
    uint64_t addr = 0; uint32_t len = 0; uint8_t *payload = nullptr;
    std::memcpy(&addr,    region + off_addr, sizeof(addr));
    std::memcpy(&len,     region + off_len,  sizeof(len));
    std::memcpy(&payload, region + off_data, sizeof(payload));   /* fss:local-ptr */

    int rc = emit_frame(n, static_cast<uint32_t>(addr), static_cast<uint16_t>(len), payload);

    /* Ack: write TLM_OK_RESPONSE (1) back into txn::Status if the carrier has it
     * (the cross-process write-back the transport ferries to the initiator). */
    if (fss_meta_resolve(n->cache, c->id, m, ml, "txn::Status", &off_status, &sz)) {
        int32_t ok = 1;   /* tlm::TLM_OK_RESPONSE */
        std::memcpy(region + off_status, &ok, sizeof(ok));
    }
    n->fwd_count++;
    return rc;
}

} // namespace

extern "C" FSS_EXPORT fss_node_t *fss_create(fss_transport_t * /*transport*/, const char * /*name*/)
{
    auto *n = static_cast<can_controller_sc *>(std::calloc(1, sizeof(can_controller_sc)));
    if (!n) return nullptr;
    n->tx.self    = n;
    n->tx.receive = tx_receive;
    n->cache      = fss_meta_cache_create();
    return reinterpret_cast<fss_node_t *>(n);
}

extern "C" FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    auto *n = reinterpret_cast<can_controller_sc *>(node);
    if (std::strcmp(endpoint_name, "tx") == 0)     return &n->tx;
    if (std::strcmp(endpoint_name, "can_tx") == 0) return &n->can_tx;
    return nullptr;
}

extern "C" FSS_EXPORT void fss_destroy(fss_node_t *node)
{
    auto *n = reinterpret_cast<can_controller_sc *>(node);
    if (n->cache) fss_meta_cache_destroy(n->cache);
    std::free(n);
}
