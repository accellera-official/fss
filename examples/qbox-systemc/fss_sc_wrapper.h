/*
 * fss_sc_wrapper.h — SystemC sc_module wrapping an FSS in-proc plugin.
 *
 * Exposes the wrapped plugin's TLM bag-stream as a TLM-2.0
 * simple_target_socket so any SystemC initiator can talk to it
 * unchanged.  The wrapper translates between TLM-2.0 generic
 * payloads and bags carrying fss-community:tlm-fields/* descriptors.
 *
 * Plugin C ABI is the one declared in
 * examples/in-proc-plugin/include/fss_plugin.h.
 */

#pragma once

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_target_socket.h>

#include "../in-proc-plugin/include/fss_plugin.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/intern.h>
#include <fss/layout.h>
#include <fss/orchestration.h>
#include <fss/tlm-fields.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <iostream>
#include <stdexcept>
#include <string>

class fss_sc_wrapper : public sc_core::sc_module
{
public:
    tlm_utils::simple_target_socket<fss_sc_wrapper> target_socket;

    SC_HAS_PROCESS(fss_sc_wrapper);

    fss_sc_wrapper(sc_core::sc_module_name n, const std::string &plugin_path)
        : sc_core::sc_module(n)
        , target_socket("target_socket")
    {
        target_socket.register_b_transport(this, &fss_sc_wrapper::b_transport);
        load_plugin(plugin_path);
        send_lifecycle("fss-community:lifecycle/initialise");
        find_carrier_handler(); /* preferred path */
        prefill_bag();          /* legacy bag fallback */
        send_lifecycle("fss-community:lifecycle/start");
    }

    ~fss_sc_wrapper() override
    {
        if (plugin_node_ && plugin_destroy_) {
            send_lifecycle("fss-community:lifecycle/stop");
            send_lifecycle("fss-community:lifecycle/finalise");
            plugin_destroy_(plugin_node_);
        }
        if (carrier_handler_) {
            fss_carrier_free(&carrier_req_);
            fss_carrier_free(&carrier_resp_);
        }
        fss_bag_clear(&req_);
        fss_bag_clear(&resp_);
        if (dl_) dlclose(dl_);
    }

private:
    /* TLM-2.0 → FSS conversion.
     *
     * Carrier path: fill bench_tlm_payload_t fields in the pre-allocated
     * carrier and call the peer's carrier handler.  The peer dispatches
     * on layout id; if it matches the bench-tlm canonical layout it
     * casts directly to bench_tlm_payload_t — full FSS, near-native cost.
     *
     * Bag path retained as legacy fallback for plugins that don't yet
     * expose fss_plugin_carrier_handler. */
    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &delay)
    {
        (void)delay;

        /* ---- carrier path (preferred) -------------------------------- */
        if (carrier_handler_) {
            bench_tlm_payload_t *in  = (bench_tlm_payload_t *)carrier_req_.data_ptr;
            bench_tlm_payload_t *out = (bench_tlm_payload_t *)carrier_resp_.data_ptr;

            in->address   = (uint64_t)gp.get_address();
            in->size      = (uint32_t)gp.get_data_length();
            in->direction = gp.is_write() ? BENCH_TLM_DIR_WRITE
                                          : BENCH_TLM_DIR_READ;
            if (gp.is_write() && gp.get_data_length() <= sizeof(in->data)) {
                std::memcpy(in->data, gp.get_data_ptr(), gp.get_data_length());
            }
            carrier_handler_(plugin_node_, "tlm-in",
                             &carrier_req_, &carrier_resp_);
            if (gp.is_read() && gp.get_data_length() <= sizeof(out->data)) {
                std::memcpy(gp.get_data_ptr(), out->data, gp.get_data_length());
            }
            gp.set_response_status(
                out->status == (uint32_t)FSS_BASICS_STATUS_OK
                    ? tlm::TLM_OK_RESPONSE
                    : tlm::TLM_GENERIC_ERROR_RESPONSE);
            return;
        }

        /* ---- bag path: update pre-filled req_ in-place ---------------- */
        fss_tlm_address_t a { "system", (uint64_t)gp.get_address() };
        fss_bag_update_bytes(&req_, addr_idx_,    &a,                sizeof a);
        fss_bag_update_bytes(&req_, payload_idx_, gp.get_data_ptr(), gp.get_data_length());
        fss_bag_reset(&resp_);

        plugin_handler_(plugin_node_, "tlm-in", &req_, &resp_);

        fss_basics_status_t st = FSS_BASICS_STATUS_OTHER;
        fss_bag_get_basics_status(&resp_, &st);

        if (gp.is_read()) {
            const uint8_t *d = nullptr;
            size_t          dl = 0;
            if (fss_bag_get_tlm_payload(&resp_, &d, &dl) && d) {
                std::memcpy(gp.get_data_ptr(), d,
                            std::min(dl, (size_t)gp.get_data_length()));
            }
        }
        gp.set_response_status(
            st == FSS_BASICS_STATUS_OK
                ? tlm::TLM_OK_RESPONSE
                : tlm::TLM_GENERIC_ERROR_RESPONSE);
    }

    /* Discover the peer's carrier handler.  If found, allocate request
     * and response carriers using the canonical bench-tlm layout.  After
     * this, b_transport uses the carrier path. */
    void find_carrier_handler()
    {
        if (std::getenv("FSS_DISABLE_CARRIER")) return;

        auto get_handler =
            (fss_plugin_carrier_handler_t (*)(fss_plugin_node_t *))
            dlsym(dl_, "fss_plugin_carrier_handler");
        if (!get_handler) return;

        carrier_handler_ = get_handler(plugin_node_);
        if (!carrier_handler_) return;

        const fss_layout_t *layout = fss_plugin_bench_tlm_layout();
        fss_carrier_alloc(&carrier_req_,  layout);
        fss_carrier_alloc(&carrier_resp_, layout);
        std::fprintf(stderr,
            "[fss_sc_wrapper] carrier path enabled "
            "(layout_id=0x%016llx)\n",
            (unsigned long long)layout->id);
    }

    /* Build req_ once with all qname/version/encoding strings in the arena.
     * Record the field indices for address and payload so b_transport can
     * update just those two bytes in-place on every call. */
    void prefill_bag()
    {
        uint8_t dummy[4] = {0};
        fss_tlm_address_t a0 { "system", 0 };
        fss_tlm_size_t    z0 { 4 };
        fss_bag_set_tlm_address  (&req_, &a0);
        fss_bag_set_tlm_size     (&req_, &z0);
        fss_bag_set_tlm_direction(&req_, FSS_TLM_DIRECTION_WRITE);
        fss_bag_set_tlm_payload  (&req_, dummy, sizeof dummy);

        for (size_t i = 0; i < fss_bag_count(&req_); i++) {
            const fss_bag_field_t *f = fss_bag_field(&req_, i);
            if (std::strcmp(f->qname, "fss-community:tlm-fields/address") == 0)
                addr_idx_ = i;
            if (std::strcmp(f->qname, "fss-community:tlm-fields/payload") == 0)
                payload_idx_ = i;
        }
    }

    void send_lifecycle(const char *qname)
    {
        fss_bag_t cmd {}, ack {};
        fss_bag_add(&cmd, qname, "0.1.0", "raw", nullptr, 0);
        plugin_handler_(plugin_node_, "control", &cmd, &ack);
        fss_bag_clear(&cmd);
        fss_bag_clear(&ack);
    }

    void load_plugin(const std::string &path)
    {
        dl_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!dl_) throw std::runtime_error(dlerror());

        auto create =
            (fss_plugin_node_t *(*)(const char *, const fss_bag_t *))
            dlsym(dl_, "fss_plugin_create");
        auto handler_fn =
            (fss_plugin_stream_handler_t (*)(fss_plugin_node_t *))
            dlsym(dl_, "fss_plugin_handler");
        plugin_destroy_ =
            (void (*)(fss_plugin_node_t *)) dlsym(dl_, "fss_plugin_destroy");

        if (!create || !handler_fn || !plugin_destroy_) {
            throw std::runtime_error("plugin missing required entry points");
        }

        fss_bag_t bootstrap {};
        plugin_node_    = create("fss_sc_wrapped", &bootstrap);
        plugin_handler_ = handler_fn(plugin_node_);
        fss_bag_clear(&bootstrap);
    }

    void                       *dl_              = nullptr;
    fss_plugin_node_t          *plugin_node_     = nullptr;
    fss_plugin_stream_handler_t plugin_handler_  = nullptr;
    void (*plugin_destroy_)(fss_plugin_node_t *) = nullptr;

    /* Pre-filled request bag — built once in prefill_bag(), updated
     * in-place on every b_transport call via fss_bag_update_bytes(). */
    fss_bag_t req_  = {};
    fss_bag_t resp_ = {};
    size_t    addr_idx_    = 0;
    size_t    payload_idx_ = 0;

    /* Carrier path — preferred when the peer exposes
     * fss_plugin_carrier_handler. */
    fss_plugin_carrier_handler_t carrier_handler_ = nullptr;
    fss_carrier_t                carrier_req_     = {};
    fss_carrier_t                carrier_resp_    = {};
};
