# FSS — Federated Simulation Standard (working notes)

Schema-first, transport-pluggable, dynamically-extensible
inter-simulator communication.

## The model in one paragraph

Every FSS interaction is the exchange of a **bag** — an ordered list
of self-describing fields, each tagged with a **qname** identifying
its descriptor, a **version**, an **encoding**, and the bytes.
Descriptors live in versioned packages, written in **CDDL**, encoded
in **CBOR**.  The standard provides only the bag mechanism plus a
tiny set of universally-useful descriptors (identity, time, status).
Everything else — TLM bus, lifecycle, discovery, configuration,
control, vendor extensions — is community-published descriptor
packages built on top.  Transports (Zenoh, FMI 3.0, in-process
plugin, shared memory, …) are peer-equal bindings outside the
standard.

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
