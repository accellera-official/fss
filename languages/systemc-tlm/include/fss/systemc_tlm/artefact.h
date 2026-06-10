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
 * SC_THREAD.  The host's send() crosses the thread boundary by ringing a
 * suspending sc_prim_channel doorbell (async_request_update) — the only
 * thread-safe way to poke the kernel from a foreign thread — so the kernel
 * OS-blocks waiting for work rather than spinning a keep-alive thread.
 * See wrapper_hub::doorbell.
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
#include "fss/known_carriers/tlm_id.h"   /* generated: FSS_TLM_ID / FSS_TLM_META (the live, TypeId-bearing carrier) */
#include "fss/c/meta.h"                  /* Path-B: resolve fields by qname */
#include "fss/core_protocols/sim.h"      /* generated: FSS_SIM_ID */
#include "fss/core_protocols/config.h"   /* generated: FSS_CONFIG_ID */
#include "fss/core_protocols/time_sync.h" /* generated: FSS_TIME_ID */
#include "fss/systemc_tlm/sc_sync_window.h" /* vendored: kernel time-window gate */

#include <tlm_utils/tlm_quantumkeeper.h>
#include <memory>
#include <cstdint>
#include <cstddef>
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
#include <typeinfo>

namespace fss::systemc_tlm {

/* The TLM carrier id (FSS_TLM_ID) is the COMPLETE live carrier: the txn:: fields
 * at their real tlm_generic_payload offsets PLUS a core::TypeId atom (the vtable
 * marker at offset 0).  It is a static compile-time constant — the TypeId atom
 * is in the meta structurally, so id == hash(meta) holds with no runtime
 * stamping.
 *
 * Two safety layers let an in-proc peer cast data_ptr straight to the live GP:
 *   1. id == FSS_TLM_ID — a cheap, NON-dereferencing gate.  Because core::TypeId
 *      is in the hash, this id means "the live form."  A wire transport drops the
 *      non_serializable TypeId atom and re-hashes to a DIFFERENT (flat) id, so a
 *      serialised carrier never carries FSS_TLM_ID → the cast is only ever
 *      attempted on a genuine live object, never on flat bytes.
 *   2. typeid(*gp) == typeid(tlm_generic_payload) — a runtime RTTI confirm THROUGH
 *      the vtable the TypeId atom points at.  Catches the one case the id can't:
 *      two DLLs in one process compiled against different SystemC ABIs that share
 *      the carrier shape (same id, different layout).  Proven to work across
 *      RTLD_LOCAL .dylibs.  On mismatch we fall back to the meta-walk path. */
inline bool tlm_is_live(const fss_carrier_t *c)
{
    if (c->id != FSS_TLM_ID || !c->data_ptr) return false;
    /* Safe: the id gate guarantees data_ptr is a live polymorphic object, so the
     * vptr read by typeid is valid.  Confirm it is OUR tlm_generic_payload. */
    return typeid(*static_cast<tlm::tlm_generic_payload *>(c->data_ptr))
           == typeid(tlm::tlm_generic_payload);
}

/* Optional model hooks.  A wrapped SystemC module that needs to EMIT a typed FSS
 * carrier (one the binding can't auto-bridge from a TLM socket — e.g. a CAN
 * controller deriving a can::frame) inherits fss_model_hooks and, in fss_attach,
 * declares its outbound endpoint(s) via the fss_emitter the binding passes.  It
 * keeps the returned endpoint pointer and sends on it from its own process
 * (b_transport).  Models that don't emit a custom carrier ignore this entirely
 * (the binding dynamic_casts and no-ops), so existing models are unaffected. */
struct fss_emitter {
    /* Create a bare OUTBOUND endpoint named `name` (receive=null; send installed
     * by the transport at bind, advertised via get_endpoint).  Stable pointer. */
    virtual fss_endpoint_t *declare_outbound(const char *name) = 0;
    virtual ~fss_emitter() = default;
};
struct fss_model_hooks {
    /* Called once, after construction, before elaboration: declare outbounds. */
    virtual void fss_attach(fss_emitter & /*binding*/) {}
    virtual ~fss_model_hooks() = default;
};

template <class Module>
class artefact : public fss_emitter {
    struct endpoint_entry;   /* defined below; referenced by new_endpoint() */
public:
    explicit artefact(const char *name)
        : name_(name ? name : "")
    {
        /* A deployable artefact instance must be named: the name roots the
         * SystemC hierarchy (Module top(name_)) and prefixes CCI parameter
         * paths in fss/config.  An absent/empty name is a deployment error,
         * not something to paper over with a default. */
        if (name_.empty())
            SC_REPORT_FATAL("fss/systemc_tlm",
                            "artefact instance name must be non-empty");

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
    /* fss_emitter: create a bare outbound endpoint the model emits on.  It joins
     * endpoints_, so get_endpoint(name) returns it (its cache-lookup runs before
     * socket discovery) and the host binds its send. */
    fss_endpoint_t *declare_outbound(const char *name) override
    {
        auto &e = new_endpoint(name);
        e.endpoint.receive = nullptr;   /* outbound: no inbound delivery */
        return &e.endpoint;
    }

    fss_endpoint_t *get_endpoint(const char *local_name)
    {
        if (!local_name) return nullptr;

        /* Standard control ports (binding-provided, not model): resolved and
         * cached on first request.  Any other reserved "fss/" name returns
         * nullptr (advertised by presence — null means unsupported). */
        if (std::strcmp(local_name, "fss/sim") == 0)
            return ready_control_port(sim_port_, sim_port_ready_,
                                      &artefact::sim_receive);
        if (std::strcmp(local_name, "fss/config") == 0)
            return ready_control_port(config_port_, config_port_ready_,
                                      &artefact::config_receive);
        if (std::strcmp(local_name, "fss/time") == 0)
            return ready_control_port(time_port_, time_port_ready_,
                                      &artefact::time_receive);

        /* Cache lookup. */
        for (auto &e : endpoints_) {
            if (e.name == local_name) return &e.endpoint;
        }

        /* Walk the hierarchy ONCE, then classify the object by socket kind. */
        if (!top_) return nullptr;
        std::string full_path = std::string(top_->name()) + "." + local_name;
        sc_core::sc_object *obj = sc_core::sc_find_object(full_path.c_str());
        if (!obj) return nullptr;

        /* TLM TARGET socket → an endpoint that RECEIVES carriers (inbound:
         * carrier → the model's target socket via b_transport).  The base-class
         * cast also matches multi_passthrough_target_socket and any other
         * socket deriving from tlm_base_target_socket_b<32> with the default
         * transport interfaces — they need no dedicated branch.  Bind a local
         * bw stub so the model's target socket is a bound SystemC port (the real
         * initiator is the REMOTE FSS peer, reached by callback, not a port
         * binding).  Legal here: the bind window is before sc_start completes
         * elaboration. */
        if (auto *tgt = dynamic_cast<tlm::tlm_base_target_socket_b<32> *>(obj)) {
            auto &e = new_endpoint(local_name);
            e.fw_if            = &tgt->get_base_interface();
            e.cache            = fss_meta_cache_create();
            e.endpoint.receive = &artefact::endpoint_receive;
            e.bw_stub.reset(new target_bw_stub);
            tgt->get_base_port().bind(*e.bw_stub);
            return &e.endpoint;
        }

        /* TLM INITIATOR socket → an endpoint that SENDS carriers (outbound: the
         * model's b_transport → carrier → endpoint.send).  Bind the model's
         * initiator port to a fw stub that bridges b_transport to the transport-
         * installed send; receive is null (nothing is delivered inbound on an
         * initiator endpoint).  The base cast likewise matches the multi-socket
         * initiators.  Binding here is legal: we are in the bind window. */
        if (auto *ini = dynamic_cast<tlm::tlm_base_initiator_socket_b<32> *>(obj)) {
            auto &e = new_endpoint(local_name);
            e.endpoint.receive = nullptr;   /* outbound endpoint: no inbound delivery */
            e.stub.reset(new initiator_stub);
            e.stub->ep = &e.endpoint;
            ini->get_base_port().bind(*e.stub);
            return &e.endpoint;
        }

        return nullptr;  /* neither a target nor an initiator socket */
    }

private:
    /* Lazily initialise a binding-provided control port (fss/sim, fss/config)
     * and return its endpoint.  The two ports share an identical inbound-only
     * shape — owner back-pointer, self pointer, a static receive callback, no
     * outbound send — differing only in which callback they carry. */
    template <class Port>
    fss_endpoint_t *ready_control_port(Port &p, bool &ready, fss_carrier_fn rx)
    {
        if (!ready) {
            p.owner             = this;
            p.endpoint.self     = &p;
            p.endpoint.receive  = rx;
            p.endpoint.send     = nullptr;   /* artefact endpoints are inbound only */
            p.endpoint.send_ctx = nullptr;
            ready = true;
        }
        return &p.endpoint;
    }

    /* Append a fresh data endpoint_entry for local_name with the fields common
     * to both socket directions set (name, owner, self back-pointer, send/
     * send_ctx null until the transport binds).  The caller fills the
     * direction-specific bits.  endpoints_ is a deque, so the returned
     * reference's address stays stable across later appends. */
    endpoint_entry &new_endpoint(const char *local_name)
    {
        endpoints_.emplace_back();
        auto &e = endpoints_.back();
        e.name              = local_name;
        e.owner             = this;
        e.endpoint.self     = &e;
        e.endpoint.send     = nullptr;   /* installed by the transport at bind */
        e.endpoint.send_ctx = nullptr;
        return e;
    }

public:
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
            c.id        = FSS_TLM_ID;          /* the live, TypeId-bearing carrier */
            c.data_ptr  = &gp;                 /* Path 1: data_ptr IS the live gp */
            /* FSS_TLM_META describes the GP's REAL offsets + the core::TypeId
             * marker, so an in-proc peer casts (id match + typeid confirm) while a
             * wire transport can walk the live object — read each field at its real
             * offset, inline txn::Data, drop the non_serializable TypeId, re-hash to
             * the flat id.  data_size spans the whole object for the serialiser. */
            c.data_size = sizeof(tlm::tlm_generic_payload);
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

    /* Is the carrier's txn::Data field carried INLINE (layout "") rather than as
     * an fss:local-ptr?  The TLM GP carrier passes Data by pointer (the slot
     * holds the payload's address); can::frame carries ≤8 inline bytes (the slot
     * IS the payload).  Read the layout from the meta so endpoint_receive aliases
     * the payload the right way.  Not found → treat as pointer (the TLM default). */
    static bool data_is_inline(const void *meta, uint64_t meta_size)
    {
        int n = fss_meta_field_count(meta, meta_size);
        for (int i = 0; i < n; ++i) {
            fss_meta_field_t f;
            if (!fss_meta_field_at(meta, meta_size, i, &f)) break;
            if (std::strcmp(f.qname, "txn::Data") == 0)
                return f.layout[0] == '\0';
        }
        return false;
    }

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

        if (tlm_is_live(carrier)) {
            /* PATH 1 (fast): in-proc TLM — data_ptr IS a live generic payload.
             * tlm_is_live() gated on id == FSS_TLM_ID (the live, TypeId-bearing
             * carrier — a flat/wire carrier has a different id) AND confirmed via
             * typeid== through the vtable that core::TypeId points at, so this
             * static_cast only ever sees a genuine, ABI-matching live object.  No
             * copy, no field walk, no write-back (the response is set on the real
             * gp, which the sender shares). */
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
            /* txn::Data is carried either BY POINTER (fss:local-ptr — the TLM GP
             * carrier: the slot holds the payload's address) or INLINE (e.g.
             * can::frame: classic CAN ≤8 bytes, the slot IS the payload).  The
             * meta says which (the field's layout); alias accordingly — no copy
             * either way.  Without this, an inline payload would be misread as a
             * pointer and dereferenced. */
            if (data_is_inline(m, ml))
                payload = data + off_data;
            else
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

        /* Dispatch gp on the kernel thread (cross-kernel hop), wait for it.
         *
         * NB: this hop exists only because the binding ALWAYS runs the kernel
         * on its own thread (run()), so endpoint_receive — called on the host's
         * sender thread — is necessarily a foreign thread w.r.t. this kernel.
         * If the caller were ON the kernel thread (the in-context case (1), and
         * what psystemc enables: a foreign thread entering the kernel safely
         * under lock), we could skip the queue+doorbell entirely and call
         * b_transport directly here — the PASSIVE/zero-handoff path.  For v0.1
         * we always spawn, so we always take the doorbell. */
        std::mutex              cm;
        std::condition_variable cv;
        bool                    done = false;

        request r{ entry->fw_if, gp, &cm, &cv, &done };
        {
            std::lock_guard<std::mutex> lk(art->queue_mu_);
            art->queue_.push_back(r);
        }
        /* Ring the doorbell: async_request_update is the one thread-safe way to
         * poke the kernel from this (host) thread.  It wakes the OS-blocked
         * kernel, whose doorbell::update() delta-notifies the dispatch
         * SC_THREAD, which drains the queue.  A null doorbell means the kernel
         * has already stopped — reject rather than block on a reply that will
         * never come. */
        if (!art->doorbell_) return FSS_SEND_NO_RECEIVER;
        art->doorbell_->async_request_update();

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

    /* sim::EventCode values (atoms/sim/EventCode.libsonnet default_encoding;
     * not emitted as C constants by fss_compile.py, so mirrored here). */
    enum : uint32_t {
        SIM_BOUND  = 0, SIM_ELABORATED = 1, SIM_STARTED = 2,
        SIM_PAUSED = 3, SIM_RESUMED    = 4, SIM_STOPPED = 5,
    };

    /* Packed wire view of the sim::event carrier's leading field.  We recognise
     * FSS_SIM_ID, so we own the layout (the in-proc analogue of the TLM Path-1
     * fast cast): read EventCode by name instead of a memcpy at a magic offset.
     * Packed so the access is byte-safe over the producer's unaligned buffer. */
    struct __attribute__((packed)) sim_event_view {
        uint32_t event_code;   /* sim::EventCode @0 (uint .size 4) */
    };
    static_assert(offsetof(sim_event_view, event_code) == 0,
                  "sim::EventCode must be at byte_offset 0");

    /* Static receive callback for the fss/sim control port (self is sim_port *).
     * Dispatches lifecycle events: Started → start() (elaborate + run);
     * Stopped → signal_stop() (stop without destroy).  Other codes are ignored
     * for now (the bind/elaborate/time-advance events are not driven here). */
    static int sim_receive(void *self, fss_carrier_t *carrier)
    {
        auto *sp = static_cast<sim_port *>(self);
        if (!sp || !sp->owner || !carrier) return FSS_SEND_NO_RECEIVER;
        if (carrier->id != FSS_SIM_ID || !carrier->data_ptr) return FSS_SEND_NO_RECEIVER;

        const auto *ev = static_cast<const sim_event_view *>(carrier->data_ptr);
        switch (ev->event_code) {
        case SIM_STARTED: sp->owner->start();       break;
        case SIM_STOPPED: sp->owner->signal_stop(); break;
        default:          /* not handled in v0.1 */ break;
        }
        return FSS_SEND_OK;
    }

    /* --- fss/time standard control port ---------------------------------- */

    struct time_port {
        fss_endpoint_t  endpoint;
        artefact       *owner = nullptr;
    };

    /* Packed view of the time::window carrier (FSS_TIME layout): a (lower, upper)
     * simulation-time window at a resolution given by the sc_time_unit exponent
     * Unit — "run at least to Lower, do not pass Upper"; (0,0)=stop, (0,MAX)=free.
     * Time is carried as SystemC sc_time (a tick count at a resolution). */
    struct __attribute__((packed)) time_window_view {
        int32_t  unit;   /* time::Unit  @0  (sc_time_unit exponent) */
        uint32_t _pad;   /*             @4                          */
        uint64_t lower;  /* time::Lower @8                          */
        uint64_t upper;  /* time::Upper @16                         */
    };
    static_assert(offsetof(time_window_view, unit)  == 0,  "time::Unit @0");
    static_assert(offsetof(time_window_view, lower) == 8,  "time::Lower @8");
    static_assert(offsetof(time_window_view, upper) == 16, "time::Upper @16");

    /* Receive a time::window and record it.  (The kernel-bounding loop that
     * consumes the window — run to Lower, suspend at Upper, reply with our own
     * window — is the next increment; today the window is recorded only.)  This
     * is a binding-provided control port like fss/sim and fss/config: the model
     * implements nothing for time-sync. */
    static int time_receive(void *self, fss_carrier_t *carrier)
    {
        auto *tp = static_cast<time_port *>(self);
        if (!tp || !tp->owner || !carrier) return FSS_SEND_NO_RECEIVER;
        if (carrier->id != FSS_TIME_ID || !carrier->data_ptr ||
            carrier->data_size < sizeof(time_window_view)) return FSS_SEND_NO_RECEIVER;
        const auto *w = static_cast<const time_window_view *>(carrier->data_ptr);
        tp->owner->set_time_window(w->unit, w->lower, w->upper);
        return FSS_SEND_OK;
    }

    /* The window driver: a vendored sc_sync_windowed gates time advancement via
     * an sc_ob_event + suspend (see sc_sync_window.h).  Engaged only when fss/time
     * is bound; a node nobody time-syncs never constructs one and runs free. */
    using sync_window_t = sc_core::sc_sync_windowed<sc_core::sc_sync_policy_tlm_quantum>;
    using win_t         = sync_window_t::window;

    /* A time::window carrier field (Unit) is the sc_time_unit exponent; the value
     * is a tick count at that unit, so sc_time(value, unit) reconstructs it. */
    static sc_core::sc_time time_from(int32_t unit, uint64_t value)
    {
        return sc_core::sc_time(static_cast<double>(value),
                                static_cast<sc_core::sc_time_unit>(unit));
    }

    /* Record the latest time window under mu_ and, once the driver exists, hand it
     * over (async_set_window is the thread-safe cross-thread entry).  Multi-
     * endpoint nodes (a controller with an upstream and a downstream timing peer)
     * will key one window per fss/time endpoint and advance per the conjunction
     * (run to max(Lower), never past min(Upper)); for now a single window. */
    void set_time_window(int32_t unit, uint64_t lower, uint64_t upper)
    {
        std::lock_guard<std::mutex> lk(mu_);
        window_.set = true; window_.unit = unit; window_.lower = lower; window_.upper = upper;
        /* The peer's window.from (Lower) is the peer's own simulated time when it
         * sent — its clock position, as last known to us.  Record it (skew check
         * below). */
        last_peer_time_ = time_from(unit, lower);
        peer_seen_      = true;
        if (sync_win_)
            sync_win_->async_set_window({ time_from(unit, lower), time_from(unit, upper) });
    }

    /* Sync callback (kernel thread): the driver reached its bound — send OUR
     * window out fss/time so the peer can extend.  Carried as ticks at the
     * default sc_time resolution (SC_PS, exponent 1); the peer reads any unit. */
    void send_time_window(const win_t &w)
    {
        /* Skew sample (kernel thread): w.from is OUR current simulated time; the
         * gap to the peer's last-known clock (last_peer_time_) is the federation
         * clock skew across this hop at this sync point.  The windowed protocol
         * holds it ≤ quantum (we never run past the peer's authorised
         * to = peer_time + quantum) — the value here is that it stays BOUNDED by
         * the quantum instead of growing with the run length.  Track the max. */
        /* Skip the open_window (unbounded to == max) — it is a teardown RELEASE,
         * not a real sync point (its from is 0 and would pollute the skew max). */
        if (w.to != sc_core::sc_max_time()) {
            std::lock_guard<std::mutex> lk(mu_);
            if (peer_seen_) {
                sc_core::sc_time gap = w.from > last_peer_time_
                                     ? w.from - last_peer_time_
                                     : last_peer_time_ - w.from;
                if (gap > max_skew_) max_skew_ = gap;
            }
        }
        if (!time_port_.endpoint.send) return;   /* peer's fss/time not bound */
        time_window_view v;
        v.unit  = 1;                  /* SC_PS — the default sc_time resolution */
        v._pad  = 0;
        v.lower = static_cast<uint64_t>(w.from.value());
        v.upper = static_cast<uint64_t>(w.to.value());
        fss_carrier_t c; std::memset(&c, 0, sizeof(c));
        c.id        = FSS_TIME_ID;
        c.data_ptr  = &v; c.data_size = sizeof(v);
        c.meta_ptr  = (void *)FSS_TIME_META; c.meta_size = sizeof(FSS_TIME_META);
        time_port_.endpoint.send(time_port_.endpoint.send_ctx, &c);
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

    /* Packed wire view of config::param_request (param_request.jsonnet,
     * confirmed against the generated FSS_CONFIG_META): OpCode u32@0; ParamName
     * (fss:local-ptr-nul, char*)@8; ParamValue (opaque, 40 bytes)@16; Status
     * u32@56.  As with sim_event_view we recognise FSS_CONFIG_ID and own the
     * layout — named-field access, no memcpy.  Packed for the unaligned buffer;
     * static_asserts pin the offsets to the meta. */
    struct __attribute__((packed)) config_request_view {
        uint32_t    opcode;          /* @0  config::OpCode                  */
        uint32_t    _pad0;           /* @4  (ParamName is 8-byte aligned @8) */
        const char *param_name;      /* @8  fss:local-ptr-nul                */
        uint64_t    param_value;     /* @16 ParamValue (v0.1: leading LE int) */
        uint8_t     _rest[40 - 8];   /* @24 remainder of the 40-byte ParamValue */
        int32_t     status;          /* @56 config::Status (written back)     */
    };
    static_assert(offsetof(config_request_view, opcode)     ==  0, "OpCode@0");
    static_assert(offsetof(config_request_view, param_name) ==  8, "ParamName@8");
    static_assert(offsetof(config_request_view, param_value)== 16, "ParamValue@16");
    static_assert(offsetof(config_request_view, status)     == 56, "Status@56");

    enum : uint32_t { CFG_OP_GET = 0, CFG_OP_SET = 1, CFG_OP_DESCRIBE = 2 };
    enum : int32_t  { CFG_OK = 0, CFG_NOT_FOUND = 1, CFG_TYPE_MISMATCH = 2, CFG_READ_ONLY = 3 };

    /* Set a named CCI parameter from the carrier (member: has the broker).
     * v0.1: integer values only (ParamValue's leading 8 bytes, little-endian) —
     * typed config::ParamValue is deferred in the spec.  Writes Status back. */
    int apply_config(fss_carrier_t *carrier)
    {
        auto *req = static_cast<config_request_view *>(carrier->data_ptr);

        int32_t status = CFG_OK;
        if (req->opcode != CFG_OP_SET || !req->param_name || !broker_if_) {
            status = CFG_NOT_FOUND;   /* only Set is implemented in v0.1 */
        } else {
            /* Parameter name is relative to the model; CCI names are
             * hierarchical under the top module's name. */
            std::string full = std::string(name_) + "." + req->param_name;

            cci::cci_param_untyped_handle h =
                broker_if_->get_param_handle(full, cci::cci_originator("fss/config"));
            if (!h.is_valid())
                status = CFG_NOT_FOUND;
            else
                h.set_cci_value(cci::cci_value(static_cast<sc_dt::int64>(req->param_value)));
        }

        req->status = status;
        return FSS_SEND_OK;
    }

    /* Signal the kernel to stop, without destroying.  Idempotent:
     * stop_flag_ is atomic; calling twice is harmless.  Also unblocks
     * run() if it is still parked in the bind window. */
    void signal_stop()
    {
        /* Hold mu_ across the doorbell ring: ~wrapper_hub clears doorbell_ under
         * the same lock immediately before the channel is destroyed, so this
         * can never ring a dangling doorbell. */
        std::lock_guard<std::mutex> lk(mu_);
        stop_flag_.store(true, std::memory_order_release);
        started_ = true;   /* unblock run() if still parked in the bind window */
        start_cv_.notify_all();
        if (doorbell_)
            doorbell_->async_request_update();
    }

    /* --- kernel thread ---------------------------------------------------- */

    /* Cross-thread doorbell.  A foreign (host) thread must NOT touch a kernel
     * sc_event — immediate/delta notification is not thread-safe.  The one
     * sanctioned cross-thread entry point is sc_prim_channel::async_request_update():
     * the host pushes a request (or sets stop_flag_) then rings the doorbell;
     * the kernel wakes and runs update() ON THE KERNEL THREAD, which delta-
     * notifies the dispatch thread's work_event (legal in the update phase).
     *
     * Attached as a SUSPENDING channel (async_attach_suspending, in the ctor):
     * at event starvation the kernel OS-blocks on the registry's suspend
     * semaphore waiting for the next ring, instead of falling out of sc_start.
     * That is what lets us run the kernel on a bare sc_start() with no keep-
     * alive spin — the host's ring is what advances it. */
    struct doorbell : sc_core::sc_prim_channel {
        sc_core::sc_event *evt;   /* the dispatch thread's work_event */
        explicit doorbell(sc_core::sc_event *e)
            : sc_core::sc_prim_channel("_fss_doorbell"), evt(e)
        {
            async_attach_suspending();   /* OS-block on starvation; wake on ring */
        }
        void update() override          /* kernel thread, update phase */
        { evt->notify(sc_core::SC_ZERO_TIME); }
    };

    /* Small sc_module that owns the dispatch SC_THREAD, its work_event, and the
     * cross-thread doorbell.  Constructed in run() alongside Module top. */
    struct wrapper_hub : sc_core::sc_module {
        sc_core::sc_event   work_event;
        artefact           *owner;
        doorbell            bell;   /* declared after work_event: built last */

        explicit wrapper_hub(sc_core::sc_module_name n, artefact *a)
            : sc_core::sc_module(n), owner(a), bell(&work_event)
        {
            SC_THREAD(dispatch_thread);
        }

        /* owner->doorbell_ aliases &bell, which lives on the kernel thread's
         * stack (run()).  When the kernel thread leaves run() — normal stop or
         * exception unwind — the hub (and bell) are destroyed.  Clear the alias
         * under owner->mu_ before that, so a concurrent signal_stop() (e.g. from
         * fss_destroy after the kernel has already stopped) can never ring a
         * destroyed doorbell. */
        ~wrapper_hub() override
        {
            std::lock_guard<std::mutex> lk(owner->mu_);
            owner->doorbell_ = nullptr;
        }

        void dispatch_thread()
        {
            while (true) {
                wait(work_event);

                if (owner->stop_flag_.load(std::memory_order_acquire)) {
                    /* Release any time-sync peer (send it open_window) so it does
                     * not block waiting for a window we will never send again. */
                    if (owner->sync_win_) owner->sync_win_->detach();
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
                    /* A b_transport may wait() (loosely-timed models annotate
                     * delay, but some consume real sim time).  Bracket it in
                     * sc_unsuspendable/sc_suspendable so that if the kernel is
                     * otherwise suspended (e.g. a peer holding it under
                     * sc_suspend_all), this in-flight transaction's waits still
                     * advance time to completion rather than deadlocking.  Same
                     * idiom as qbox's runonsysc around its run_on_sysc job. */
                    sc_core::sc_unsuspendable();
                    r.fw_if->b_transport(*r.gp, delay);
                    sc_core::sc_suspendable();
                    {
                        std::lock_guard<std::mutex> lk(*r.mu);
                        *r.done = true;
                    }
                    r.cv->notify_all();
                }
            }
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

            /* Optional model hook: let a model that emits a custom carrier
             * declare its outbound endpoint(s) now (before the bind window so
             * get_endpoint can find them).  No-op for models that don't. */
            if (auto *h = dynamic_cast<fss_model_hooks *>(&top))
                h->fss_attach(*this);

            wrapper_hub hub("_fss_hub", this);

            /* Bind window: publish top_ and the doorbell, signal host.  Do NOT
             * elaborate yet.  doorbell_ is set under mu_ so signal_stop() and
             * ~wrapper_hub serialise against it. */
            {
                std::lock_guard<std::mutex> lk(mu_);
                top_         = &top;
                doorbell_    = &hub.bell;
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
                /* If the host bound fss/time (known now — get_endpoint ran in the
                 * bind window), engage the window driver BEFORE elaboration: it is
                 * an sc_module that gates time advancement via sc_ob_event +
                 * suspend, orthogonal to this sc_start().  Run()-local so it tears
                 * down with the kernel; sync_win_ aliases it under mu_. */
                std::unique_ptr<sync_window_t> win;
                if (time_port_ready_) {
                    tlm_utils::tlm_quantumkeeper::set_global_quantum(
                        sc_core::sc_time(1, sc_core::SC_US));   /* quantum = skew bound/hop */
                    win.reset(new sync_window_t("_fss_time_window"));
                    win->register_sync_cb([this](const win_t &w) { send_time_window(w); });
                    std::lock_guard<std::mutex> lk(mu_);
                    sync_win_ = win.get();
                    if (window_.set)
                        sync_win_->async_set_window(
                            { time_from(window_.unit, window_.lower),
                              time_from(window_.unit, window_.upper) });
                }

                sc_core::sc_start(sc_core::SC_ZERO_TIME);   /* complete elaboration */
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    elaborated_ = true;
                }
                elaborated_cv_.notify_all();
                sc_core::sc_start();                        /* run until sc_stop */

                /* Kernel stopped.  If we were time-synced, RELEASE the peer: ship
                 * an open_window so a peer still waiting at its bound — for US to
                 * extend its window — runs free instead of hanging.  This covers
                 * NATURAL completion (the model called sc_stop() itself, e.g. an
                 * initiator that finished its workload), which does NOT pass
                 * through dispatch_thread's stop-detach.  Safe post-stop: it is a
                 * plain carrier send to the peer, no kernel operation.  Re-sending
                 * open_window if dispatch_thread already detached is harmless
                 * (async_set_window ignores an unchanged window).  Then drop the
                 * alias under mu_ before win destructs. */
                /* Release the peer (open_window) WITHOUT holding mu_ —
                 * send_time_window takes mu_ itself for skew accounting, so
                 * holding it here would self-deadlock.  The skew block skips the
                 * open_window, so this send does not perturb max_skew_. */
                if (win) send_time_window(sync_window_t::open_window);

                std::lock_guard<std::mutex> lk(mu_);
                sync_win_ = nullptr;

                /* Report the time-sync skew result for this node: the max clock
                 * gap to its peer must stay within ONE quantum (the per-hop bound;
                 * the federation-wide bound is quantum × max-path).  A machine-
                 * checkable line for the federation test. */
                if (peer_seen_) {
                    const sc_core::sc_time ns(1, sc_core::SC_NS);
                    const sc_core::sc_time quantum =
                        tlm_utils::tlm_quantumkeeper::get_global_quantum();
                    std::cout << "FSS TIMESYNC " << name_
                              << ": max_clock_gap=" << (max_skew_ / ns)
                              << " ns bound=" << (quantum / ns) << " ns "
                              << (max_skew_ <= quantum ? "PASS" : "FAIL")
                              << std::endl;
                }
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

    /* Set in run() before constructed_ is set; cleared by ~wrapper_hub. */
    Module                     *top_        = nullptr;
    doorbell                   *doorbell_   = nullptr;   /* cross-thread kernel poke */
    cci::cci_broker_if         *broker_if_  = nullptr;   /* for fss/config */

    /* Shared dispatch queue (host thread pushes, kernel thread drains). */
    std::deque<request>         queue_;
    std::mutex                  queue_mu_;
    std::atomic<bool>           stop_flag_{false};

    /* Endpoint cache; deque for stable element addresses. */
    std::deque<endpoint_entry>  endpoints_;

    /* fss/sim + fss/config + fss/time standard control ports (binding-provided). */
    sim_port                    sim_port_{};
    bool                        sim_port_ready_ = false;
    config_port                 config_port_{};
    bool                        config_port_ready_ = false;
    time_port                   time_port_{};
    bool                        time_port_ready_ = false;

    /* Latest time window (see set_time_window), applied to sync_win_ once it
     * exists. */
    struct time_window_state { bool set = false; int32_t unit = 0; uint64_t lower = 0, upper = 0; };
    time_window_state           window_{};

    /* Time-sync skew tracking (under mu_): the peer's last-reported clock and the
     * max gap we ever observed between our clock and it (see send_time_window). */
    sc_core::sc_time            last_peer_time_{};
    bool                        peer_seen_ = false;
    sc_core::sc_time            max_skew_{};

    /* Raw alias to the run()-local sc_sync_windowed (lifetime mirrors doorbell_:
     * set under mu_ in run() once constructed, cleared under mu_ before the
     * kernel thread leaves run()).  nullptr ⇒ this node is not time-synced. */
    sync_window_t              *sync_win_ = nullptr;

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
