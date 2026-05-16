# fmi-binary — wrapping an FSS plugin as an FMI 3.0 FMU

Sketch (not runnable) showing how an FSS plugin can be packaged as
an [FMI 3.0](https://fmi-standard.org/docs/3.0/) FMU using a
**`Binary` variable** to carry FSS bags.

The point: an FSS plugin can be exported into the FMI ecosystem
without changing its internal structure, and any FMI-compliant
simulator (200+ tools) can host it.

## Files

```
fmi-binary/
├── README.md                    (this file)
├── modelDescription.xml         FMU metadata
├── fmi_shell.c                  the FMI 3.0 entry points wrapping a plugin
└── master.c                     a tiny FMI master driving the FMU
```

## The pattern

```
                        ┌────────────────────────────────┐
                        │  FMI Master (importer)          │
                        │  - reads modelDescription.xml   │
                        │  - allocates FMU instance       │
                        │  - drives lifecycle             │
                        │  - Set/Get Binary variables     │
                        └──────────────┬─────────────────┘
                                       │  fmi3SetBinary / fmi3GetBinary
                                       │     (carries CBOR-encoded FSS bag)
                        ┌──────────────▼─────────────────┐
                        │  FMU shell (this example)        │
                        │  - exposes one Binary variable  │
                        │    "fss-bag-stream"              │
                        │  - decodes CBOR ↔ fss_bag_t      │
                        │  - dispatches to plugin handler  │
                        └──────────────┬─────────────────┘
                                       │  in-proc bag dispatch
                        ┌──────────────▼─────────────────┐
                        │  FSS plugin (mem_plugin.dylib)  │
                        └────────────────────────────────┘
```

The FMU shell is a thin adapter:

1. Declares one `Binary` variable per FSS bag-stream the plugin
   exposes.
2. On `fmi3SetBinary`, decodes the CBOR payload into an `fss_bag_t`
   and dispatches to the plugin.
3. On `fmi3GetBinary`, encodes the plugin's response bag as CBOR.
4. Maps `fmi3EnterInitializationMode` / `fmi3ExitInitializationMode`
   / `fmi3DoStep` / etc. to FSS lifecycle bags.

## modelDescription.xml (excerpt)

```xml
<fmiModelDescription
    fmiVersion="3.0"
    modelName="fss-mem0"
    instantiationToken="...">

  <CoSimulation modelIdentifier="fss_mem0"/>

  <ModelVariables>
    <Binary name="fss_tlm_in"
            valueReference="0"
            causality="input"
            mimeType="application/fss-bag+cbor"/>

    <Binary name="fss_tlm_out"
            valueReference="1"
            causality="output"
            mimeType="application/fss-bag+cbor"/>

    <Binary name="fss_control"
            valueReference="2"
            causality="input"
            mimeType="application/fss-bag+cbor"/>
  </ModelVariables>

  <ModelStructure>
    <Output valueReference="1"/>
  </ModelStructure>
</fmiModelDescription>
```

The MIME type `application/fss-bag+cbor` is the convention proposed
in `design/06-non-cbor-transports.md`.  An FSS-aware FMI master
recognises it and treats those Binary variables as bag-streams.
A non-FSS-aware master sees them as opaque byte buffers — still
valid FMI, just no introspection of contents.

## Sketch — `fmi_shell.c` (the FMU's C entry points)

```c
#include <fmi3Functions.h>
#include "fss_plugin.h"
#include <fss/bag.h>
#include <fss/cbor.h>          /* hypothetical: CBOR <-> fss_bag_t */

typedef struct fmi_inst {
    /* FMI bookkeeping */
    fmi3InstanceEnvironment env;
    fmi3LogMessageCallback  log;

    /* The wrapped FSS plugin */
    fss_plugin_node_t          *plugin_node;
    fss_plugin_stream_handler_t plugin_handler;
} fmi_inst_t;

fmi3Instance
fmi3InstantiateCoSimulation(fmi3String instanceName, ...)
{
    fmi_inst_t *i = calloc(1, sizeof *i);
    i->plugin_node = fss_plugin_create(instanceName, /* bootstrap */ NULL);
    i->plugin_handler = fss_plugin_handler(i->plugin_node);
    return i;
}

fmi3Status
fmi3SetBinary(fmi3Instance instance,
              const fmi3ValueReference vr[], size_t nvr,
              const size_t   sizes[],
              const fmi3Binary values[],
              size_t           nValues)
{
    fmi_inst_t *i = (fmi_inst_t *)instance;
    for (size_t k = 0; k < nvr; k++) {
        fss_bag_t req = {0}, resp = {0};

        /* Decode CBOR-encoded bag from the FMI Binary value. */
        fss_cbor_decode(values[k], sizes[k], &req);

        /* Map valueReference to an FSS stream name. */
        const char *stream = stream_name_for_vr(vr[k]);

        /* Dispatch to the plugin. */
        i->plugin_handler(i->plugin_node, stream, &req, &resp);

        /* Hold the response for the next fmi3GetBinary on a paired vr. */
        stash_response(i, vr[k] + 1 /* paired output vr */, &resp);

        fss_bag_clear(&req);
    }
    return fmi3OK;
}

fmi3Status
fmi3GetBinary(fmi3Instance instance,
              const fmi3ValueReference vr[], size_t nvr,
              size_t       sizes[],
              fmi3Binary   values[],
              size_t       nValues)
{
    fmi_inst_t *i = (fmi_inst_t *)instance;
    for (size_t k = 0; k < nvr; k++) {
        const fss_bag_t *resp = take_stashed_response(i, vr[k]);
        size_t   sz;
        uint8_t *cbor = fss_cbor_encode(resp, &sz);
        values[k] = cbor;        /* memory ownership convention per FMI spec */
        sizes[k]  = sz;
    }
    return fmi3OK;
}

fmi3Status
fmi3DoStep(fmi3Instance instance, fmi3Float64 currentCommunicationPoint,
           fmi3Float64 communicationStepSize, ...)
{
    /* For most FSS plugins, time advance is internal — just a no-op
     * here.  Real-time-coupled plugins would translate this to an
     * fss-community:basics/time-window bag delivered to the plugin. */
    return fmi3OK;
}
```

## Sketch — `master.c` (the importer)

```c
#include <fmi3Functions.h>

int main(int argc, char **argv)
{
    /* Load the FMU shared library, dlsym the entry points... */

    fmi3Instance fmu = fmi3InstantiateCoSimulation(...);
    fmi3EnterInitializationMode(fmu, ...);
    fmi3ExitInitializationMode(fmu);

    /* Issue a TLM transaction by writing to the input Binary var. */
    fss_bag_t req = build_tlm_write_bag(0x1000, 4, data);
    size_t   sz; uint8_t *cbor = fss_cbor_encode(&req, &sz);
    fmi3SetBinary(fmu,
                  (fmi3ValueReference[]){ VR_FSS_TLM_IN }, 1,
                  &sz, &cbor, 1);

    /* Read the response from the output Binary var. */
    size_t   resp_sz; fmi3Binary resp_bytes;
    fmi3GetBinary(fmu,
                  (fmi3ValueReference[]){ VR_FSS_TLM_OUT }, 1,
                  &resp_sz, &resp_bytes, 1);
    fss_bag_t resp = {0};
    fss_cbor_decode(resp_bytes, resp_sz, &resp);

    fmi3Terminate(fmu);
    fmi3FreeInstance(fmu);
}
```

## What's missing

To actually build this:

1. **The FMI 3.0 headers** (`fmi3Functions.h` etc.) — available
   from [github.com/modelica/fmi-standard](https://github.com/modelica/fmi-standard).
2. **A CBOR codec for `fss_bag_t`** — `fss-runtime-c/` currently
   uses `encoding="raw"` only; cross-process needs CBOR.  This
   is real work — ~500 LOC plus a CBOR library like `tinycbor`.
3. **An FMI master** to drive the FMU.  Several open-source ones
   exist (FMPy, fmusim).
4. **The FMU package** — zip of `modelDescription.xml`, the
   compiled shared library, and any source/resources.

## Why this is interesting

- FSS plugins gain access to the FMI ecosystem (200+ supporting tools).
- FMI users gain access to FSS's dynamic-extensibility property
  (a vendor extension to a TLM transaction flows through the FMU
  unchanged).
- The bag mechanism is the bridge — same shape on both sides; CBOR
  makes the FMI side schema-evolution-safe.

## Compared with FMI-LS-BUS

[FMI-LS-BUS](https://github.com/modelica/fmi-ls-bus) is the existing
FMI Layered Standard for CAN / FlexRay / Ethernet / LIN.  It's
purpose-built and excellent — but bakes in those specific bus
protocols.  An FSS-via-FMI binding is more general: any descriptor
package that can be encoded as CBOR rides through.  FMI-LS-BUS could
itself be re-expressed as FSS descriptor packages.
