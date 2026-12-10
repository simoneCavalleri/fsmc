# Formal Verification & Static Analysis

State machines in embedded and real-time systems often suffer from subtle edge cases: deadlocks, unreachable states, overlapping guards, and race conditions between asynchronous events.

`fsmc` incorporates compile-time static analysis and model checking passes directly into the compiler pipeline. These checks help identify structural flaws, verify temporal properties, and analyze numerical data paths before generating C++ code.

---

## Verification Quickstart

Given a state machine model with formal annotations (`controller.sysml`):

```sysml
package SystemOperations {
    private import ScalarValues::*;

    state def Controller {
        in battery_charge : Real { assert constraint { battery_charge >= 0.0 and battery_charge <= 100.0 } }
        
        // Safety property: mutually exclusive operational states
        // @fsm:property DisjointState = "G !(Active && Fault)";

        // Liveness property: low battery leads to SafeHold
        // @fsm:property SafeRecovery = "G (LowBattery -> F SafeHold)";

        entry; then Standby;
        state Standby;
        state Active;
        state SafeHold {
            satisfy requirement REQ_SAFE_HOLD;
        }
        state Fault;
        // ...
    }
}
```

Run the compiler verification pass with:

```bash
fsmc -i controller.sysml --verify
```

### Compiler Output Example:
```text
============================================================================
 Formal Model Verification Report: Controller
============================================================================
 Input File:       controller.sysml
 States:           4
 Total Events:     6
 Transitions:      8
 Choice Nodes:     0
 Deferred Triggers:0
----------------------------------------------------------------------------
 Diagnostics:
  (No warnings or errors detected. Model is formally sound!)
----------------------------------------------------------------------------
 Formal Temporal Properties (2):
  [PASSED] DisjointState (G !(Active && Fault))
  [PASSED] SafeRecovery (G (LowBattery -> F SafeHold))
----------------------------------------------------------------------------
 Verification Status: PASSED (Model Sound & Properties Verified)
============================================================================
```

---

## `--check` vs `--verify`: Which One Should I Run?

| | `fsmc --check` | `fsmc -V` / `--verify` |
| :--- | :--- | :--- |
| **Purpose** | Fast static, semantic and **target lowering** validation | Full exhaustive verification report |
| **What it runs** | Parsing, `verify-ir-integrity`, semantic validation, then the lowering pipeline and backend validator for `-t cpp` (default) or `-t c99` | Everything above plus LTL/CTL model checking, EFSM interval analysis, race/livelock/WCET checks, `@fsm:property` proofs |
| **Output files** | None (exit code + diagnostics only) | None (verification report; optional `--cex-gtest <file>`) |
| **Typical cost** | Milliseconds | Grows with the explored state space |
| **Use it** | On every save, in IDE hooks and pre-commit; to confirm a model can be generated for `-t c99` | In CI gates, before releases and for certification evidence (`--rtm=<file>`, `--harness <file>`) |

```bash
# Local development loop: is this model valid and generatable for both backends?
fsmc -i controller.sysml --check
fsmc -i controller.sysml --check -t c99

# CI gate: prove properties, treat warnings as errors, emit structured diagnostics
fsmc -i controller.sysml -V -Werror --diagnostics=json --cex-gtest controller_cex_test.cpp
```

---

## The Verification Pipeline

`fsmc` evaluates models through a sequence of static analysis and model checking passes:

```mermaid
flowchart TD
    Model["Input Statechart<br/>Specification"] --> G1

    subgraph Pipeline["Compiler Verification Pipeline"]
        G1["1. Topology Analysis<br/>Unreachable states, deadlock traps,<br/>and choice completeness"]
        G2["2. EFSM Interval Analysis<br/>Port range checks and<br/>unsatisfiable guard detection"]
        G3["3. Guard Determinism<br/>Overlapping condition intervals<br/>and priority disambiguation"]
        G4["4. Temporal Model Checking<br/>Safety invariants, liveness response,<br/>and counterexample traces"]
        G5["5. Requirement Traceability<br/>Requirement coverage report<br/>(satisfy requirement / RTM)"]

        G1 --> G2 --> G3 --> G4 --> G5
    end

    G5 --> Verified["Verified AST (FsmIr)<br/>C++ Code Generation"]
    G5 --> SMV["SMV Logic Export<br/>External Theorem Provers"]
```

---

## Verification Capabilities

| Analysis Module | Primary Target | Description | Guide |
| :--- | :--- | :--- | :--- |
| **Model Checking (LTL/CTL)** | Temporal Properties | Evaluates safety invariants (`INVARSPEC`), reachability, and response formulas against the transition graph. | [Model Checking](model_checking.md) |
| **Interactive IR Simulation** | Event Traces | Executes JSON or line-based traces directly on `FsmIr` (HFSM LCA, history, deferred recall, `--trace-out`). | [IR Simulation](ir_simulation.md) |
| **EFSM Interval Analysis** | Numerical Variables | Abstract interpretation bounding numerical variables and detecting dead guards. | [Interval Analysis](interval_analysis.md) |
| **MC/DC Test Synthesis** | Boolean Decisions | Derives independence test pairs and generates GoogleTest C++ suites for compound guard decisions. | [MC/DC Coverage](mcdc_synthesis.md) |
| **Requirement Traceability (RTM)** | Specification Auditing | Generates Markdown and JSON requirement coverage reports from `satisfy requirement` / `@fsm:state satisfies` annotations. | [RTM Specification](rtm_matrix.md) |
| **SMV Logic Export** | External Tooling | Exports standard SMV specifications for external verification with nuXmv / NuSMV. | [nuXmv / SMV Guide](../formal_languages/smv_nuxmv.md) |

---

## Documentation Roadmap

Explore the dedicated chapters below for detailed specifications, mathematical principles, and practical examples:

- **[Temporal Model Checking (LTL & CTL)](model_checking.md)**: Details on transition graph evaluation, temporal operators (`G`, `F`, `U`, `X`, `->`), and counterexample failure traces.
- **[Interactive IR Simulation & Trace Analysis](ir_simulation.md)**: Running `--simulate`, JSON trace inputs, `--trace-out` reports, and `--cex-gtest`.
- **[EFSM Data Path & Interval Analysis](interval_analysis.md)**: Variable interval propagation $[\text{lo}, \text{hi}]$ and detecting unsatisfiable guards (`W0302`).
- **[MC/DC Test Synthesis](mcdc_synthesis.md)**: Synthesis of GoogleTest C++ suites verifying Modified Condition / Decision Coverage on guard conditions.
- **[Requirement Traceability Matrix (RTM)](rtm_matrix.md)**: Tagging requirements with `satisfy requirement` / `@fsm:state satisfies` and exporting coverage reports.
- **[nuXmv / SMV Symbolic Logic Export](../formal_languages/smv_nuxmv.md)**: Translating statecharts into canonical SMV files for external toolchains.
