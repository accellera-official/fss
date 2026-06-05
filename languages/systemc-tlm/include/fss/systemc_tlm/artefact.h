/*
 * fss/systemc_tlm/artefact.h — SystemC-TLM binding's artefact wrapper.
 *
 * Turns a sc_module class into an FSS-deployable artefact per the
 * artefact ABI convention in docs/spec/05-abi-conventions.md.  One
 * instance per loaded module: owns the SystemC kernel thread, walks
 * the SystemC hierarchy under top_ on get_endpoint(local_name), and
 * auto-wraps the discovered TLM target socket as an FSS endpoint
 * speaking the TLM carrier (known_carriers/tlm/).
 *
 * Lifecycle (bind-then-send, increment 1.6):
 *   fss_create       → constructs Module top(name) on the kernel thread,
 *                      then parks: the bind window is open.  Host thread
 *                      BLOCKS until top is constructed (constructed_ set).
 *   get_endpoint     → resolves the constructed hierarchy (sc_find_object
 *                      is safe pre-sc_start over the constructed tree).
 *                      get_endpoint("fss/sim") returns a binding-provided
 *                      standard control port; no model involvement needed.
 *   bind(local,"fss/sim") OR send_to("fss/sim", …) → a peer delivers a
 *                      sim::event carrier to the fss/sim control port.
 *   send_to("fss/config", config::param_request) → set a model CCI parameter
 *                      by name.  Sent in the bind window, so it is applied
 *                      pre-elaboration (the in-band replacement for any
 *                      C++ "configure" hook).  See config_receive.
 *   sim::event{Started} → closes the bind window:
 *                      sc_start(SC_ZERO_TIME) completes elaboration, then
 *                      sc_start() runs the kernel.  Host BLOCKS until
 *                      elaboration is done (elaborated_ set).
 *   sim::event{Stopped} → signals stop without destroy.
 *   fss_destroy      → signals stop (idempotent); joins kernel thread.
 *
 * Each DLL statically embeds its own SystemC and is loaded RTLD_LOCAL,
 * so sc_curr_simcontext is per-DLL.  TLM b_transport is called directly
 * on the target socket's fw interface from the wrapper's dispatch
 * SC_THREAD; the keep-alive SC_THREAD keeps the kernel running deltas
 * so cross-thread notifies from the host's send() are picked up
 * promptly.
 *
 * Endpoint discovery: get_endpoint("local_name") builds the full path
 * top_->name() + "." + local_name, calls sc_find_object, and wraps the
 * object as an FSS endpoint.  A socket's direction maps to the endpoint's
 * direction — the two halves of the symmetric endpoint:
 *
 *   TLM TARGET socket    → an endpoint that RECEIVES carriers.  Inbound:
 *                          a delivered carrier is turned into a b_transport
 *                          on the model's target socket (endpoint.receive).
 *   TLM INITIATOR socket  → an endpoint that SENDS carriers.  Outbound: the
 *                          model's own b_transport is bridged to a carrier
 *                          and pushed through endpoint.send (installed by
 *                          the transport at bind).  See initiator_stub.
 *
 * So a federation author does the same thing for either kind — get_endpoint
 * then bind — and the socket kind decides which way carriers flow.  On
 * success the wrapper caches and returns a stable fss_endpoint_t *; on a name
 * that is neither a target nor an initiator socket it returns nullptr.
 * (sc_signal and other endpoint kinds will be added as protocols need them.)
 */
#ifndef FSS_SYSTEMC_TLM_ARTEFACT_H
#define FSS_SYSTEMC_TLM_ARTEFACT_H

#include <systemc>
#include <tlm>

#include <cci_configuration>
#include <cci/utils/broker.h>

#include "fss/endpoint.h"
#include "fss/transport_abi.h"   /* FSS_SEND_* status codes */
#include "fss/known_carriers/tlm_id.h"   /* generated: FSS_TLM_ID / FSS_TLM_META */
#include "fss/c/meta.h"                  /* Path-B: resolve fields by qname */
#include "fss/core_protocols/sim.h"      /* generated: FSS_SIM_ID */
#include "fss/core_protocols/config.h"   /* generated: FSS_CONFIG_ID */
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace fss::systemc_tlm {

template <class Module>
class artefact {
public:
    explicit artefact(const char *name)
        : name_(name ? name : "fss_module")
    {
        kernel_ = std::thread([this]() { run(); });

        /* Block until the kernel thread has constructed Module.  After this the
         * bind window is open: sc_find_object over the constructed hierarchy is
         * safe, endpoints can be resolved, and configuration carriers may be
         * delivered to the fss/config control port (applied pre-elaboration).
         * Elaboration is deferred until start(). */
        std::unique_lock<std::mutex> lk(mu_);
        construct_cv_.wait(lk, [this] { return constructed_; });
    }

    ~artefact()
    {
        signal_stop();
        if (kernel_.joinable())
            kernel_.join();
        for (auto &e : endpoints_)
            if (e.cache) fss_meta_cache_destroy(e.cache);
    }

    artefact(const artefact &)            = delete;
    artefact &operator=(const artefact &) = delete;

    /*
     * Walk the SystemC hierarchy under top_ to find local_name
     * (e.g. "socket" or "mem.socket"), wrap the discovered TLM target
     * socket as an FSS endpoint, cache and return a stable pointer.
     * Returns nullptr if not found or not a TLM target socket.
     *
     * "fss/sim" is a standard control port provided by the binding
     * (not model-provided); it is returned on first call and cached.
     * Any other reserved "fss/" name returns nullptr (advertised by
     * presence — null means unsupported, per the spec).
     *
     * Called in the bind window (after construction, before start()).
     * Thread-safe w.r.t. the parked kernel thread: discovery uses
     * sc_find_object over the constructed hierarchy, valid pre-elaboration.
     */
    fss_endpoint_t *get_endpoint(const char *local_name)
    {
        if (!local_name) return nullptr;

        /* Standard control port: fss/sim (binding-provided, not model). */
        if (std::strcmp(local_name, "fss/sim") == 0) {
            if (!sim_port_ready_) {
                sim_port_.owner            = this;
                sim_port_.endpoint.self     = &sim_port_;
                sim_port_.endpoint.receive  = &artefact::sim_receive;
                sim_port_.endpoint.send     = nullptr;   /* artefact endpoints are inbound only */
                sim_port_.endpoint.send_ctx = nullptr;
                sim_port_ready_            = true;
            }
            return &sim_port_.endpoint;
        }

        /* Standard control port: fss/config (binding-provided, not model).
         * Receives config::param_request carriers and applies them to the
         * model's CCI parameters by name — see config_receive. */
        if (std::strcmp(local_name, "fss/config") == 0) {
            if (!config_port_ready_) {
                config_port_.owner            = this;
                config_port_.endpoint.self     = &config_port_;
                config_port_.endpoint.receive  = &artefact::config_receive;
                config_port_.endpoint.send     = nullptr;
                config_port_.endpoint.send_ctx = nullptr;
                config_port_ready_            = true;
            }
            return &config_port_.endpoint;
        }

        /* Cache lookup. */
        for (auto &e : endpoints_) {
            if (e.name == local_name) return &e.endpoint;
        }

        /* Build full hierarchical path. */
        if (!top_) return nullptr;
        std::string full_path = std::string(top_->name()) + "." + local_name;

        /* Walk the hierarchy. */
        sc_core::sc_object *obj = sc_core::sc_find_object(full_path.c_str());
        if (!obj) return nullptr;

        /* TLM TARGET socket → an endpoint that RECEIVES carriers (inbound:
         * carrier → the model's target socket via b_transport). */
        if (auto *tgt = dynamic_cast<tlm::tlm_base_target_socket_b<32> *>(obj)) {
            endpoints_.emplace_back();
            auto &e = endpoints_.back();
            e.name             = local_name;
            e.fw_if            = &tgt->get_base_interface();
            e.owner            = this;
            e.cache            = fss_meta_cache_create();
            e.endpoint.self     = &e;
            e.endpoint.receive  = &artefact::endpoint_receive;
            e.endpoint.send     = nullptr;   /* installed by the transport at bind */
            e.endpoint.send_ctx = nullptr;
            /* Bind the local bw counterpart so the model's target socket is a
             * bound SystemC port (the remote FSS peer is the real initiator).
             * The model carries no dummy initiator of its own.  Legal here: the
             * bind window is before sc_start completes elaboration. */
            e.bw_stub.reset(new target_bw_stub);
            tgt->get_base_port().bind(*e.bw_stub);
            return &e.endpoint;
        }

        /* TLM INITIATOR socket → an endpoint that SENDS carriers (outbound:
         * the model's b_transport → carrier → endpoint.send).  Bind the
         * model's initiator port to a fw stub that bridges b_transport to the
         * transport-installed send.  receive is null — nothing is delivered
         * inbound on an initiator endpoint.  Binding here is legal: we are in
         * the bind window, before sc_start completes elaboration. */
        if (auto *ini = dynamic_cast<tlm::tlm_base_initiator_socket_b<32> *>(obj)) {
            endpoints_.emplace_back();
            auto &e = endpoints_.back();
            e.name             = local_name;
            e.owner            = this;
            e.endpoint.self     = &e;
            e.endpoint.receive  = nullptr;   /* outbound endpoint: no inbound delivery */
            e.endpoint.send     = nullptr;   /* installed by the transport at bind */
            e.endpoint.send_ctx = nullptr;
            e.stub.reset(new initiator_stub);
            e.stub->ep = &e.endpoint;
            ini->get_base_port().bind(*e.stub);
            return &e.endpoint;
        }

        return nullptr;  /* neither a target nor an initiator socket */
    }

    /* Close the bind window: signal the kernel to elaborate + run, and
     * block until elaboration is complete (so subsequent sends are valid). */
    void start()
    {
        {
            std::lock_guard<std::mutex> lk(mu_);
            started_ = true;
        }
        start_cv_.notify_all();
        std::unique_lock<std::mutex> lk(mu_);
        elaborated_cv_.wait(lk, [this] { return elaborated_; });
    }

private:
    /* One request pushed by the host thread, drained by dispatch_thread. */
    struct request {
        tlm::tlm_fw_transport_if<> *fw_if;
        tlm::tlm_generic_payload   *gp;
        std::mutex                 *mu;
        std::condition_variable    *cv;
        bool                       *done;
    };

    /* Outbound bridge for an INITIATOR socket.  Implements the TLM forward
     * interface; the model's initiator socket binds to it (get_endpoint does
     * the bind).  When the model calls b_transport, this wraps the live
     * generic payload in a Path-1 TLM carrier (data_ptr IS the gp) and
     * delivers it via the endpoint's transport-installed send.  The peer sets
     * the response on the same gp (shared in-proc), so b_transport returns
     * with it populated — the exact mirror of endpoint_receive's fast path. */
    struct initiator_stub : tlm::tlm_fw_transport_if<> {
        fss_endpoint_t *ep = nullptr;

        void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &) override
        {
            fss_carrier_t c;
            c.id        = FSS_TLM_ID;
            c.data_ptr  = &gp;                 /* Path 1: data_ptr IS the live gp */
            c.data_size = sizeof(&gp);
            c.meta_ptr  = (void *)FSS_TLM_META;
            c.meta_size = FSS_TLM_META_LEN;
            if (ep && ep->send)
                ep->send(ep->send_ctx, &c);    /* out to the bound peer */
            else
                gp.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);  /* unbound */
        }

        /* b_transport-only bridge; the rest of the fw interface is stubbed. */
        tlm::tlm_sync_enum nb_transport_fw(tlm::tlm_generic_payload &,
                                           tlm::tlm_phase &, sc_core::sc_time &) override
        { return tlm::TLM_COMPLETED; }
        bool get_direct_mem_ptr(tlm::tlm_generic_payload &, tlm::tlm_dmi &) override
        { return false; }
        unsigned int transport_dbg(tlm::tlm_generic_payload &) override
        { return 0; }
    };

    /* Backward stub bound to a model TARGET socket's base port.  A TLM target
     * socket must be bound to an initiator for SystemC elaboration (the bw
     * channel: nb responses / invalidate_direct_mem_ptr).  In an FSS artefact
     * the real initiator is the REMOTE peer, which the FSS bind reaches by a
     * callback — not a SystemC port binding — so the model's target socket
     * would be left unbound.  The wrapper therefore binds this local bw stub to
     * it (the exact mirror of initiator_stub, which the wrapper binds to a
     * model INITIATOR socket).  The model needs no scaffolding of its own.
     * Forward delivery still goes via the target's fw interface (fw_if). */
    struct target_bw_stub : tlm::tlm_bw_transport_if<> {
        tlm::tlm_sync_enum nb_transport_bw(tlm::tlm_generic_payload &,
                                           tlm::tlm_phase &, sc_core::sc_time &) override
        { return tlm::TLM_COMPLETED; }
        void invalidate_direct_mem_ptr(sc_dt::uint64, sc_dt::uint64) override {}
    };

    struct endpoint_entry {
        std::string                  name;
        fss_endpoint_t               endpoint;
        tlm::tlm_fw_transport_if<>  *fw_if = nullptr;  /* target: resolved fw interface */
        std::unique_ptr<initiator_stub>  stub;          /* initiator socket: outbound bridge */
        std::unique_ptr<target_bw_stub>  bw_stub;       /* target socket: bw bind for elaboration */
        artefact                    *owner = nullptr;   /* back-pointer to wrapper */
        fss_meta_cache_t            *cache = nullptr;    /* (id,qname)→offset, foreign carriers */
    };

    /* Static receive callback (fss_carrier_fn): self is endpoint_entry *.
     * Returns FSS_SEND_OK once dispatched, or a reason if rejected. */
    static int endpoint_receive(void *self, fss_carrier_t *carrier)
    {
        auto *entry = static_cast<endpoint_entry *>(self);
        if (!entry || !carrier) return FSS_SEND_NO_RECEIVER;
        if (!entry->fw_if || !entry->owner || !carrier->data_ptr) return FSS_SEND_NO_RECEIVER;

        auto *art = entry->owner;

        tlm::tlm_generic_payload  local;   /* used only on the foreign path */
        tlm::tlm_generic_payload *gp;      /* what we dispatch */

        uint8_t *data            = nullptr;
        uint32_t off_status      = 0;
        uint32_t off_dmi         = 0;
        bool     write_back_stat = false;
        bool     have_dmi        = false;

        if (carrier->id == FSS_TLM_ID) {
            /* PATH 1 (fast): in-proc TLM — data_ptr IS a live generic payload.
             * static_cast and dispatch it directly: no copy, no field walk, no
             * write-back (the response is set on the real gp, which the sender
             * shares).  FSS reduces to this one compare + cast. */
            gp = static_cast<tlm::tlm_generic_payload *>(carrier->data_ptr);
        } else {
            /* Foreign carrier: resolve the txn:: fields from the meta by qname,
             * cached by (id,qname) — cache hit = path 3, miss = path 4 — then
             * eager-populate a vanilla payload (copy the scalar header, alias
             * the data pointer).  Reject if the meta is absent or a required
             * field isn't there; never reinterpret unknown bytes. */
            if (!carrier->meta_ptr) return FSS_SEND_NO_RECEIVER;
            data = static_cast<uint8_t *>(carrier->data_ptr);
            const void *m = carrier->meta_ptr; uint64_t ml = carrier->meta_size;
            auto *cache = entry->cache;
            uint32_t off_cmd, off_addr, off_len, off_data, sz;
            if (!fss_meta_resolve(cache, carrier->id, m, ml, "txn::Operation", &off_cmd,  &sz) ||
                !fss_meta_resolve(cache, carrier->id, m, ml, "txn::Locator",   &off_addr, &sz) ||
                !fss_meta_resolve(cache, carrier->id, m, ml, "txn::Length",    &off_len,  &sz) ||
                !fss_meta_resolve(cache, carrier->id, m, ml, "txn::Data",      &off_data, &sz)) {
                return FSS_SEND_NO_RECEIVER;  /* required field absent — reject */
            }
            write_back_stat = fss_meta_resolve(cache, carrier->id, m, ml, "txn::Status", &off_status, &sz) != 0;

            uint32_t command = 0, length = 0;
            uint64_t address = 0;
            uint8_t *payload = nullptr;
            std::memcpy(&command, data + off_cmd,  sizeof(command));
            std::memcpy(&address, data + off_addr, sizeof(address));
            std::memcpy(&length,  data + off_len,  sizeof(length));
            std::memcpy(&payload, data + off_data, sizeof(payload));

            local.set_command(static_cast<tlm::tlm_command>(command)); /* 0/1/2 map exactly */
            local.set_address(address);
            local.set_data_ptr(payload);            /* alias — no payload copy */
            local.set_data_length(length);

            /* Optional fields: populate when present, use sensible defaults otherwise. */
            uint32_t off_sw, off_be, off_be_len;
            bool have_sw     = fss_meta_resolve(cache, carrier->id, m, ml, "txn::StreamingWidth",   &off_sw,     &sz) != 0;
            bool have_be     = fss_meta_resolve(cache, carrier->id, m, ml, "txn::ByteEnable",       &off_be,     &sz) != 0;
            bool have_be_len = fss_meta_resolve(cache, carrier->id, m, ml, "txn::ByteEnableLength", &off_be_len, &sz) != 0;
            have_dmi         = fss_meta_resolve(cache, carrier->id, m, ml, "txn::DmiAllowed",       &off_dmi,    &sz) != 0;
            /* tlm::GpOption is not resolved: it has no meaning on b_transport. */

            if (have_sw) {
                uint32_t sw = 0; std::memcpy(&sw, data + off_sw, sizeof(sw));
                local.set_streaming_width(sw);
            } else {
                local.set_streaming_width(length);
            }

            if (have_be && have_be_len) {
                uint32_t be_len = 0; std::memcpy(&be_len, data + off_be_len, sizeof(be_len));
                uint8_t *be_ptr = nullptr; std::memcpy(&be_ptr, data + off_be, sizeof(be_ptr));
                local.set_byte_enable_ptr(be_len ? be_ptr : nullptr);
                local.set_byte_enable_length(be_len);
            } else {
                local.set_byte_enable_ptr(nullptr);
                local.set_byte_enable_length(0);
            }

            if (have_dmi) {
                uint8_t dv = 0; std::memcpy(&dv, data + off_dmi, sizeof(dv));
                local.set_dmi_allowed(dv != 0);
            } else {
                local.set_dmi_allowed(false);
            }
            local.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
            gp = &local;
        }

        /* Dispatch gp on the kernel thread (cross-kernel hop), wait for it. */
        std::mutex              cm;
        std::condition_variable cv;
        bool                    done = false;

        request r{ entry->fw_if, gp, &cm, &cv, &done };
        {
            std::lock_guard<std::mutex> lk(art->queue_mu_);
            art->queue_.push_back(r);
        }
        /* Delta-cycle notify wakes the dispatch SC_THREAD on the kernel side;
         * the keep-alive SC_THREAD keeps the kernel running deltas so the
         * notify is picked up promptly. */
        art->work_event_->notify(sc_core::SC_ZERO_TIME);

        {
            std::unique_lock<std::mutex> lk(cm);
            cv.wait(lk, [&done] { return done; });
        }

        if (write_back_stat) {
            int32_t st = static_cast<int32_t>(gp->get_response_status());
            std::memcpy(data + off_status, &st, sizeof(st));
        }
        if (have_dmi) {
            uint8_t d = gp->is_dmi_allowed() ? 1 : 0;
            std::memcpy(data + off_dmi, &d, sizeof(d));
        }
        return FSS_SEND_OK;
    }

    /* --- fss/sim standard control port ----------------------------------- */

    /* Minimal struct whose address serves as the endpoint's self pointer.
     * Kept separate from endpoint_entry to avoid confusion with data endpoints. */
    struct sim_port {
        fss_endpoint_t  endpoint;
        artefact       *owner = nullptr;
    };

    /* Static receive callback for the fss/sim control port.
     * self is sim_port *.  Dispatches lifecycle events:
     *   EventCode 2 (Started) → start(): elaborate + run.
     *   EventCode 5 (Stopped) → signal_stop(): stop without destroy.
     * EventCode values from sim::EventCode.default_encoding in
     * atoms/sim/EventCode.libsonnet; not emitted by fss_compile.py. */
    static int sim_receive(void *self, fss_carrier_t *carrier)
    {
        auto *sp = static_cast<sim_port *>(self);
        if (!sp || !sp->owner || !carrier) return FSS_SEND_NO_RECEIVER;
        if (carrier->id != FSS_SIM_ID || !carrier->data_ptr) return FSS_SEND_NO_RECEIVER;

        uint32_t code = 0;
        /* EventCode is at byte_offset 0, size 4 (see core_protocols/sim-events/event.jsonnet). */
        std::memcpy(&code, static_cast<uint8_t *>(carrier->data_ptr), sizeof(code));

        if (code == 2)      /* sim::EventCode::Started */
            sp->owner->start();
        else if (code == 5) /* sim::EventCode::Stopped */
            sp->owner->signal_stop();
        return FSS_SEND_OK;
    }

    /* --- fss/config standard control port -------------------------------- */

    struct config_port {
        fss_endpoint_t  endpoint;
        artefact       *owner = nullptr;
    };

    /* Static receive callback for the fss/config control port (self is
     * config_port *).  Applies a config::param_request carrier to the model's
     * CCI parameters by name.  Sent in the bind window (before Started), so the
     * value is set pre-elaboration.  See docs/spec/05-abi-conventions.md. */
    static int config_receive(void *self, fss_carrier_t *carrier)
    {
        auto *cp = static_cast<config_port *>(self);
        if (!cp || !cp->owner || !carrier) return FSS_SEND_NO_RECEIVER;
        if (carrier->id != FSS_CONFIG_ID || !carrier->data_ptr) return FSS_SEND_NO_RECEIVER;
        return cp->owner->apply_config(carrier);
    }

    /* config::param_request field offsets (core_protocols/config/param_request.jsonnet,
     * confirmed by the generated FSS_CONFIG_META): OpCode u32@0; ParamName
     * (fss:local-ptr-nul, char*)@8; ParamValue (opaque, 40 bytes)@16;
     * Status u32@56. */
    enum : uint32_t {
        CFG_OFF_OPCODE     = 0,
        CFG_OFF_PARAM_NAME = 8,
        CFG_OFF_PARAM_VALUE= 16,
        CFG_OFF_STATUS     = 56,
    };
    enum : uint32_t { CFG_OP_GET = 0, CFG_OP_SET = 1, CFG_OP_DESCRIBE = 2 };
    enum : int32_t  { CFG_OK = 0, CFG_NOT_FOUND = 1, CFG_TYPE_MISMATCH = 2, CFG_READ_ONLY = 3 };

    /* Set a named CCI parameter from the carrier (member: has the broker).
     * v0.1: integer values only (ParamValue's leading 8 bytes, little-endian) —
     * typed config::ParamValue is deferred in the spec.  Writes Status back. */
    int apply_config(fss_carrier_t *carrier)
    {
        auto    *data   = static_cast<uint8_t *>(carrier->data_ptr);
        uint32_t opcode = 0;
        std::memcpy(&opcode, data + CFG_OFF_OPCODE, sizeof(opcode));

        /* ParamName is a NUL-terminated string pointer (in-process local-ptr). */
        const char *pname = nullptr;
        std::memcpy(&pname, data + CFG_OFF_PARAM_NAME, sizeof(pname));

        int32_t status = CFG_OK;
        if (opcode != CFG_OP_SET || !pname || !broker_if_) {
            status = CFG_NOT_FOUND;   /* only Set is implemented in v0.1 */
        } else {
            /* Parameter name is relative to the model; CCI names are
             * hierarchical under the top module's name. */
            std::string full = std::string(name_) + "." + pname;
            uint64_t    value = 0;
            std::memcpy(&value, data + CFG_OFF_PARAM_VALUE, sizeof(value)); /* LE int */

            cci::cci_param_untyped_handle h =
                broker_if_->get_param_handle(full, cci::cci_originator("fss/config"));
            if (!h.is_valid())
                status = CFG_NOT_FOUND;
            else
                h.set_cci_value(cci::cci_value(static_cast<sc_dt::int64>(value)));
        }

        std::memcpy(data + CFG_OFF_STATUS, &status, sizeof(status));
        return FSS_SEND_OK;
    }

    /* Signal the kernel to stop, without destroying.  Idempotent:
     * stop_flag_ is atomic; calling twice is harmless.  Also unblocks
     * run() if it is still parked in the bind window. */
    void signal_stop()
    {
        /* Hold mu_ across the work_event_ notify: ~wrapper_hub clears
         * work_event_ under the same lock immediately before the event is
         * destroyed, so this can never notify a dangling event. */
        std::lock_guard<std::mutex> lk(mu_);
        stop_flag_.store(true, std::memory_order_release);
        started_ = true;   /* unblock run() if still parked in the bind window */
        start_cv_.notify_all();
        if (work_event_)
            work_event_->notify(sc_core::SC_ZERO_TIME);
    }

    /* --- kernel thread ---------------------------------------------------- */

    /* Small sc_module that owns the dispatch + keep-alive SC_THREADs and
     * the shared sc_event.  Constructed in run() alongside Module top. */
    struct wrapper_hub : sc_core::sc_module {
        sc_core::sc_event   work_event;
        artefact           *owner;

        explicit wrapper_hub(sc_core::sc_module_name n, artefact *a)
            : sc_core::sc_module(n), owner(a)
        {
            SC_THREAD(dispatch_thread);
            SC_THREAD(keep_alive_thread);
        }

        /* work_event_ aliases this->work_event, which lives on the kernel
         * thread's stack (run()).  When the kernel thread leaves run() — normal
         * stop or exception unwind — the hub is destroyed.  Clear the alias
         * under owner->mu_ before work_event itself is destroyed, so a
         * concurrent signal_stop() (e.g. from fss_destroy after the kernel has
         * already stopped) can never notify a destroyed event. */
        ~wrapper_hub() override
        {
            std::lock_guard<std::mutex> lk(owner->mu_);
            owner->work_event_ = nullptr;
        }

        void dispatch_thread()
        {
            while (true) {
                wait(work_event);

                if (owner->stop_flag_.load(std::memory_order_acquire)) {
                    sc_core::sc_stop();
                    return;
                }

                std::deque<request> local;
                {
                    std::lock_guard<std::mutex> lk(owner->queue_mu_);
                    local.swap(owner->queue_);
                }
                for (auto &r : local) {
                    sc_core::sc_time delay = sc_core::SC_ZERO_TIME;
                    r.fw_if->b_transport(*r.gp, delay);
                    {
                        std::lock_guard<std::mutex> lk(*r.mu);
                        *r.done = true;
                    }
                    r.cv->notify_all();
                }
            }
        }

        void keep_alive_thread()
        {
            while (!owner->stop_flag_.load(std::memory_order_acquire)) {
                wait(sc_core::sc_time(1, sc_core::SC_MS));
            }
            work_event.notify(sc_core::SC_ZERO_TIME);
        }
    };

    void run() noexcept
    {
        try {
            /* === SystemC context: this binding CREATES its own ===============
             *
             * A transport instantiates an artefact by dlopen + fss_create (see
             * fss/artefact_abi.h).  For a SystemC model that means standing up a
             * simulation kernel.  Four deployment cases:
             *   (1) in-process, INSIDE an existing SystemC context (the artefact
             *       shares the host's SystemC runtime) — a kernel already exists.
             *   (2) in-process, NO SystemC context — need one.
             *   (3) in-machine (forked for SHM) — own process, need one.
             *   (4) remote (e.g. zenoh, far end) — own process, need one.
             * Cases 2/3/4 (almost everything) need a fresh context; only (1)
             * could reuse the host's.
             *
             * This binding ALWAYS creates its own — deliberately, for now: it is
             * correct for 2/3/4, and (1) requires sharing the host's SystemC
             * runtime, which the current per-DLL static-SystemC + RTLD_LOCAL
             * packaging does not do (each artefact gets its own simcontext).
             *
             * OPTIMISATION (deferred): in case (1) the binding could detect a
             * live host kernel and NOT create its own — skip the kernel thread,
             * the sc_start below, AND the broker registration (a second global
             * broker would clash), instead registering Module into the host's
             * hierarchy and riding the host's elaboration.  A best-effort check
             * is `sc_core::sc_is_running()` / `sc_core::sc_get_status()` once the
             * runtime is shared; doing this *safely* whether or not a context
             * exists is precisely what psystemc provides.  Vanilla + always-
             * create is the v0.1 decision; this is the seam to revisit.
             *
             * NB: there is no explicit "create context" call — vanilla SystemC's
             * sc_simcontext is a lazily-created global singleton, brought into
             * being by constructing the first sc_module (Module top, below) and
             * driven by sc_start().  The broker registration assumes we own the
             * context; under the case-(1) optimisation it must be gated too. */
            broker_if_ = new cci_utils::broker("global_broker");
            cci::cci_register_broker(broker_if_);

            Module top(name_.c_str());   /* first sc_module → implicitly creates our simcontext */

            wrapper_hub hub("_fss_hub", this);
            work_event_ = &hub.work_event;

            /* Bind window: publish top_, signal host.  Do NOT elaborate yet. */
            {
                std::lock_guard<std::mutex> lk(mu_);
                top_         = &top;
                constructed_ = true;
            }
            construct_cv_.notify_all();

            /* Wait for the host to close the bind window — a sim::event{Started}
             * delivered to the fss/sim standard endpoint (or destruction before
             * start). */
            {
                std::unique_lock<std::mutex> lk(mu_);
                start_cv_.wait(lk, [this] {
                    return started_ || stop_flag_.load(std::memory_order_acquire);
                });
            }
            if (!stop_flag_.load(std::memory_order_acquire)) {
                sc_core::sc_start(sc_core::SC_ZERO_TIME);   /* complete elaboration */
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    elaborated_ = true;
                }
                elaborated_cv_.notify_all();
                sc_core::sc_start();                        /* run until sc_stop */
            }

        } catch (const sc_core::sc_report &e) {
            std::cerr << "[fss::systemc_tlm] sc_report: " << e.what() << "\n";
        } catch (const std::exception &e) {
            std::cerr << "[fss::systemc_tlm] exception: " << e.what() << "\n";
        }
        /* Ensure host is never left blocking on either cv. */
        {
            std::lock_guard<std::mutex> lk(mu_);
            constructed_ = true;
            elaborated_  = true;
        }
        construct_cv_.notify_all();
        elaborated_cv_.notify_all();
    }

    /* --- state ------------------------------------------------------------ */

    std::string                 name_;

    /* Set in run() before constructed_ is set; read-only afterwards. */
    Module                     *top_        = nullptr;
    sc_core::sc_event          *work_event_ = nullptr;
    cci::cci_broker_if         *broker_if_  = nullptr;   /* for fss/config */

    /* Shared dispatch queue (host thread pushes, kernel thread drains). */
    std::deque<request>         queue_;
    std::mutex                  queue_mu_;
    std::atomic<bool>           stop_flag_{false};

    /* Endpoint cache; deque for stable element addresses. */
    std::deque<endpoint_entry>  endpoints_;

    /* fss/sim + fss/config standard control ports (binding-provided). */
    sim_port                    sim_port_{};
    bool                        sim_port_ready_ = false;
    config_port                 config_port_{};
    bool                        config_port_ready_ = false;

    std::thread                 kernel_;
    std::mutex                  mu_;
    std::condition_variable     construct_cv_;
    bool                        constructed_ = false;
    bool                        started_     = false;
    bool                        elaborated_  = false;
    std::condition_variable     start_cv_;
    std::condition_variable     elaborated_cv_;
};

} // namespace fss::systemc_tlm

#endif
