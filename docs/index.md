---
hide:
  - navigation
---

<div class="fsmc-hero" markdown="1">
<div class="fsmc-hero__badge">v0.16.0 &middot; C++17 &amp; Native Pure-C99 &middot; Multi-FSM SysML v2.0 &middot; LTL / CTL</div>

# Universal State Machine Compiler

**`fsmc`** is the deterministic, zero-dependency state machine compiler and formal verifier for safety-critical systems—bridging **OMG SysML v2.0** (including multi-file `import`, conjugated `~PortDef`, and `--state-def`), **MathWorks Stateflow**, **W3C SCXML**, **Cameo XMI**, **nuXmv SMV**, visual diagrams, and canonical **`ir-json` (v1.0)** with LTL/CTL verification, split C++17 headers, native bare-metal Pure-C99 (`--target c99`), C99 FFI bridges, and SHA-256 attested system manifests.

<div class="fsmc-hero__actions" markdown="1">
[Quickstart Guide](getting_started/quickstart.md){ .md-button .md-button--primary }
[Workflow Overview](getting_started/index.md){ .md-button }
[Native Pure-C99](runtime_api/c99_backend.md){ .md-button }
</div>
</div>

---

## Choose Your Path in 30 Seconds

<div class="grid cards" markdown>

-   :material-language-cpp:{ .lg .middle } **1. Compile a Model to C++17+**

    ---

    Author or import a SysML v2, Stateflow, SCXML, or diagram model, verify it with `--check` / `-V`, and generate single or split (`*_ports.hpp` + `*_fsm.hpp`) zero-heap C++17+ headers.

    [:octicons-arrow-right-24: Quickstart (C++17)](getting_started/quickstart.md) &nbsp;·&nbsp; [:octicons-arrow-right-24: Split Headers & C ABI](runtime_api/c_abi_and_split_interfaces.md)

-   :material-chip:{ .lg .middle } **2. Compile a Model to Bare-Metal Pure-C99**

    ---

    Targeting an MCU with a **C-only toolchain** (zero C++ compiler or runtime)? Emit strict ISO C99 `<stem>.h` + `<stem>.c` with FNV-1a snapshots, `services_t`, and static `outbox` routing.

    [:octicons-arrow-right-24: Pure-C99 Backend Reference](runtime_api/c99_backend.md) &nbsp;·&nbsp; [:octicons-arrow-right-24: Step 9 Tutorial](tutorials/09_baremetal_c99_and_multi_fsm.md)

-   :material-code-braces:{ .lg .middle } **3. Use the Header-Only C++17+ Library**

    ---

    Prefer authoring transition tables directly in C++ without code generation? Include `<fsm/fsm.hpp>` for synchronous (`fsm::fsm`), lock-free ISR (`fsm::spsc_fsm`), and async (`fsm::thread_safe_fsm`) engines.

    [:octicons-arrow-right-24: Backends & Runtimes](runtime_api/index.md) &nbsp;·&nbsp; [:octicons-arrow-right-24: Synchronous Engine](runtime_api/synchronous_fsm.md)

</div>

---

## Why Engineers Choose `fsmc`

<div class="grid cards" markdown>

-   :material-translate:{ .lg .middle } **9 Modeling Frontends, 1 IR**

    ---

    Ingest SysML v2, Stateflow XML, Cameo XMI 2.1, SCXML, SMV, JSON, PlantUML, Mermaid, or Graphviz DOT into a single canonical `FsmIr` graph—and transpile cleanly across notations.

    [:octicons-arrow-right-24: Modeling Languages](formal_languages/index.md)

-   :material-shield-check-outline:{ .lg .middle } **Built-In Formal Verification**

    ---

    Check deadlocks, reachability, interval guard satisfiability, WCET bounds, and LTL/CTL temporal properties natively—or export directly to **nuXmv**, **RTM matrices**, and **MC/DC** GoogleTest harnesses.

    [:octicons-arrow-right-24: Verification & Safety](verification_and_safety/index.md)

-   :material-memory:{ .lg .middle } **C++17 & Native Pure-C99 Backends**

    ---

    Emit split `*_ports.hpp` + `*_fsm.hpp` C++17 headers (`--target cpp`), native bare-metal ISO C99 `<stem>.h` + `<stem>.c` (`--target c99`, zero C++ runtime), or C99 FFI bridges (`--c-abi`) with static `OutPorts::outbox` event emission.

    [:octicons-arrow-right-24: Split Interfaces & C99](runtime_api/c_abi_and_split_interfaces.md)

-   :material-cogs:{ .lg .middle } **34 Middle-End Compiler Passes**

    ---

    Mandatory `verify-ir-integrity` gate, deterministic optimization, orthogonal product flattening, connective junction chaining, submachine inlining, dynamic C++ plugins, and `--diagnostics=json`.

    [:octicons-arrow-right-24: Middle-End Passes](internals/middleend_passes.md)

</div>

---

## Compiler Pipeline Architecture

```mermaid
flowchart TB
    Frontend["<b>1. Frontend Ingestion (9 Formats + ir-json)</b><br/>SysML v2.0 (multi-file) · Stateflow · Cameo XMI · SCXML · SMV · JSON · PlantUML · Mermaid · DOT"]
    IR["<b>2. Canonical FsmIr & 34 Middle-End Passes</b><br/>verify-ir-integrity · Guard Simplification · EFSM Intervals · LTL / CTL · IR Simulator"]
    Backend["<b>3. Zero-Heap Backend Emission</b><br/>Split C++17 · Native Pure-C99 · C99 ABI · Manifest + SHA-256 · SMV · RTM · MC/DC"]

    Frontend --> IR --> Backend
```

### Compiler Subsystems

1. **Frontend Ingestion**: Parses statechart models from 9 formats (OMG SysML v2, W3C SCXML, MathWorks Stateflow XML / SLX, Cameo XMI 2.1, nuXmv SMV, PlantUML, Mermaid, Graphviz DOT, and Canonical JSON) into the unified `FsmIr` AST.
2. **Middle-End Analysis & Formal Verification**:
    - **Pass Optimization & Analysis Pipeline**: Orchestrated by **`fsmc`** and **`fsm-opt`**, registering 34 transformation passes (29 in the verified 7-stage pipeline starting with `verify-ir-integrity`, plus `-O1`/`-O2` optimizations, dynamic C++ plugins, and `--pipe-through` filters) covering dead-state pruning, determinism enforcement, guard simplification, constant folding, Cartesian orthogonal product flattening, WCET / Zeno-cycle checks, submachine inlining, sampled change triggers, and connective junction chaining.
    - **Extensibility**: Unix filter pipeline (`--pipe-through <cmd>`) streaming JSON AST over stdin/stdout, and dynamic runtime C++ pass plugin loading (`--load-pass-plugin <path.so>`).
    - **EFSM Invariant & Guard Analysis**: Evaluates datapath contracts, range constraints, and guard satisfiability via static abstract interpretation over interval lattices with formal Widening ($\nabla$) and dead transition pruning.
    - **Symbolic Model Checking**: Proves temporal safety and liveness formulas specified in Linear Temporal Logic (LTL) and Computation Tree Logic (CTL) natively via fixed-point evaluation and exports to nuXmv / SMV.
3. **Backend Target Emission**:
    - **Model Transpilation**: Converts models losslessly between supported representation formats (SysML v2, SCXML, PlantUML, Mermaid, DOT, Stateflow).
    - **Formal Logic Emitters**: Generates symbolic transition systems for external model checkers (SMV / nuXmv).
    - **Safety & Verification Synthesis**: Synthesizes standalone GoogleTest C++ harnesses verifying Modified Condition / Decision Coverage (MC/DC) for safety-critical certification (DO-178C / ISO 26262).
    - **Traceability Matrices**: Generates formal Requirement Traceability Matrices (RTM) in Markdown and JSON from `satisfy requirement` and `@fsm:state satisfies` annotations.
    - **Target Code Generation**: Emits zero-heap C++17+ headers (single or split, compiling under C++17/20/23) or native Pure-C99 (`--target c99`) with strict 4-domain memory partitioning (`InPorts`, `OutPorts`, `Registers`, `Services`), deterministic real-time timer (`tick(dt)`), continuous `do_activity`, dual actions (`fsm::seq_`), circular flight recorder buffer, and `fsm::snapshot_recorder` for zero-heap time-travel state rollbacks.

---

## Core Capabilities

| Capability | Description | Reference Documentation |
| :--- | :--- | :--- |
| **Universal Transpilation** | Ingest any supported format across 9 MBSE, formal, and visual notations, and export to any target format (including Stateflow XML). | [Modeling Languages](formal_languages/index.md) |
| **Formal Model Checking (LTL & CTL)** | Prove temporal safety properties (LTL/CTL) natively via fixed-point evaluation and abstract interpretation without external dependencies. | [Verification & Safety](verification_and_safety/index.md) |
| **Middle-End Passes & Optimizer (`fsm-opt`)** | 34 registered passes (29 across the 7-stage verified pipeline including `verify-ir-integrity`), connective junction chaining, dead-state pruning, Cartesian product flattening, WCET bounds, Unix filters (`--pipe-through`), and C++ plugins. | [Middle-End Passes](internals/middleend_passes.md) |
| **Safety & Test Synthesis (MC/DC)** | Synthesize GoogleTest suites certifying Modified Condition / Decision Coverage for DO-178C / ISO 26262 compliance. | [MC/DC Synthesis](verification_and_safety/mcdc_synthesis.md) |
| **Partitioned Memory Model** | Replaces unstructured context objects with 4 segregated domains: `InPorts`, `OutPorts`, `Registers`, and `Services`. | [Core Concepts](concepts/index.md) |
| **Deterministic Execution** | C++ reference backend operates with 0 bytes heap allocation, 0 virtual tables, deterministic timer (`tick(dt)`), continuous `do_activity`, and $O(1)$ dispatch time. | [Memory & Real-Time](runtime_api/memory_and_realtime.md) |
| **Zero-Heap Time-Travel Rollback** | Integrated `fsm::snapshot_recorder<Capacity, MaxSize>` circular buffer for state checkpointing, HIL fault injection recovery, and time-travel replay. | [Introspection & Trace](runtime_api/introspection_trace.md) |

---

## Core Workflow at a Glance

```bash
# 0. Fast static + lowering check (no output files; add -t c99 for the C99 backend)
fsmc -i mission.sysml --check

# 1. Formally verify structural soundness and temporal invariants (with JSON diagnostics)
fsmc -i mission.sysml --verify --diagnostics=json --cex-gtest mission_cex_test.cpp

# 2. Simulate an event trace directly on canonical IR before codegen
fsmc -i mission.sysml --simulate --trace trace.json

# 3. Export Requirement Traceability Matrix or MC/DC GoogleTest harness
fsmc -i mission.sysml --rtm=rtm_matrix.md --harness mission_mcdc_test.cpp

# 4. Compile to split C++17 headers, C99 ABI bridge and manifest (multi-file output needs -d)
fsmc -i mission.sysml -d gen --namespace mission --c-abi --manifest

# 5. Or native bare-metal Pure-C99 (gen/mission.h + gen/mission.c, no C++ runtime)
fsmc -i mission.sysml --target c99 -d gen --stem mission --manifest
```

In your C++ application, interact strictly through the segregated 4-domain boundary (`InPorts`, `OutPorts`, `Registers`, `Services`):

```cpp
#include "mission_fsm.hpp"

int main() {
    mission::MissionFSMRegisters reg{};
    mission::MissionFSM sm(reg);

    mission::MissionFSMInPorts in{};
    mission::MissionFSMOutPorts out{};

    sm.dispatch(mission::CalibrateOk{}, in, out); // Reactive transition
    sm.step(in, out);                             // Periodic control step
}
```

Ready to get started? Follow the **[Quickstart Tutorial](getting_started/quickstart.md)** for a complete runnable project, or see the **[Multi-Target Roadmap](runtime_api/multi_target_roadmap.md)** for the planned Rust (`no_std`) target RFC.

---

## Documentation Roadmap

1. **[Getting Started](getting_started/index.md)**: Installation, runnable UAV quickstart, CLI flags, cheat sheet, and CMake integration.
2. **[Core Concepts](concepts/index.md)**: Dual-paradigm execution semantics (`dispatch` vs `step`), HFSM hierarchy, and the 4-domain datapath.
3. **[Step-by-Step Tutorials](tutorials/index.md)**: Progressive tutorials from basic statecharts to verification, C++ runtimes, and Stateflow Digital Twins.
4. **[Modeling & Verification](formal_languages/index.md)**: Language guides (SysML v2, Stateflow, Cameo XMI, SCXML, SMV, PlantUML, Mermaid, DOT) and [Verification Guides](verification_and_safety/index.md).
5. **[Backends & Runtimes](runtime_api/index.md)**: Native Pure-C99 (`--target c99`), split C++17 headers & C99 FFI (`--c-abi`), synchronous `fsm`, lock-free `spsc_fsm`, `thread_safe_fsm`, flight recorder, and snapshot replay.
6. **[Technical Reference](reference/index.md)**: CLI options, C++ runtime API reference, CMake macros, and test suite catalog.
7. **[Compiler Internals](internals/index.md)**: Pipeline architecture, `FsmIr` schema, 34 middle-end passes, and developer recipes.

---

## License

`fsmc` is open-source software licensed under the [MIT License](https://github.com/simoneCavalleri/fsmc/blob/main/LICENSE).
