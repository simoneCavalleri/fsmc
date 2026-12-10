# Developer & Contributor Guide

Welcome to the **`fsmc` Developer & Contributor Guide**. This guide details how to develop, test, and contribute to `fsmc`, including the architectural invariants, codebase organization, and step-by-step recipes for adding new frontend parsers, middle-end analysis passes, backend code emitters, and runtime enhancements.

---

## 1. Architectural Foundations

1. **Zero-Heap, Zero-Exception Embedded Runtime:**
   The C++ runtime library ([`include/fsm/backend/cpp/runtime/`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/backend/cpp/runtime/)) and emitted standalone state machines operate with **0 bytes dynamic heap allocation** (`malloc`/`new`), no virtual tables, and no C++ exceptions. Stack storage for advanced features (UML History, deferred event queues) is strictly bounded at compile-time.
2. **MBSE 4-Domain Segregated Datapath:**
   State machines do not rely on monolithic context objects. Transitions interact through 4 strictly segregated memory domains:
    - **`InPorts`**: Read-only input snapshot with formal contract ranges.
    - **`OutPorts`**: Single-assignment actuator command buffer.
    - **`Registers`**: Internal persistent memory with $z^{-1}$ delay semantics.
    - **`Services`**: External hardware drivers, OS abstractions, and logging interfaces.
3. **Lossless Canonical Intermediate Representation (`FsmIr`):**
   Every frontend model (SysML v2, Cameo XMI, SCXML, JSON, PlantUML, Mermaid, DOT, SMV) is parsed into the unified, strongly-typed `FsmIr` AST before verification, optimization, or code emission.
4. **Compile-Time Static Verification:**
   Before target code generation, the middle-end pipeline runs abstract interpretation (interval lattice analysis), SMT invariants verification, and temporal model checking.

---

## 2. Repository Structure

```
fsmc/
├── include/fsm/
│   ├── ir/                  # Unified AST (FsmIr, StateNode, TransitionEdge, PortDefinition)
│   ├── diagnostic/          # DiagnosticEngine with ANSI colors, SourceSpan, and carets
│   ├── frontend/            # Parser interfaces & implementations
│   │   ├── common/          # IParser, ParserFactory, XState JSON parser
│   │   ├── formal/          # Formal model parsers (SysML v2, Stateflow, Cameo XMI, SCXML, SMV)
│   │   ├── diagram/         # Visual diagram parsers (PlantUML, Mermaid, DOT)
│   │   └── directive/       # Annotation, guard, and LTL/INVAR parsers
│   ├── middleend/           # PassManager, transformation passes, and model checkers
│   │   ├── passes/          # Optimization & dead-state elimination passes
│   │   └── analysis/        # Interval arithmetic & GuardSatisfiabilityPass
│   └── backend/             # Code generators and serializers
│       ├── cpp/             # C++17/20/23 target generator, C99 ABI bridge & standalone bundles
│       │   └── runtime/     # Canonical C++17+ zero-heap runtime engine
│       ├── c99/             # Native bare-metal ISO C99 generator (--target c99)
│       ├── diagram/         # Per-format diagram serializers
│       ├── formal/          # Per-format formal model serializers
│       └── rtm/             # Requirement Traceability Matrix exporter
├── tools/
│   ├── fsmc/                # Primary compiler driver CLI
│   └── fsm-opt/             # Standalone formal IR optimizer & linter CLI
├── tests/                   # Modular GoogleTest suites (92 test files / 105 CTest targets)
├── scripts/                 # Maintenance tools (generate_standalone_runtime.py, verify_docs.py)
└── docs/                    # MkDocs documentation source
```

---

## 3. Developer Recipes

### Recipe A: Implementing a New Frontend Parser

To add support for a new modeling format (e.g. `SimulinkStateflowParser` or `AutosarArxmlParser`):

#### 1. Inherit from `IParser`
Create your parser class under `include/fsm/frontend/formal/` (for formal models) or `include/fsm/frontend/diagram/` (for visual notations):

```cpp
#pragma once

#include <string_view>
#include <string>
#include "fsm/frontend/common/parser_interface.hpp"

namespace fsm::frontend {

class CustomModelParser : public IParser {
public:
    [[nodiscard]] std::string_view format_name() const noexcept override {
        return "custom_format";
    }

    [[nodiscard]] FrontendKind kind() const noexcept override {
        return FrontendKind::Formal;
    }

    bool parse(std::string_view source_code, fsm::ir::FsmIr& out_model,
               fsm::diagnostic::DiagnosticEngine& diag) override {
        (void)source_code;
        (void)diag;
        out_model.name = "ParsedStateMachine";

        // Step 1: Add states and transitions via FsmIr helpers
        // out_model.add_state("Idle");
        // out_model.add_state("Active");
        // out_model.transitions.emplace_back("Idle", "Active", "EvStart");

        // Step 2: Add port contracts if present
        // out_model.ports.emplace_back("sensor_val", fsm::ir::PrimitiveTypeKind::Float32,
        //                              fsm::ir::PortDirection::In);

        // Step 3: Always normalize hierarchy before returning
        out_model.normalize_hierarchy();
        return true;
    }
};

} // namespace fsm::frontend
```

#### 2. Register in `ParserFactory`
Register your new parser in [`include/fsm/frontend/common/parser_factory.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/frontend/common/parser_factory.hpp).

#### 3. Add Unit Tests
Add test cases in `tests/frontend/` using the Arrange-Act-Assert (AAA) pattern to verify state hierarchy, event triggers, and error reporting.

---

### Recipe B: Writing a Middle-End Analysis or Optimization Pass

Middle-end passes operate on the canonical `FsmIr` AST and emit structured warnings or errors via `DiagnosticEngine`.

#### 1. Inherit from `IPass`
Create your pass in `include/fsm/middleend/passes/` or `include/fsm/middleend/analysis/`:

```cpp
#pragma once

#include "fsm/middleend/pass_manager.hpp"
#include "fsm/diagnostic/diagnostic_engine.hpp"

namespace fsm::middleend {

class RedundantTransitionPass : public IPass {
public:
    [[nodiscard]] std::string name() const override {
        return "redundant-transition";
    }

    [[nodiscard]] std::string description() const override {
        return "Detects unguarded spontaneous self-transitions";
    }

    bool run(fsm::ir::FsmIr& model, fsm::diagnostic::DiagnosticEngine& diag) override {
        for (const auto& trans : model.transitions) {
            if (trans.source == trans.target && !trans.guard.has_value() && trans.event.empty()) {
                diag.report(fsm::diagnostic::Diagnostic::warning(
                    "W0401",
                    "Spontaneous unguarded self-transition on state '" + trans.source + "' causes infinite livelocks."
                ));
            }
        }
        return true;
    }
};

} // namespace fsm::middleend
```

#### 2. Register in `PassManager`
Register the pass in [`include/fsm/middleend/pass_manager.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/middleend/pass_manager.hpp) within the default or optimizing pipeline.

---

### Recipe C: Writing a Backend Serializer

To emit a new textual diagram or formal MBSE format:

#### 1. Implement a Format Serializer
Create your serializer in `include/fsm/backend/diagram/` or `include/fsm/backend/formal/`:

```cpp
#pragma once

#include <sstream>
#include <string>
#include "fsm/ir/fsm_ir.hpp"

namespace fsm::backend::diagram {

class CustomGraphSerializer {
public:
    static std::string serialize(const fsm::ir::FsmIr& model) {
        std::ostringstream ss;
        ss << "# State Machine: " << model.name << "\n";
        for (const auto& t : model.transitions) {
            ss << t.source << " -> " << t.target << " [" << t.event << "]\n";
        }
        return ss.str();
    }
};

} // namespace fsm::backend::diagram
```

#### 2. Register in `EmitterFactory`
Dispatch the new serializer in `EmitterFactory::emit_diagram` in [`src/backend/emitter_factory.cpp`](https://github.com/simoneCavalleri/fsmc/blob/main/src/backend/emitter_factory.cpp) and register its format identifier in `EmitterFactory::supported_formats()`.

---

### Recipe D: Modifying the Zero-Heap C++ Runtime

When enhancing the C++ runtime engine:

1. **Edit Canonical Headers**: Make changes inside [`include/fsm/backend/cpp/runtime/`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/backend/cpp/runtime/). Keep concerns separated in `detail/` (`history_manager.hpp`, `deferred_manager.hpp`, `transition_executor.hpp`, `reentrancy_tracker.hpp`, `notification_dispatcher.hpp`).
2. **Synchronize Standalone Bundles**: Run the standalone generation script to update the single-header distribution files:
   ```bash
   python3 scripts/generate_standalone_runtime.py
   python3 scripts/generate_standalone_runtime.py --check
   ```
3. **Ensure Zero Heap Allocations**: Verify that all containers use fixed-capacity static storage (`fsm::static_vector`, `static_ring_buffer`) and that zero `malloc`/`new` calls or dynamic allocations are introduced.

---

## 4. Testing & Verification Guidelines

### Unit Testing Standards (GoogleTest)

All unit tests follow strict conventions:

- **AAA Pattern**: Explicit `Arrange`, `Act`, and `Assert` phases.
- **Doxygen Documentation**: Every test file and test case includes `@file`, `@brief Test Intent`, and `Scenario:` blocks.
- **Clean Assertions**: No fix annotations (`// FIX`), scratch comments, or unhandled warnings.

```cpp
/**
 * @brief Test Intent: Verify parser extracts guarded transitions with range contracts.
 *
 * Scenario:
 * - Ingest model string with input port contract [0, 100].
 * - Verify FsmIr AST structure and port contract values.
 */
TEST(CustomParserTest, IngestGuardedTransition) {
    // Arrange
    const std::string source = "state Idle -> Active on EvStart if in.temp > 50;";
    fsm::ir::FsmIr model;
    fsm::diagnostic::DiagnosticEngine diag;
    CustomParser parser;

    // Act
    bool ok = parser.parse(source, model, diag);

    // Assert
    ASSERT_TRUE(ok) << diag.render_to_string();
    EXPECT_EQ(model.transitions.size(), 1u);
}
```

### Full Validation Suite

Before opening a pull request, run the complete verification pipeline:

```bash
# 1. Verify standalone runtime & test catalog synchronization
python3 scripts/generate_standalone_runtime.py --check
python3 scripts/generate_test_catalog.py --check

# 2. Build and run all 105 CTest targets (or use presets: gcc-release, clang-release, asan-ubsan)
cmake --preset gcc-release
cmake --build --preset gcc-release -j$(nproc)
ctest --preset gcc-release --output-on-failure

# 3. Verify JSON schemas, diagram renderings, and documentation gate
python3 scripts/verify_schemas.py
python3 scripts/verify_diagram_renderings.py
python3 scripts/verify_docs.py

# 4. (Optional) Build the MkDocs site locally
pip install -r docs/requirements.txt
mkdocs build
```

---

## 5. Coding Standards & Conventions

| Rule | Convention | Example |
| :--- | :--- | :--- |
| **Types & Classes** | `PascalCase` | `Sysml2Parser`, `TransitionEdge`, `HistoryManager` |
| **Methods & Functions** | `snake_case` | `dispatch()`, `step()`, `normalize_hierarchy()` |
| **Member Variables** | `snake_case_` (trailing underscore) | `registers_`, `current_state_` |
| **Public Struct Fields** | `snake_case` | `source`, `target`, `min_value` |
| **Constants & Enums** | `snake_case` / `kCamelCase` | `dispatch_status::success`, `channel_index_event` |
| **Compiler Warnings** | Zero Warnings (`-Wall -Wextra -Wpedantic -Werror`) | Must compile cleanly across GCC, Clang, and MSVC |
