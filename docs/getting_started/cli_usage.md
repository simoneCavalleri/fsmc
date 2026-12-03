# Command-Line Tools Reference

The `fsmc` toolchain provides two dedicated CLI executables with a unified option model:

1. **`fsmc`**: The primary compiler driver, code generator, verifier, simulator, and model transpiler.
2. **`fsm-opt`**: The intermediate representation optimizer, static analyzer, and pass executor.

---

## 1. `fsmc` Compiler Driver

### Synopsis
```text
fsmc [OPTIONS] <model_file>
fsmc -i <model_file> -d <out_dir> [--stem <name>] [OPTIONS]
fsmc -i <model_file> -e <format> [-o <out_file>]
fsmc -i <model_file> --check | -V/--verify | --simulate
fsmc --export-runtime <dir>
```

!!! note "Option Syntax Convention"
    All value-taking options accept both space-separated (`--option value`) and assignment-style (`--option=value`) syntax. Options with **optional** values (`--manifest[=<file>]`, `--rtm[=<file>]`, `--list-machines[=json]`) accept values **only** via `=`, preventing accidental consumption of positional input files. Use `--` to terminate option parsing before filenames starting with `-`.

### Options Reference

#### Input, Output & Multi-Machine Options
| Flag | Description | Default |
| :--- | :--- | :--- |
| `-i, --input <file>` | Input model file (`.ir.json`, `.sysml`, `.sfx`, `.slx`, `.smv`, `.puml`, `.mmd`, `.xmi`, `.scxml`, `.json`, `.dot`), or `-` for `stdin`. | Positional argument |
| `-o, --output <file>` | Single-file output path (for single-header C++17 or `-e/--emit`). Rejected on multi-file modes (`--layout split`, `-t c99`, `--c-abi`). | `stdout` |
| `-d, --out-dir <dir>` | Output directory for multi-file code generation (`<stem>_ports.hpp` + `<stem>_fsm.hpp`, `<stem>.h` + `<stem>.c`, `<stem>_c.h` + `<stem>_c.cpp`, `<stem>.manifest.json`). | None |
| `--stem <name>` | Override the generated filename stem when using `-d/--out-dir`. | `snake_case(<fsm_name>)` |
| `--depfile <file>` | Write a Make/Ninja dependency file listing the input model, imported SysML v2 files, sidecar, and inlined submachines. | None |
| `-t, --target <cpp\|c99>` | Target code generator backend: `cpp` (C++17) or `c99` (bare-metal Pure-C99). | `cpp` |
| `-n, --name <name>` | Override generated state machine class/struct name. | Inferred from model or filename |
| `-N, --namespace <ns>` | Generated C++ namespace enclosing the state machine types. | `fsm_generated` |
| `-f, --format <fmt>` | Override input parser format: `auto`, `ir-json`, `sysml2`, `scxml`, `stateflow`, `smv`, `cameo`, `plantuml`, `mermaid`, `dot`, `json`. | `auto` |
| `-s, --sidecar <file>` | Explicit companion manifest file (`.fsm.yaml`, `.fsm.json`). | Auto-discovered |
| `-I, --import-dir <dir>` | Search directory for SysML v2 `import <Pkg>::*;` packages (repeatable). | Input file directory |
| `--state-def <name>` | Select a specific `state def` in multi-machine SysML v2 files. | First `state def` |
| `--all-machines` | Compile all `state def` machines in a SysML v2 file into `-d/--out-dir` in one pass. | `false` |
| `--list-machines[=json]` | List all `state def` machines in a SysML v2 file (text or JSON) and exit. | Inactive |
| `--submachine-dir <dir>` | Search directory for external submachine files referenced via `SubmachineRef`. | Input file directory |

#### C++17 Backend Packaging (`--target cpp`)
| Flag | Description | Default |
| :--- | :--- | :--- |
| `--layout <single\|split>` | Header layout: `split` (`<stem>_ports.hpp` + `<stem>_fsm.hpp`) or `single` (`<stem>.hpp`). | `split` with `-d`, `single` with `-o`/`stdout` |
| `--runtime <bundled\|external>` | Runtime linkage: `bundled` (inline self-contained runtime) or `external` (`#include` external runtime header). | `bundled` |
| `--runtime-header <hdr>` | External runtime header path (implies `--runtime external`, e.g. `"fsm.hpp"` or `<fsm/fsm.hpp>`). | `"fsm.hpp"` |
| `--c-abi` | Also emit pure C99 zero-allocation ABI wrapper (`<stem>_c.h` + `<stem>_c.cpp`; requires `-d`). | `false` |
| `--manifest[=<file>]` | Emit machine-readable `<stem>.manifest.json` (`schemas/fsm_manifest.schema.json`). | `false` |
| `--no-thread-safe` | Disable generation of the `thread_safe_fsm` asynchronous wrapper. | `false` |
| `--freestanding` | Emit zero-STL freestanding C++17 header (`FSMC_FREESTANDING`, `-fno-exceptions -fno-rtti` safe). | `false` |
| `--no-stubs` | Do not emit default stub functors for actions and guards. | `false` |
| `--allow-diagram` | Allow code generation from visual diagram formats without a sidecar manifest. | `false` |
| `--export-runtime <dir>` | Export the standalone C++17 runtime header (`fsm.hpp`) to `<dir>` and exit. | None |

#### Optimization & Pass Pipeline
| Flag | Description | Default |
| :--- | :--- | :--- |
| `-O0`, `-O1`, `-O2` | Unified optimization level (`-O0` canonicalization + semantic check; `-O1` standard safety/simplification; `-O2` dead-code & data-path optimizations). | `-O1` |
| `--passes <p1,p2,...>` | Override middle-end with an explicit comma-separated pass list. | Level-driven pipeline |
| `--list-passes` | List all registered middle-end passes and exit. | Inactive |
| `--prune` | Enable unreachable state and dead transition pruning. | `false` (on at `-O2`) |
| `--no-simplify` | Disable algebraic boolean simplification on guard expressions. | `false` |
| `--inline` | Inline referenced submachines into a single composite FSM. | `false` |
| `--strict` | Enforce strict determinism checks. | `false` |
| `--races` | Perform static data-race analysis across parallel orthogonal regions. | `false` |
| `--pipe-through <cmd>` | Stream canonical JSON IR through an external Unix filter and re-read stdout. | None |
| `--load-pass-plugin <path>` | Load a custom C++ pass plugin shared library (`.so`). | None |

#### Primary Modes (Mutually Exclusive)
| Flag | Description | Default |
| :--- | :--- | :--- |
| *(default)* | Code generation for `--target cpp\|c99`. | Active |
| `--check` | Fast static/semantic analysis and backend compatibility check without writing files or running exponential model checking. | `false` |
| `-V, --verify` | Full formal verification (deadlock, reachability, LTL/CTL via built-in `ModelChecker` or `nuXmv`). | `false` |
| `--engine <auto\|internal\|nuxmv>` | Verification engine selector for `--verify`. | `auto` |
| `--ltl "<formula>"` | Inject an ad-hoc Linear Temporal Logic property (implies `--verify`). | `""` |
| `--ctl "<formula>"` | Inject an ad-hoc Computation Tree Logic property (implies `--verify`). | `""` |
| `--cex-gtest <file>` | Export formal verification counterexample trace to a compilable GoogleTest C++ file. | None |
| `--simulate` | Simulate event trace directly on `FsmIr` (reads `--trace` or `stdin`). | `false` |
| `--trace <file>` | Event trace input file consumed by `--simulate`. | `stdin` |
| `--trace-out <file>` | Export structured JSON simulation trace report from `--simulate`. | None |
| `-e, --emit <fmt>` | Transpile/export model to: `ir`, `sysml2`, `scxml`, `xstate`, `smv`, `stateflow`, `cameo`, `plantuml`, `mermaid`, `dot`. | None |

#### Auxiliary Reports & Diagnostics
| Flag | Description | Default |
| :--- | :--- | :--- |
| `--req-audit` | Print Requirement Traceability Matrix summary before code generation. | `false` |
| `--rtm[=<file>]` | Export Requirement Traceability Matrix report (`--rtm-format <json\|md>`). | Inactive |
| `--harness <file>` | Synthesize GoogleTest MC/DC condition-coverage test harness. | None |
| `--emit-sidecar <file>` | Emit companion sidecar manifest (`.fsm.yaml` or `.fsm.json`). | None |
| `--diagnostics <text\|json\|github>` | Diagnostic output renderer format. | `text` |
| `-Werror` | Treat all warnings as fatal errors. | `false` |
| `-w` | Suppress all warnings. | `false` |
| `-Wno-<code>` | Suppress warnings matching diagnostic code `<code>` (repeatable, e.g. `-Wno-W0202`). | None |
| `--verbose` | Print generation summaries to `stderr` (silent on disk output by default). | `false` |
| `-h, --help` / `-v, --version` | Show help or version information and exit. | - |

---

## 2. `fsm-opt` IR Optimizer & Linter

`fsm-opt` shares the exact same input, optimization (`-O0/-O1/-O2`), emit (`-e/--emit <fmt>`), and diagnostic flags as `fsmc`.

### Synopsis
```text
fsm-opt [OPTIONS] <model_file>
fsm-opt -i <model_file> -O2 -e ir -o model.ir.json
fsm-opt -i <model_file> --passes=guard-simplification,dead-state-pruning -e smv
```

### `fsm-opt`-Specific Options
| Flag | Description | Default |
| :--- | :--- | :--- |
| `-e, --emit <fmt>` | Output format: `ir` (default), `sysml2`, `scxml`, `xstate`, `smv`, `stateflow`, `cameo`, `plantuml`, `mermaid`, `dot`. | `ir` |
| `-p, --passes <p1,p2,...>` | Execute an explicit comma-separated middle-end pass list. | `-O0/-O1/-O2` pipeline |
| `--list-passes` | List all registered middle-end passes and exit. | - |
| `--dump-pipeline` | Print scheduled pass pipeline DAG, prerequisites, and invalidations. | `false` |
| `--verify-ir` | Verify `FsmGraphOps::is_well_formed(ir)` after every pass. | `false` |
| `--prune` | Enable dead state and dead transition pruning. | `false` (on at `-O2`) |
| `--print-before-all` / `--print-after-all` | Dump IR JSON before / after running passes. | `false` |
| `--metrics` | Display formal graph complexity, states, and transition metrics. | `false` |
| `--profile` | Print `PassManager` execution timings per pass. | `false` |
| `-V, --verify` | Run verification passes and exit without emitting IR. | `false` |

---

## 3. Middle-End Optimization Passes Catalogue

The `fsmc` middle-end provides **34 registered passes** (executable via `--passes=...` in `fsmc` or `fsm-opt`):

1. **`canonicalize`**: Normalizes state hierarchy, fully qualified names (`FQN`), and deterministic ordering.
2. **`guard-simplification`**: Bottom-up boolean algebra reduction (`not(not A) => A`, `A and true => A`).
3. **`determinism`**: Enforces deterministic event dispatch ordering and validates transition priorities.
4. **`race-check`**: Static concurrency data-race analysis on shared variables across orthogonal regions.
5. **`inline-submachines`**: Splicing and inlining of modular `SubmachineRef` statecharts.
6. **`dead-state-pruning`**: Elimination of unreachable states and dead transitions.
7. **`choice-completeness`**: Verifies choice pseudostate branch exhaustiveness.
8. **`choice-inlining`**: Collapses choice and junction pseudostates into direct composite transitions.
9. **`timed-deadlock`**: Detects zero-duration timeouts and racing timer invariant conflicts.
10. **`efsm-data-path`**: Abstract interpretation over numerical intervals with Widening ($\nabla$).
11. **`safety-verifier`**: Graph reachability, deadlock traps, and livelock validation.
12. **`model-checking`**: Symbolic verification of temporal LTL and CTL formulas.
13. **`orthogonal-product`**: Cartesian product flattening of parallel orthogonal regions ($S_A \times S_B$).
14. **`wcet-analysis`**: Static micro-step cascade bounds and Zeno-cycle detection.
15. **`constant-folding`**: Register constant propagation and tautology/contradiction pruning.
16. **`state-minimization`**: Hopcroft/Moore bisimilar state minimization.
17. **`guard-satisfiability`**: Domain-based guard unsatisfiability and overlap analysis.
18. **`fork-join-lowering`**: Lowers fork splits and join rendezvous barriers.
19. **`history-lowering`**: Lowers shallow and deep history into shadow state registers.
20. **`deferred-event-lowering`**: Lowers deferred events into bounded FIFO buffers.
21. **`boundary-action-fusion`**: Flattens LCA boundary cascades into linear action sequences.
22. **`dead-action-elimination`**: Dead store elimination across datapath variables.
23. **`register-liveness`**: Liveness analysis and register interference graph construction.
24. **`transition-fusion`**: Fuses deterministic zero-time microsteps into macro-transitions.
25. **`common-action-factoring`**: Factors identical actions across convergent/divergent edges.
26. **`livelock-analysis`**: Detects non-progressive internal cycles.
27. **`priority-conflict-check`**: Verifies hierarchical preemption determinism.
28. **`timed-invariants-verifier`**: Verifies clock invariants against outgoing transition deadlines.
29. **`event-queue-bound`**: Computes static upper bound on event queue depth.
30. **`pipe-through`**: Filters canonical IR JSON through an external Unix command.
31. **`sampled-change-trigger`**: Lowers `when (pred)` change triggers into edge-triggered guards with shadow registers.
32. **`connective-junction-chaining`**: Collapses multi-hop connective junction chains.
33. **`semantic-validation`**: Validates variable/port targets, read-only `in` ports, guard purity, and payload references.
34. **`verify-ir-integrity`**: Verifies structural `FsmIr` invariants.
