# FSS Specification — Versioning

Three independently versioned things:

| Versioned thing                | Versioned how                              |
|--------------------------------|--------------------------------------------|
| The bag mechanism (`fss-bag`)  | `schema-version` field in every bag        |
| The well-known descriptors     | Same as descriptor packages — semver       |
| Each descriptor package        | Per-package `version`, semver              |

## Bag-mechanism versioning

The `schema-version` field in `fss-bag` (default `"0.1.0"` if absent)
identifies the version of the bag definition itself — the structure
of the wrapper, not its contents.

The bag mechanism is intended to evolve very slowly.  Major bumps
require an explicit standards-process step.

A receiver that encounters a higher major bag-schema-version SHOULD
refuse the bag.  A receiver that encounters a higher minor or patch
SHOULD accept it.

## Descriptor-package versioning

Per `03-descriptor-mechanism.md`:

- **Patch**: editorial only.
- **Minor**: additive.
- **Major**: breaking.

A bag-field's `version` carries the package version.  Receivers MAY
accept fields from compatible versions; SHOULD pass through
incompatible ones unchanged.

## What this enables

Two real-world scenarios FSS handles cleanly:

### Scenario A: Vendor extension

A vendor publishes `com.acme:smmu-extra@0.1.0` with a new descriptor
`com.acme:smmu-extra/stream-id`.  Existing federation members do not
need to upgrade — they forward the field unchanged.  Members that
want to use the new field add the package to their build and get
typed accessors.

### Scenario B: Schema evolution

A community-maintained package `fss-community:tlm-fields` evolves
from `0.1.0` to `0.2.0`, adding an optional `secure` field to
`address`.  Old senders produce no `secure`; new receivers see
`secure: none`.  Old receivers seeing a `0.2.0`-tagged field check
their package-evolution rules: if minor-bump-tolerant, decode and
ignore the new field; otherwise drop or forward.

### Scenario C: Major break

`fss-community:tlm-fields` goes to `1.0.0` with renamed types.  Old
and new versions cannot decode each other's fields.  Federations
either upgrade in lockstep or insert an adapter that reads
`0.x.y` fields and emits `1.0.0` fields (still over the same bag
mechanism).

## Migration adapters

When a federation cannot upgrade in lockstep, an **adapter node**
sits between old and new.  An adapter is just a normal FSS node
that subscribes to bags using `0.x` descriptors, decodes them,
re-encodes them with `1.0` descriptors, and republishes.  No
special FSS feature is needed; the bag mechanism handles it.

## Version negotiation at session start

Two peers MAY exchange a small bag at session start declaring the
descriptor packages they understand and at what versions.  This is
not normative; transports may automate it as part of their
discovery / scouting.

## Deprecation

A descriptor MAY be marked deprecated by adding a comment in its
CDDL definition.  Tooling SHOULD warn on use.  Deprecation does not
remove the descriptor; that requires a major version bump.
