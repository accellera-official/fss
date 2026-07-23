# languages/fmi — FMI 3.0 Co-Simulation binding

`fss-fmi` is the FSS language binding for FMI 3.0 Co-Simulation. It is
protocol- and carrier-agnostic: it provides the FMI *mechanics* (load an
FMU, drive its clocks/variables/steps) and nothing about any particular
protocol. The CAN-over-FMI mapping, for example, lives in the example
`reference/examples/fss-artefacts/can-fmi-fss/`, not here.

## Scope (read this first)

FMI is a large standard; this binding covers **one direction of one part**
of it. Precisely:

- **IN SCOPE — importing and driving a single FMU.** `fss-fmi` `dlopen`s one
  FMU, resolves its `fmi3*` Co-Simulation entry points, and steps it:
  `fss_fmi_open` (Instantiate → EnterInitializationMode →
  ExitInitializationMode → EnterStepMode), then the event/step accessors
  (`set_clock` / `set_binary` / `get_u32` / `get_u64` / `step` /
  `enter_event` + `advance`), then `fss_fmi_close` (Terminate → FreeInstance).
  In FMI terms, this binding plays the **importer** (the co-simulation
  master's per-FMU driver) for **one** FMU.

- **OUT OF SCOPE (for now):**
  - **FMU export.** Making an FSS federation *appear as* an FMU to an
    external FMI master (exporting `fmi3*` entry points) is not provided.
  - **System / SSP import.** Orchestrating *many* FMUs with connections
    (an `.ssp` system, i.e. a full FMI "simulator" in the colloquial sense)
    is a federation/orchestration concern, not this binding. An FSS
    federation composes nodes via the transport; each FMU node uses this
    binding to drive its own FMU.
  - **Model Exchange** and **Scheduled Execution** interface types — only
    Co-Simulation is wired.

So "FMI binding" here means "an FSS node that wraps one imported
Co-Simulation FMU", not "an FMI simulator". Export and SSP are deferred
until a federation needs them.

## Surface

See `fmi.h` for the full API. The binding requires the FMU to export the
Co-Simulation entry points it uses; it self-skips at build time if the
FMI 3.0 headers were not fetched (`FMI_HEADERS_DIR` unset).
