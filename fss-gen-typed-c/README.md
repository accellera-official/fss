# fss-gen-typed-c — CDDL → C codegen for FSS

Reads a CDDL descriptor package, emits a C header declaring typed
setter / getter wrappers around `fss_bag_t`, and (optionally) the
matching `.c` implementation.

## What it handles

- Top-level **record types** `name = { field: type, ... }`
- Top-level **enum-of-strings** `name = "a" / "b" / "c"`
- Top-level **leaf typedefs** `name = uint .size 8`, `name = bstr`,
  `name = tstr`, etc.
- Field types: `tstr`, `bstr`, `uint`, `int`, `float64`, `bool`
- **Cross-references** between defined types — e.g. a record field
  whose type is another record/enum/leaf in the same package
- Optional fields (`? key:`)
- **Implementation generation** — full setter/getter bodies for
  every declared accessor, ready to compile

## What it does NOT yet handle

- **Lists** `[* T]` and `[* tstr]` — emit a placeholder field with
  comment, must be hand-completed
- Tuples / fixed-size arrays
- Generics
- Tagged values, control operators (`.cbor`, `.regexp`, `.size`, …)
  beyond what the existing primitives cover
- Multiple alternations in a single field type (CDDL `/`)

The hand-written reference accessors in `fss-runtime-c/include/fss/`
remain canonical for `fss:basics`, `fss:tlm-fields`, etc., but are no
longer the only thing that works — the codegen produces equivalent
output for the supported subset, validated by a CBOR round-trip
test (`cmake --build build --target test-gen`).

## Build

```
cd fss-gen-typed-c
cargo build --release
```

## Run directly

```
./target/release/fss-gen-typed-c \
    --input        ../interface-examples/fss-basics.cddl \
    --output       /tmp/basics_gen.h \
    --output-impl  /tmp/basics_gen.c \
    --prefix       fss-community-basics \
    --package      fss-community:basics
```

## CMake integration

Helper function `fss_gen_typed_c(<cddl> <header> <impl> <prefix> <package>)`
registers a custom command that re-runs the codegen on changed inputs.
See `fss-gen-typed-c/CMakeLists.txt` for the demo target
`fss-basics-gen` which generates and compiles the `fss-basics`
package, plus `test-gen` which runs a smoke-test round-trip against
the generated API.

## Comparison: hand-written vs generated for fss-basics

|                     | Hand-written           | Generated (`build/fss-gen-typed-c/generated/`) |
|---------------------|------------------------|----------------------------------------|
| Header source       | `fss/basics.h`         | `fss/basics_gen.h`                     |
| Impl source         | `src/basics.c`         | `fss/basics_gen.c`                     |
| Function names      | `fss_bag_set_basics_*` | `fss_bag_set_*`                        |
| Type names          | `fss_basics_*_t`       | `fss_community_basics_*_t`             |
| Lines of code       | ~120                   | ~135 (longer due to fully-qualified names) |
| Lists in `identity` | hand-coded             | placeholder (still TODO)               |

Every other shape (record, enum, leaf bstr, leaf scalar,
cross-references) round-trips identically — see `tests/test_gen.c`.

## Architecture

The codegen is a thin Rust binary on top of the
[`cddl`](https://crates.io/crates/cddl) crate (~750 LOC including
both header and impl emission).  Single-pass over the AST:

1. Collect all top-level rule names → user-type set
2. For each rule:
   a. Classify as record / enum / leaf / unsupported
   b. Emit C type declaration into header
   c. Emit setter/getter declaration into header
   d. (If `--output-impl`) Emit setter/getter body into impl

Cross-references resolve at step (b)/(d) by checking the user-type
set; if the referenced type is defined in the same package, we
emit `<name>_t` as the C type.  Cross-package references would
need an additional `--include` mechanism.

## Suggested next bits of work

1. **List support.**  Top-level lists (`name = [* T]`) can be modelled
   as repeated fields with the same qname — this matches how
   `fss-discovery/stream` works in practice.
2. **Bag-reuse-friendly setters.**  Currently every setter calls
   `fss_bag_add` which allocates from the bag's arena.  An
   alternative would be to add a setter-on-existing-field variant.
3. **CBOR encoding tag.**  Right now setters use `encoding="raw"`.
   When the schema author knows their fields cross a process
   boundary, they may want `"cbor"` instead.  Add a per-package or
   per-field annotation to control this.
4. **Cross-package references.**  A descriptor in package A
   referencing a type in package B (e.g. `fss-community:lifecycle`'s
   `result.status` referencing `fss-community:basics/status`).  Needs
   a small import graph.
