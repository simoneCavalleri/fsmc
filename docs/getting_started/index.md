# Getting Started with `fsmc`

`fsmc` turns a state machine model into verified, zero-heap code. This page is the **guided path** from an empty folder to a state machine running in your firmware. Follow the four steps below, or jump straight to the [Quickstart Tutorial](quickstart.md) for a complete runnable project.

```mermaid
flowchart LR
    M["1. Model<br/>SysML v2 / Stateflow / SCXML / diagram"] --> V["2. Validate & Verify<br/>--check · -V · --simulate · fsm-opt"]
    V --> G["3. Generate<br/>C++17 · C ABI · Pure-C99"]
    G --> C["4. Integrate<br/>fsmc_target_sources (CMake)"]
```

---

## Step 1: Model Your State Machine

Pick the notation your team already uses. `fsmc` ingests all of them into the same canonical IR:

| If you have... | Use | Notes |
| :--- | :--- | :--- |
| A textual spec, or you start from scratch | **OMG SysML v2** (`.sysml`) | Best choice: typed ports, constraints, requirements, multi-file `import`. See [SysML v2](../formal_languages/sysml_v2.md). |
| A Simulink model | **Stateflow** (`.sfx` / `.slx`) | See [Stateflow](../formal_languages/stateflow.md). |
| A W3C or MagicDraw / Cameo model | **SCXML** / **Cameo XMI** | See [SCXML](../formal_languages/scxml.md) and [Cameo](../formal_languages/cameo_magicdraw.md). |
| A whiteboard sketch | **PlantUML / Mermaid / DOT** + optional **sidecar** | Code generation from diagrams needs `--allow-diagram` or a typed `--sidecar`. See [Diagrams](../formal_languages/diagrams.md). |

Not sure which one? Read [Format Selection & Overview](../formal_languages/index.md).

---

## Step 2: Validate & Verify

Use the cheapest check that answers your question:

| Command | What it does | When to use it |
| :--- | :--- | :--- |
| `fsmc -i model.sysml --check` | Fast static + semantic validation and **target lowering check** (`-t cpp` default, or `-t c99`). Writes no files. | Every save, pre-commit hooks, CI (fast gate). |
| `fsmc -i model.sysml -V` | Full verification: deadlocks, reachability, interval analysis, LTL/CTL (`--ltl`, `--ctl`, `@fsm:property`). | CI gates, releases, certification evidence. |
| `fsmc -i model.sysml --simulate --trace events.json` | Replays an event trace on the IR before any code exists. | Debugging a model and checking expected behavior. |
| `fsm-opt -i model.sysml -O2 --metrics` | Inspect or optimize the IR (`-e ir`, `--passes`, `--dump-pipeline`, `--verify-ir`). | Understanding what the compiler does to your model. |

```bash
fsmc -i model.sysml --check          # milliseconds, no output files
fsmc -i model.sysml -V -Werror       # exhaustive proof, warnings are errors
```

Deeper guides: [Verification & Safety](../verification_and_safety/index.md).

---

## Step 3: Choose Your Target Backend & Layout

First choose the **backend**, then where the output goes. The rule of thumb: `-o <file>` writes **one file**, `-d <dir>` writes **a set of files** (optionally named with `--stem`).

| Goal | Command | Output |
| :--- | :--- | :--- |
| One self-contained C++17 header (quick start) | `fsmc -i m.sysml -o m_fsm.hpp` | `m_fsm.hpp` (runtime bundled) |
| Split headers: HAL drivers only include the ports header | `fsmc -i m.sysml -d gen --layout split` | `gen/m_ports.hpp` + `gen/m_fsm.hpp` |
| Shared runtime across many machines | `fsmc -i m.sysml -o m_fsm.hpp --runtime external` (+ `--export-runtime <dir>`) | header including `fsm.hpp` |
| C callers (C/Rust/Python) over the C++17 engine | `fsmc -i m.sysml -d gen --c-abi` | adds `gen/m_c.h` + `gen/m_c.cpp` |
| **Bare-metal MCU with a C-only toolchain** | `fsmc -i m.sysml --target c99 -d gen --stem m` | `gen/m.h` + `gen/m.c`, zero C++ runtime |
| Every `state def` of a SysML package | `fsmc -i pkg.sysml -I . --target c99 -d gen --all-machines` | one set of files per machine |

!!! note "File names in directory mode"
    Without `--stem`, `fsmc -d` names the files after the **machine** (the SysML `state def` / model name, e.g. `uav_mission_statechart_fsm.hpp`), not after the input file. Pass `--stem <name>` for predictable names; `fsmc_target_sources` always does this for you, using the model file name.

Add `--manifest` for a machine-readable contract with SHA-256 attestation, and `--depfile <file>` for Make/Ninja dependency tracking.

The generated C++ targets **C++17 or newer** (it compiles under C++17/20/23; C++20 concepts are used automatically when available). To decide between backends read the [Runtime Overview](../runtime_api/index.md) and the [Native Pure-C99 Backend](../runtime_api/c99_backend.md).

---

## Step 4: Integrate Into CMake

`fsmc_target_sources` runs `fsmc` at build time and wires generated files, include directories and dependency tracking into your target. On Ninja and Unix Makefiles it passes `--depfile` automatically, so editing an imported model regenerates the code.

=== "C++17"
    ```cmake
    add_executable(my_app src/main.cpp)
    target_link_libraries(my_app PRIVATE fsmc::fsmc_runtime)
    fsmc_target_sources(my_app DIAGRAMS models/uav_mission.sysml NAMESPACE avionics LAYOUT split)
    ```

=== "Pure-C99"
    ```cmake
    project(mcu_fw LANGUAGES C)
    add_executable(mcu_fw src/main.c)
    set_target_properties(mcu_fw PROPERTIES C_STANDARD 99 LINKER_LANGUAGE C)
    fsmc_target_sources(mcu_fw DIAGRAMS models/uav_mission.sysml TARGET c99 MANIFEST)
    ```

Full option list: [CMake Integration Reference](../reference/cmake_integration.md). Package managers, Makefiles and CI recipes: [Build System Integration](integration_guide.md).

---

## Navigation & Contents

| Guide | Description | Target Audience |
| :--- | :--- | :--- |
| **[Installation & Setup](installation.md)** | System requirements, CMake `FetchContent`, Conan 2.0, vcpkg, and building from source. | All Users |
| **[Quickstart Tutorial](quickstart.md)** | Model, verify, generate and run a UAV state machine in C++17 **or** Pure-C99. | New Users |
| **[Step-by-Step Tutorials](../tutorials/index.md)** | Nine progressive tutorials from a first statechart to bare-metal C99 systems. | New Users |
| **[Developer Cheat Sheet](quick_reference.md)** | One-page CLI recipes plus the C++17 and Pure-C99 API cheat sheets. | Developers |
| **[CLI Reference (`fsmc` & `fsm-opt`)](cli_usage.md)** | Complete command-line flag manual. | Developers / CI |
| **[Build System Integration](integration_guide.md)** | CMake, Makefile, package managers and CI verification gates. | Build Engineers |
| **[CMake Integration Reference](../reference/cmake_integration.md)** | Every `fsmc_target_sources` option and imported target. | Build Engineers |
| **[Native Pure-C99 Backend](../runtime_api/c99_backend.md)** | Generated C API, lowering, snapshots and outbox for MCUs. | Embedded Engineers |
