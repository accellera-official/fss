# FSS reference implementation: known limitations

Non-critical gaps in the **reference orchestrator/agent** (the `matrix_host` +
`fss-agent-c` pull path). None affects the FSS ABIs or the standard itself: the
spec permits any transport and any wiring; the examples just wire them narrowly.
Recorded here so they are not forgotten.

## 1. Control-plane bootstrap transport is hard-coded to `shm`

- **What:** the breadcrumb's `transport` is the compile-time constant
  `FSS_CONTROL_XPORT = "shm"` (`runtime/orchestrator/engine.c:37`). Both
  orchestrator&harr;agent channels (topology *pull* and lifecycle *push*) are
  created on it.
- **Impact:** a genuinely remote federation cannot work: a remote agent
  cannot attach an `shm` control channel. The data plane already picks a transport
  by name per edge (`inproc`/`shm`/`zenoh`); only the control bootstrap is fixed.
- **Why non-critical:** every current example co-locates the orchestrator with (or
  forks) its agents on one host, where `shm` is fine.
- **Fix (small):** transport is already resolved by name via
  `fss_load_channel_named`; thread a `--control <name>` through `matrix_host` into
  `plan` and replace the constant.

## 2. Lifecycle channel is a separate breadcrumb field, not part of the pulled plan

- **What:** the breadcrumb carries `{transport, control, lifecycle}`. The
  `lifecycle` channel (orchestrator&rarr;agent stop push, `control::instr{STOP}`)
  is named in the breadcrumb rather than delivered in the pulled topology plan.
- **Impact:** the breadcrumb carries a teardown concern that is not strictly
  bootstrap; inconsistent with configuration, which is *not* a breadcrumb field.
- **Why non-critical:** it works, and the hard constraint is satisfied: stop
  needs its own orchestrator-initiated channel because the topology channel is a
  *pull* (agent is the initiator, orchestrator the responder), so you cannot push
  a stop down it.
- **Fix:** the orchestrator already provisions the lifecycle channel up front
  (`engine.c:218`); move its *attach* into the pulled plan (an attach-as-TARGET
  step, like the data/sim/time edges), shrinking the breadcrumb to
  `{transport, control}`. Only *how the agent learns to attach it* moves onto the
  pull plane; the separate channel stays. Cost: loses the pre-pull kill-switch
  (mitigated by killing the process).

## 3. Cross-process federation throughput is not cleanly measurable

Surfaced while trying to build a language$\times$transport$\times$time result. In
the **cross-process** transports the per-transaction federation time cannot be
measured cleanly:

- **Zenoh drops frames at scale.** The best-effort Zenoh pub/sub delivers only a
  fraction at any `N` well above the matrix's 16 (measured `dev count=175/200` at
  N=200), so a full run never completes and there is no steady-state throughput.
  It passes the matrix only because that runs at N=16. Needs flow-control /
  reliable delivery (or an ack window) before Zenoh throughput means anything.
- **shm SC/Rust runs intermittently deadlock at higher `N`.** The known
  `b_transport`-vs-time teardown transient (the `--repeat until-pass` case, the
  psystemc-deferred passive-`b_transport` fix) blocks the 2nd frame-count needed
  for a steady-state estimate: 3/3 hangs for rust and sc at N=4000. fmi/python
  completed (steady ~164 / ~260 us via two-point subtraction).
- **Teardown sits inside the timing bracket.** `platform_host` brackets the run
  including child fork/teardown (~250 ms fixed), so cross-process `ns_per_txn` is
  fixed-dominated at low `N` (633 us at N=500) and needs two-point subtraction
  `(T(N2)-T(N1))/(N2-N1)` to recover steady-state.

Net: only **in-process** federation timing is clean here (the language-cube 3D in
the paper). A language$\times$transport surface awaits the above cleanups.

## Dead code (cleanup, harmless)

- **Unused `sim::EventCode` values.** Only `Bound`, `Elaborated`, `Stopped` are
  live. `Started` is *handled* as a `Bound` alias but never emitted (only a Rust
  unit test sends it, `languages/rust/src/lib.rs:1516`); `Paused`/`Resumed` are
  never emitted or handled (`sim_receive` default: no-op). Defined in
  `atoms/sim/EventCode.libsonnet`.
- **Vestigial `done` latch.** The orchestrator's federation-status handler maps
  `Stopped` &rarr; `done` (`runtime/orchestrator/orchestrator.c:154`), but no
  artefact ever sends `Stopped` upward: `send_sim_up` only ever sends
  `Elaborated` (`artefact.h:1353`). Completion is detected by frame count / child
  exit, so `done` is never set.

## Reference facts (so the above is unambiguous)

- `Bound` and `Stopped` are **local** signals: an artefact's agent raises them on
  its *own* models' `fss/sim`, never across a channel.
- `Elaborated` is the **only** `sim::event` that crosses between parties: it flows
  sink&rarr;source up the chain (device&rarr;controller&rarr;initiator), and the
  source's `Elaborated` reaches the orchestrator (how it learns the federation is
  running). It is the start barrier.
- **Stopping** is (a) the `fss/time` *open-window* detach cascade, model-driven,
  sink&rarr;source; and (b) the `control::instr{STOP}` lifecycle push,
  orchestrator-driven, to make process teardown prompt. Never a `sim::event`
  across parties.
