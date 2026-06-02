// Sim-events protocol — single phase-transition / time-advance request.
//
// Spec:           docs/spec/04-protocols.md
// Atom registry:  atoms/{sim,fss}/
//
// v0.1 specifies only individual phase-transition / time-advance
// carriers (one round-trip per event).  Multi-message phase
// choreography is design-pending — see this protocol's README.

local sim = import '../../atoms/sim.libsonnet';
local core = import '../../atoms/core.libsonnet';

{
  name: 'sim::event',
  atoms: [
    // Phase / time-advance event code.
    { atom: sim.EventCode,   byte_offset: 0  },

    // Absolute simulation time in femtoseconds (relevant for
    // AdvanceTime, EventBoundary).
    { atom: sim.Time,        byte_offset: 8  },

    // Response code.
    { atom: sim.Status,      byte_offset: 16 },

    // Extension hook (sub-meta): no data-region bytes.
    { atom: core.Extensions },
  ],
}
