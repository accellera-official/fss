# FSS — Federated Simulation Standard (working notes)

Schema-first, transport-pluggable, dynamically-extensible
inter-simulator communication.

## The model in one paragraph

Every FSS interaction is the exchange of a **carrier** — a 40-byte
header (`id`, `data_ptr`, `data_size`, `meta_ptr`, `meta_size`)
pointing at two byte regions: the **data** (the transmitted content)
and the **meta** (a CBOR-encoded layout descriptor).  The `id` is a
content hash of the canonical CBOR meta, so two endpoints that build
the same layout produce the same id without coordination.  Receivers
dispatch on `id` with one load instruction.  The data region is raw
bytes; the meta tells anyone who needs to know which fields live at
which offsets.  Carriers are mutable (receivers may write into the
data region; bridges round-trip mutations across processes), and
connections are bidirectional.  This one mechanism handles everything:
bus traffic, configuration, lifecycle, signalling, discovery.

Layouts and descriptors are written in **CDDL**, encoded in **CBOR**.
The standard provides only the carrier mechanism plus a tiny closed
set of standard encodings (`u8..u64`, `i8..i64`, `f32`, `f64`, `bool`,
`raw`, `utf8`, `sub-carrier`, `fss:local-ptr`).  Everything else —
TLM bus, lifecycle, discovery, configuration, control, vendor
extensions — is community-published layouts built on top.  Transports
(Zenoh, FMI 3.0, in-process plugin, shared memory, …) are peer-equal
bindings outside the standard.

> **Note**: this README reflects the v0.2 carrier-based model
> documented in `design/10-carrier-redesign.md`.  The earlier "bag"
> mechanism (`spec/02-bag-mechanism.md`, `cddl/fss-bag.cddl`) is the
> v0.1 design; some examples and benchmarks still use it pending
> migration.  See `design/10-carrier-redesign.md` §12 for the
> migration plan.

## Layout

```
.
├── REPORT.md                    Top-level proposal & survey of prior art
├── README.md                    (this file)
│
├── cddl/                        ★ NORMATIVE — the entire FSS data layer
│   └── fss-bag.cddl              the bag mechanism (only normative CDDL)
│
├── spec/                        ★ NORMATIVE — the spec text
│   ├── 01-introduction.md
│   ├── 02-bag-mechanism.md
│   ├── 03-descriptor-mechanism.md
│   ├── 04-conventions.md
│   ├── 05-conformance.md
│   └── 06-versioning.md
│
├── interface-examples/          community packages — NOT normative
│   ├── README.md
│   ├── fss-basics.cddl           identity, time, status, error
│   ├── fss-tlm-fields.cddl
│   ├── fss-axi-extra.cddl
│   ├── fss-lifecycle.cddl
│   ├── fss-discovery.cddl
│   ├── fss-orchestration.cddl    spawn, config-source, connect-port, ack
│   └── fss-kv.cddl               generic key-value primitive
│
├── design/                      architectural notes
│   ├── 01-cddl-as-the-descriptor-language.md
│   ├── 02-zenoh-binding.md
│   ├── 03-codegen-pipeline.md
│   ├── 04-fss-repo-vs-impl.md
│   ├── 05-open-issues.md
│   ├── 06-non-cbor-transports.md
│   ├── 07-discovery-and-connection.md
│   ├── 08-fast-paths-and-encoding.md
│   └── 09-hierarchical-orchestration.md
│
├── CMakeLists.txt               top-level build (CPM-based, fetches deps on demand)
├── cmake/
│   └── get_cpm.cmake            CPM bootstrap
│
├── fss-runtime-c/               minimal C bag runtime + typed accessors + CBOR
│   ├── include/fss/             headers (bag, cbor, basics, tlm-fields, …)
│   ├── src/                     implementations
│   └── tests/test_cbor.c        round-trip test (built with FSS_FETCH_TINYCBOR)
│
├── fss-gen-typed-c/             Rust codegen: CDDL → C typed accessors (skeleton)
│
├── examples/
│   ├── in-proc-plugin/          ★ RUNS — orchestrator + 2 plugins, no deps
│   ├── qbox-systemc/            ★ RUNS — SystemC sc_module wrapping a plugin
│   ├── fmi-binary/              ★ RUNS — plugin packaged as FMI 3.0 FMU
│   ├── systemc-fmi/             ★ RUNS — SystemC TLM-2.0 → FMI 3.0 FMU → plugin
│   ├── systemc-fmi-zenoh/       ★ RUNS — SystemC ↔ Zenoh ↔ FMI 3.0 (cross-process)
│   └── tlm-pingpong/            ★ RUNS — TLM bus over Zenoh
│
├── benchmarks/                  TLM-rate measurements per transport
│   ├── bench_*.c                one per transport
│   └── RESULTS.md               numbers + analysis
│
├── docs/                        pandoc rendering targets (optional)
│
├── slides/
│   ├── fss-overview.md          Marp deck — full overview
│   └── theme.css                custom Marp theme
│
├── prior-art-notes/             deeper notes on individual standards
│
└── prior-design/                earlier WIT-based design, archived
```

## The decisions

| Question                           | Answer                                    |
|------------------------------------|-------------------------------------------|
| Schema-first vs transport-first    | Schema-first.                             |
| Schema language                    | **CDDL** (RFC 8610).                      |
| Wire format                        | **CBOR** (RFC 8949).                      |
| Reserved namespace                 | `fss:` (reserved; v0.1 allocates nothing).|
| Privileged transport               | None.  Transports are bindings.           |
| Privileged language                | None.  C ABI is the FFI floor.            |
| Dynamic extensibility              | First-class.  Anyone can extend any bag.  |
| Schema versioning                  | Per-package semver, on every field.       |
| PoC transport (informational)      | Zenoh.                                    |

The standard itself is small enough to fit in a single afternoon's
read: one CDDL file, six markdown documents, a CBOR test corpus.
That is on purpose.

## How to read this directory

- **For the architectural picture**: `REPORT.md` then
  `design/01-cddl-as-the-descriptor-language.md`.
- **For the standard itself**: `cddl/*.cddl` then `spec/*.md`.
- **For things that actually run**: see "Quick start" below.
- **For what cross-process code looks like**: `examples/tlm-pingpong/`.

## Quick start

```sh
# In-process demo only — no external dependencies
cmake -B build
cmake --build build --target run-inproc

# Plus SystemC integration (CPM fetches Accellera SystemC)
cmake -B build -DFSS_FETCH_SYSTEMC=ON
cmake --build build --target run-systemc

# Plus FMI 3.0 integration (CPM fetches FMI headers)
cmake -B build -DFSS_FETCH_FMI=ON
cmake --build build --target run-fmi

# Cross-binding: SystemC TLM-2.0 → FMI 3.0 FMU → FSS plugin
cmake -B build -DFSS_FETCH_SYSTEMC=ON -DFSS_FETCH_FMI=ON
cmake --build build --target run-systemc-fmi

# Cross-process: SystemC ↔ Zenoh ↔ FMI 3.0 (two processes)
cmake -B build -DFSS_FETCH_SYSTEMC=ON -DFSS_FETCH_FMI=ON -DFSS_FETCH_ZENOH=ON
cmake --build build --target run-systemc-fmi-zenoh

# Render docs / slides (need pandoc / marp-cli)
cmake -B build -DFSS_BUILD_DOCS=ON -DFSS_BUILD_SLIDES=ON
cmake --build build --target docs slides

# Run CBOR round-trip test
cmake --build build --target test-cbor

# Benchmarks (all five — needs all the FETCH options for the cross-process ones)
cmake --build build --target bench-baseline bench-inproc bench-systemc bench-fmi bench-zenoh
```

See `benchmarks/RESULTS.md` for measured numbers and analysis.

The three demos all drive the **same** `mem_plugin.dylib` through
three different transports — proving binding pluggability in
practice.
