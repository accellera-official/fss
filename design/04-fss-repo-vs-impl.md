# What goes in the FSS standard repo vs everywhere else

Concrete answer to "if I clone `fss-standard`, what's in it?"

## `fss-standard/` (this is FSS)

```
fss-standard/
├── README.md
├── LICENCE                         CC-BY-4.0 for text, Apache-2.0 for code
├── GOVERNANCE.md
│
├── cddl/                           ★ NORMATIVE
│   └── fss-bag.cddl                THE bag mechanism — only normative CDDL
│
├── spec/                           ★ NORMATIVE
│   ├── 01-introduction.md
│   ├── 02-bag-mechanism.md
│   ├── 03-descriptor-mechanism.md
│   ├── 04-conventions.md           non-normative recommendations
│   ├── 05-conformance.md
│   └── 06-versioning.md
│
└── conformance/                    ★ NORMATIVE
    ├── README.md
    ├── vectors/
    │   ├── round-trip/             CBOR round-trip vectors
    │   └── forwarding/             unknown-field passthrough
    └── runners/
        └── README.md               how a transport binding plugs in
```

Total normative content: **one CDDL file plus six markdown files
plus the test-vector corpus.**  The standard fits in ~1k lines of
prose plus a small CBOR corpus.

## `fss-interfaces/` (community, not standard)

```
fss-interfaces/
├── README.md
├── packages/
│   ├── fss-community-tlm-fields/
│   │   ├── package.cddl
│   │   ├── README.md
│   │   ├── conformance/
│   │   └── examples/
│   ├── fss-community-axi-extra/
│   ├── fss-community-lifecycle/
│   ├── fss-community-discovery/
│   ├── fss-community-can-fields/
│   ├── fss-community-flexray-fields/
│   └── ...
```

Anyone can publish their own.  This repo is one curated location; not
authoritative.

## `fss-gen/` (tooling)

```
fss-gen/
├── README.md
├── crates/
│   ├── fss-gen-core/               CDDL parser + AST walker
│   ├── fss-gen-typed-c/
│   ├── fss-gen-typed-rs/
│   ├── fss-gen-typed-py/
│   ├── fss-gen-zenoh-c/
│   ├── fss-gen-zenoh-rs/
│   ├── fss-gen-zenoh-py/
│   ├── fss-gen-fmi-c/              (later)
│   ├── fss-gen-shm-c/              (later)
│   └── fss-gen-plugin-c/           (later)
└── tests/
    └── conformance/                runs the standard's corpus
```

## `fss-runtime-<lang>/` (per-language runtimes)

```
fss-runtime-c/
├── README.md
├── include/fss/{bag.h, descriptor.h, ...}
├── src/
│   ├── bag.c
│   ├── descriptor.c
│   ├── cbor.c           thin wrapper around tinycbor
│   └── error.c
└── tests/

fss-runtime-rs/
├── ...
```

## `fss-zenoh-<lang>/`, `fss-fmi-<lang>/`, ... (per-transport runtimes)

```
fss-zenoh-c/
├── README.md
├── include/fss/zenoh.h
├── src/
│   ├── session.c
│   ├── scouting.c
│   ├── manifest.c
│   ├── short-id-negotiate.c
│   └── shm.c
└── tests/
```

## A user node project

```
my-cpu-model/
├── README.md
├── CMakeLists.txt | Cargo.toml
├── fss.toml                        my CDDL packages, my streams
├── src/main.{c,rs,...}             my behaviour
└── build.sh                        invokes fss-gen during build
```

## The diagram

```
                 fss-standard            ← tiny, slow, normative
                       │
            ┌──────────┼──────────┐
            ▼          ▼          ▼
     fss-interfaces fss-gen  fss-runtime-*
     (community    (codegen  (per-lang glue,
      packages)    tooling)   per-transport glue)
            │          │          │
            └──────────┴──────────┘
                       │
                       ▼
               user node projects
```

The arrows are dependency flows.  The standard depends on nothing.
Everything else depends on the standard.

## Property worth emphasising

The standard is **frozen** in shape: two CDDL files and a small spec.
Everything that moves fast — interface libraries, codegen, transport
glue — lives outside.  That's what makes the standard a standard.
