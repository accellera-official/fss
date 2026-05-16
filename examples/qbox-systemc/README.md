# qbox-systemc — running an FSS plugin inside SystemC / qbox

Sketch (not runnable) showing how a SystemC simulator hosts an FSS
plugin: a thin `sc_module` wraps the FSS in-proc-plugin transport
and exposes the plugin's TLM bag-stream as a TLM-2.0 socket.

The point is to demonstrate that **FSS plugins can drop into existing
qbox / SystemC simulations without those simulations changing their
internal style.**  The wrapper translates between the FSS bag and
the simulator's native TLM payload.

## Files

```
qbox-systemc/
├── README.md                    (this file)
├── fss_sc_wrapper.h             SystemC module wrapping a plugin
└── testbench.cpp                tiny SystemC testbench using the wrapper
```

## The pattern

```
            ┌─────────────────────────────────┐
            │  SystemC simulation (qbox)      │
            │                                 │
            │  ┌─────────┐    ┌─────────┐    │
            │  │ sc_main │──▶│ initiator│   │
            │  └─────────┘    │ TLM-2.0  │   │
            │                  └────┬─────┘   │
            │                       │ b_transport
            │                  ┌────▼──────────────┐
            │                  │ fss_sc_wrapper    │
            │                  │ (sc_module)       │
            │                  │  - convert TLM    │
            │                  │    to FSS bag     │
            │                  │  - call plugin    │
            │                  │    handler        │
            │                  │  - convert reply  │
            │                  │    back to TLM    │
            │                  └────┬──────────────┘
            │                       │ in-proc bag dispatch
            └───────────────────────┼─────────────────┘
                                    │
                                    ▼
                            ┌────────────────┐
                            │  FSS plugin    │
                            │  (mem0.so)     │
                            └────────────────┘
```

The wrapper's job: be a TLM-2.0 target on the SystemC side, and an
FSS plugin orchestrator on the FSS side.  When a SystemC initiator
calls `b_transport`, the wrapper builds an FSS bag with
`fss-community:tlm-fields/*` descriptors and dispatches it to the
plugin's stream handler.  When the bag returns, the wrapper writes
the response back into the TLM payload.

## Why this matters

- SystemC simulations don't have to be rewritten to adopt FSS.
- Existing qbox components (`gs::Memory`, etc.) keep working with
  TLM-2.0 sockets; FSS plugins plug in via the wrapper.
- The same FSS plugin binary works inside qbox AND inside the
  bare in-proc-plugin orchestrator — it's the same C ABI either way.

## Sketch — `fss_sc_wrapper.h`

```cpp
#include <systemc>
#include <tlm>
#include <tlm_utils/simple_target_socket.h>

#include "fss_plugin.h"             // FSS in-proc plugin ABI
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/tlm-fields.h>

class fss_sc_wrapper : public sc_core::sc_module
{
public:
    tlm_utils::simple_target_socket<fss_sc_wrapper> target_socket;

    SC_HAS_PROCESS(fss_sc_wrapper);
    fss_sc_wrapper(sc_core::sc_module_name n, const char *plugin_so_path)
        : sc_module(n), target_socket("target_socket")
    {
        target_socket.register_b_transport(this, &fss_sc_wrapper::b_transport);
        load_plugin(plugin_so_path);
        // wire-up: send connect-port to the plugin so its tlm-in
        // is bound to our wrapper's outbound stream.
    }

    ~fss_sc_wrapper() {
        if (plugin_destroy_) plugin_destroy_(plugin_node_);
        if (dl_) dlclose(dl_);
    }

private:
    /* TLM-2.0 → FSS bag conversion */
    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &delay) {
        fss_bag_t req = {0}, resp = {0};

        fss_tlm_address_t a = { .space = "system", .offset = gp.get_address() };
        fss_tlm_size_t    z = { .bytes  = gp.get_data_length() };

        fss_bag_set_tlm_address(&req, &a);
        fss_bag_set_tlm_size(&req, &z);
        fss_bag_set_tlm_direction(&req,
            gp.is_write() ? FSS_TLM_DIRECTION_WRITE : FSS_TLM_DIRECTION_READ);
        if (gp.is_write())
            fss_bag_set_tlm_payload(&req, gp.get_data_ptr(), gp.get_data_length());

        plugin_handler_(plugin_node_, "tlm-in", &req, &resp);

        fss_basics_status_t st = FSS_BASICS_STATUS_OTHER;
        fss_bag_get_basics_status(&resp, &st);

        if (gp.is_read()) {
            const uint8_t *d = nullptr; size_t dl = 0;
            if (fss_bag_get_tlm_payload(&resp, &d, &dl)) {
                memcpy(gp.get_data_ptr(), d, std::min(dl, (size_t)gp.get_data_length()));
            }
        }
        gp.set_response_status(
            st == FSS_BASICS_STATUS_OK ? tlm::TLM_OK_RESPONSE
                                       : tlm::TLM_GENERIC_ERROR_RESPONSE);

        fss_bag_clear(&req);
        fss_bag_clear(&resp);
    }

    void load_plugin(const char *path) { /* dlopen + dlsym, see in-proc-plugin/orchestrator.c */ }

    void                       *dl_              = nullptr;
    fss_plugin_node_t          *plugin_node_     = nullptr;
    fss_plugin_stream_handler_t plugin_handler_  = nullptr;
    void                       (*plugin_destroy_)(fss_plugin_node_t *) = nullptr;
};
```

## Sketch — `testbench.cpp`

```cpp
int sc_main(int argc, char *argv[])
{
    fss_sc_wrapper memory_wrapper("mem0", "./mem_plugin.dylib");
    qbox_cpu       cpu("cpu0");

    cpu.master_socket.bind(memory_wrapper.target_socket);

    sc_start();
    return 0;
}
```

A standard SystemC simulation that has no idea its memory is an FSS
plugin.

## What's actually different from a normal qbox memory

Two things:

1. **Bus contract is in CDDL**, not in a C struct definition.  The
   wrapper builds a bag using `fss-community:tlm-fields/*`
   descriptors instead of a single TLM-2.0 generic payload.
2. **The plugin can be replaced** without touching the SystemC code,
   as long as it implements the FSS plugin C ABI and accepts bags
   carrying tlm-fields descriptors.

Everything else — TLM-2.0 protocol semantics, blocking transport,
quantum-keeping, response status — works the same.

## Performance note

A b_transport call now incurs:

- TLM-2.0 dispatch (existing qbox cost)
- FSS bag wrapper construction (~10-20 cycles)
- One indirect call to the plugin handler
- Bag teardown (~10-20 cycles)

Total wrapper overhead vs a direct qbox b_transport target: ~30-50
cycles per call.  For a 1-1.5 GHz simulated CPU that's ~30-50 ns
per access — negligible compared to typical TLM modelling
granularity (μs / cycle-accurate periods).

If we use `encoding="packed-host"` and pin short-IDs (per
`design/08`) the wrapper drops to ~10 cycles.

## Status

Sketch only.  To make this runnable:

1. Have a SystemC + TLM-2.0 install (qbox itself, or stand-alone
   accellera SystemC).
2. Wire up `dlopen`/`dlsym` paths in `load_plugin`.
3. Add a `connect-port` step in the wrapper's constructor so the
   plugin knows which "tlm-in" stream the wrapper is dispatching
   to.
4. Compile against the plugin's `mem_plugin.dylib` from the
   `in-proc-plugin` example.
