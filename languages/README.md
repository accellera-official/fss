# languages/ — per-language FSS bindings

A **language binding** is how a given language speaks the reference C ABI
(`abi/`): it mirrors the ABI structs (`fss_carrier_t`, `fss_endpoint_t`) in
the language's own type system and marshals calls across the FFI boundary, so
a model in that language can be an FSS node. It is one of two distinct things
the word "binding" can mean in FSS — keep them separate:

| kind | what | lives in |
|---|---|---|
| **language binding** (here) | per-language realization of the C ABI types + transport/artefact calls. Carrier-agnostic. | `languages/<lang>/` |
| **carrier accessor binding** | typed get/set for *one* carrier in a language (e.g. the TLM carrier's fields). Carrier-specific. | `known_carriers/<c>/bindings/<lang>/`, `core_protocols/<p>/bindings/<lang>/` |

**The amount of binding needed is inversely proportional to how close the
language is to C.** The ABI *is* C, so:

| Language | Directory | Binding | Status |
|---|---|---|---|
| C | — | none — the ABI is C; a model includes `abi/` headers directly | n/a |
| C++ / SystemC | `systemc-tlm/` | artefact wrapper (`fss/systemc_tlm/artefact.h`) + carrier↔`tlm_generic_payload` translation; also hosts the carrier-agnostic Path-B meta resolver (`fss/c/meta.h`) it consumes | working (drives `fss_sc_spi_memory_load` + `c_meta_resolver`) |
| Rust | — | demand-driven | **not built** — lands with the first SystemC→Rust federation |
| Python | — | demand-driven | **not built** |
| FMI / FMU | — | demand-driven | **not built** |

`bind` and `send` are **transport** operations (docs/spec/05 §Transport), not
part of a language binding — a model calls them through a transport's vtable
(`transports/<name>/`).

Each binding is **hand-written** (no generator — see `docs/design/open-issues.md`
§10) and **demand-driven**: a real binding is written when a federation actually
crosses into that language, against the ABI as it then is — building one earlier
is guessing at the shape.  (Rust/Python directories once held `#[repr(C)]` /
`ctypes` mirror *demos*; they were removed — self-contained loopbacks that
exercised no FSS interop and tracked a since-superseded ABI.)

The **meta resolver** (`languages/systemc-tlm/include/fss/c/meta.h` + `meta.c`) is
the carrier-agnostic Path-B utility (resolve a field's offset by qname from the
carrier meta, cache by `(id, qname)`) — plain C, not SystemC-specific, but the
SystemC receiver is its only consumer today, so it lives there.  A second
consumer would justify lifting it to its own home (e.g. `languages/core-c/`).
