/*
 * target_paced.cpp — fss_can_target_paced_systemc: the time-sync bench's CAN
 * device — the clean can_target plus a free-running heartbeat so it has its OWN
 * clock and can PARTICIPATE in time-sync.
 *
 * The plain can_target is purely reactive (it advances no time of its own — it
 * only records the frames delivered to it).  A node with no autonomous clock
 * cannot participate in the windowed sync: it would suspend at its first quantum
 * and never reach its bound to hand a window back, stalling its peer.  This
 * subclass adds a heartbeat SC_THREAD that ticks on its own, so the device
 * advances independently and exchanges windows with the controller — making it a
 * first-class third timing node (the controller therefore has TWO timing peers:
 * the initiator upstream and this device downstream).
 *
 *   "can_rx"  inbound — can::frame (one-way), recorded by the base b_transport.
 *
 * Prints the standard CAN oracle on teardown (rx count + last id + last byte0).
 */
#include "fss/systemc_tlm/artefact.h"
#include "fss/artefact_abi.h"

#include "can_target.h"   /* base: records rx_count / last_id / last_byte0 */

#include <cstdint>
#include <cstdio>
#include <systemc>

namespace {

/* The device's intrinsic clock period (its "bus idle" tick).  Free-running so
 * the device's kernel advances time on its own and reaches each window bound. */
static const sc_core::sc_time DEV_TICK(8, sc_core::SC_US);

struct can_target_paced : can_target {
    SC_HAS_PROCESS(can_target_paced);
    explicit can_target_paced(sc_core::sc_module_name n) : can_target(n) {
        SC_THREAD(heartbeat);
    }

    void heartbeat() { for (;;) sc_core::wait(DEV_TICK); }

    ~can_target_paced() {
        std::printf("SC CAN TARGET PASS: rx=%llu last_id=0x%X last_b0=%u\n",
                    static_cast<unsigned long long>(rx_count), last_id, last_byte0);
        std::fflush(stdout);
    }
};

} // namespace

using artefact_t = fss::systemc_tlm::artefact<can_target_paced>;

extern "C" FSS_EXPORT fss_node_t *fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* "can_rx" (target socket) + standard "fss/sim" / "fss/time" / "fss/config". */
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(endpoint_name);
}

extern "C" FSS_EXPORT void fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
