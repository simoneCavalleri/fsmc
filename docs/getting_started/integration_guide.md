# Integration & Build System Guide

This guide details how to integrate **`fsmc`** and its generated C++17+ and Pure-C99 state machines into CMake builds, package managers, standalone firmware toolchains, and CI/CD quality gates. For the planned Rust target, see the [Multi-Target Roadmap](../runtime_api/multi_target_roadmap.md).

---

## 1. Modern CMake Integration

`fsmc` provides target-based CMake packages exporting granular interface libraries and code generation macros.

### Available Targets

| CMake Target | Alias | Description |
| :--- | :--- | :--- |
| `fsmc_runtime` | `fsmc::runtime`, `fsmc::fsmc_runtime` | Embedded zero-allocation header-only runtime (`fsm`, `spsc_fsm`, `thread_safe_fsm`, `static_ring_buffer`). |
| `fsmc_core` | `fsmc::core`, `fsmc::ir` | Strongly-typed AST, semantic graph model, diagnostics, and JSON serializer. |
| `fsmc_middleend`| `fsmc::middleend` | `PassManager`, hierarchy canonicalizer, safety verifiers. |
| `fsmc_frontend` | `fsmc::frontend` | 9 Ingestion parsers (SysML v2, Stateflow, Cameo XMI, SCXML, nuXmv SMV, XState JSON, PlantUML, Mermaid, DOT). |
| `fsmc_backend`  | `fsmc::backend` | C++17+ and Pure-C99 generators and graphical/formal emitters. |
| `fsmc_compiler` | `fsmc::compiler` | Full compiler pipeline aggregating all modular libraries. |

### Basic CMake Application Setup

```cmake
cmake_minimum_required(VERSION 3.16)
project(MyApplication LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 1. Locate installed fsmc package
find_package(fsmc CONFIG REQUIRED)

# 2. Define application target and link runtime
add_executable(my_app src/main.cpp)
target_link_libraries(my_app PRIVATE fsmc::runtime)

# 3. Automatically generate code during build (one call per model; file names come from the model name)
fsmc_target_sources(my_app
    DIAGRAMS models/spacecraft.sysml
    NAME SpacecraftFSM
    NAMESPACE avionics
    LAYOUT split          # spacecraft_ports.hpp + spacecraft_fsm.hpp
    NO_STUBS
)

# Informal diagrams need an explicit opt-in (and their own NAME, since each call defines one class)
fsmc_target_sources(my_app
    DIAGRAMS models/mission.puml
    NAME MissionFSM
    NAMESPACE avionics
    ALLOW_DIAGRAM
)

# Native Pure-C99 target for a C-only firmware (no C++ runtime linked)
add_executable(mcu_fw src/main.c)
set_target_properties(mcu_fw PROPERTIES C_STANDARD 99 LINKER_LANGUAGE C)
fsmc_target_sources(mcu_fw DIAGRAMS models/spacecraft.sysml TARGET c99 MANIFEST)
```

---

## 2. FetchContent Integration (Zero-Install C++ Setup)

To consume `fsmc` directly from Git without system-wide pre-installation:

```cmake
include(FetchContent)
FetchContent_Declare(
    fsmc
    GIT_REPOSITORY https://github.com/simoneCavalleri/fsmc.git
    GIT_TAG main
)

# Disable test and benchmark targets for downstream consumers
set(FSMC_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(FSMC_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FSMC_ENABLE_BENCHMARKS OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(fsmc)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE fsmc::fsmc_runtime)

fsmc_target_sources(my_app
    DIAGRAMS models/connection.mmd
    ALLOW_DIAGRAM
    LAYOUT single
)
```

---

## 3. `fsmc_target_sources` Macro Overview

| Parameter | Default / Notes |
| :--- | :--- |
| `DIAGRAMS` (**Required**) | One or more `.sysml`, `.slx`, `.sfx`, `.xmi`, `.scxml`, `.smv`, `.json`, `.puml`, `.mmd`, or `.dot` files. |
| `OUTPUT_DIR` | Defaults to `${CMAKE_CURRENT_BINARY_DIR}/generated_${TARGET_NAME}`. |
| `TARGET` | `cpp` (default) or `c99` (native ISO C99 `<stem>.h` + `<stem>.c`). |
| `LAYOUT` / `RUNTIME` | `split` or `single` header; `bundled` or `external` runtime (`RUNTIME_HEADER` defaults to `"fsm.hpp"`). |
| `C_ABI` / `MANIFEST` | Extra C99 FFI bridge (`<stem>_c.h` + `<stem>_c.cpp`) and `<stem>.manifest.json`. |
| `ALLOW_DIAGRAM` | Required for `.puml`, `.mmd` and `.dot` inputs. |

For the full signature and every parameter (`NAME`, `NAMESPACE`, `OUTPUT_STEM`, `STATE_DEF`, `IMPORT_DIRS`, `NO_THREAD_SAFE`, `NO_STUBS`, `FORMAT`), see the **[CMake Integration Reference](../reference/cmake_integration.md)**.

---

## 4. C/C++ Package Managers

=== "Conan 2.0"
    After exporting `fsmc` to your local Conan cache (`conan create . --version 0.16.0`), reference it in `conanfile.txt`:
    ```ini
    [requires]
    fsmc/0.16.0

    [generators]
    CMakeDeps
    CMakeToolchain
    ```

=== "vcpkg"
    Declare `fsmc` in your project's `vcpkg.json`:
    ```json
    {
      "name": "my-project",
      "version-string": "1.0.0",
      "dependencies": [
        "fsmc"
      ]
    }
    ```

---

## 5. Standalone Drop-in & Custom Makefiles (Bare-Metal / Zero Deps)

When building firmware with GNU Make or custom embedded toolchains where integrating CMake is not desirable, invoke `fsmc` in a pre-build rule. `-o` writes one self-contained header and `--depfile` lets Make track imported models:

```makefile
MODEL   = models/uav_mission.sysml
GEN_DIR = src/generated
GEN_HDR = $(GEN_DIR)/uav_mission_fsm.hpp

$(GEN_HDR): $(MODEL)
	@mkdir -p $(GEN_DIR)
	fsmc -i $< -o $(GEN_HDR) --target cpp --depfile $(GEN_DIR)/uav_mission.d

-include $(GEN_DIR)/uav_mission.d

# Pure-C99 variant (multi-file output requires -d):
#   fsmc -i $< --target c99 -d $(GEN_DIR) --stem uav_mission   -> uav_mission.h + uav_mission.c
```

Drop the generated single-header artifact directly into your firmware sources—it requires no external libraries, dynamic linkers, or third-party dependencies.

---

## 6. CI/CD Quality Gate: Formal Verification in CI

Prevent broken models or unreachable states from reaching your main branch. Use the fast `fsmc --check` on every push and the exhaustive `fsmc --verify` as the gate:

=== "GitHub Actions (`.github/workflows/verify.yml`)"
    ```yaml
    name: Model Formal Verification Quality Gate

    on: [push, pull_request]

    jobs:
      verify-models:
        runs-on: ubuntu-latest
        steps:
          - uses: actions/checkout@v4

          - name: Verify All Statechart Models
            run: |
              fsmc -i models/spacecraft.sysml --check
              fsmc -i models/spacecraft.sysml --check -t c99
              fsmc -i models/spacecraft.sysml --verify -Werror
              fsmc -i models/protocol.scxml --verify --ltl "G (Request -> F Response)"
    ```

=== "GitLab CI (`.gitlab-ci.yml`)"
    ```yaml
    stages:
      - verify
      - build

    verify-models:
      stage: verify
      image: ubuntu:22.04
      script:
        - for m in models/*.sysml; do fsmc -i "$m" --verify; done
      rules:
        - if: $CI_PIPELINE_SOURCE == "merge_request_event"
    ```
