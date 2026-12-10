# CMake Integration Reference

`fsmc` provides CMake functions and imported targets that make integrating formal state machine compilation into CMake builds straightforward and maintainable. The helper lives in `cmake/FsmcTools.cmake` and is loaded automatically by `find_package(fsmc)` and `FetchContent`.

---

## 1. Importing `fsmc` into CMake

When `fsmc` is imported via `FetchContent` or `find_package(fsmc CONFIG REQUIRED)`, it defines:

- **`fsmc_runtime`** (aliases `fsmc::runtime`, `fsmc::fsmc_runtime`): An `INTERFACE` library with the runtime header search paths and the `cxx_std_17` compile feature. The runtime is a single C++17+ header-only library; it compiles under C++17, C++20 and C++23, and C++20 concepts / `std::span` overloads switch on automatically when your target uses `-std=c++20` or newer. **Pure-C99 targets do not link it.**
- **`fsmc::fsmc`**: The host executable target for the compiler driver.
- **`fsmc::fsm-opt`**: The host executable target for the formal IR optimizer.

---

## 2. The `fsmc_target_sources` Function

`fsmc_target_sources` hooks into your target's build graph, creating custom commands that run `fsmc` on the input models before your sources are compiled, and adds the generated files and include directory to the target.

### Signature
```cmake
fsmc_target_sources(<TargetName>
    DIAGRAMS <model1> [<model2>...]
    [TARGET <cpp|c99>]
    [LAYOUT <single|split>]
    [RUNTIME <bundled|external>]
    [RUNTIME_HEADER <hdr>]
    [NAME <ClassName>] [NAMESPACE <ns>]
    [OUTPUT_DIR <dir>] [OUTPUT_STEM <stem>]
    [FORMAT <fmt>] [STATE_DEF <name>] [IMPORT_DIRS <dir>...]
    [C_ABI] [MANIFEST]
    [NO_THREAD_SAFE] [FREESTANDING] [NO_STUBS]
    [ALLOW_DIAGRAM]
)
```

### Argument Reference
| Parameter | Type | Description |
| :--- | :--- | :--- |
| `<TargetName>` | Target | The CMake target (executable or library) receiving the generated files. |
| `DIAGRAMS` | Files | **Required.** Input models (`.ir.json`, `.sysml`, `.slx`, `.sfx`, `.xmi`, `.scxml`, `.smv`, `.json`, `.puml`, `.mmd`, `.dot`). Each file produces its own set of outputs. |
| `TARGET` | `cpp` / `c99` | Backend. `cpp` (default): C++17+ headers. `c99`: native ISO C99 `<stem>.h` + `<stem>.c`, no C++ runtime. |
| `LAYOUT` | `single` / `split` | C++ only. `split` (default): `<stem>_ports.hpp` + `<stem>_fsm.hpp`. `single`: one self-contained header (`<stem>_fsm.hpp`, or `<stem>.hpp` when combined with `C_ABI`). |
| `RUNTIME` | `bundled` / `external` | C++ only. `bundled` (default): runtime embedded in the header. `external`: include a shared runtime header (see `fsmc --export-runtime`). |
| `RUNTIME_HEADER` | String | Runtime header included in `external` mode (e.g. `"fsm.hpp"`, `"<fsm/fsm.hpp>"`). Implies `RUNTIME external`. |
| `NAME` | String | **C++ class name only** (e.g. `UavMissionFSM`). It does **not** change output file names. |
| `NAMESPACE` | String | C++ namespace enclosing the generated types. |
| `OUTPUT_DIR` | Path | Output directory. Default: `${CMAKE_CURRENT_BINARY_DIR}/generated_${TARGET_NAME}`. |
| `OUTPUT_STEM` | String | Output file stem. Default: the model file name without extension. Required when compiling several `STATE_DEF` machines from one `.sysml` file. |
| `FORMAT` | String | Override the input parser (`ir-json`, `sysml2`, `plantuml`, `mermaid`, ...). |
| `STATE_DEF` | String | Select one SysML v2 `state def` (`--state-def`) from a multi-machine file. |
| `IMPORT_DIRS` | Paths | Search directories forwarded as `-I <dir>` for multi-file SysML v2 `import <Pkg>::*;`. |
| `C_ABI` | Flag | C++ only. Also emit the C99 FFI bridge (`<stem>_c.h` + `<stem>_c.cpp`); the `.cpp` is added to the target. |
| `MANIFEST` | Flag | Also emit `<stem>.manifest.json` (`schemas/fsm_manifest.schema.json`). |
| `NO_THREAD_SAFE` | Flag | C++ only. Omit the `thread_safe_fsm` wrapper. |
| `FREESTANDING` | Flag | C++ only. Zero-STL header (`-fno-exceptions -fno-rtti` compatible). |
| `NO_STUBS` | Flag | C++ only. Do not generate default stubs for custom actions and guards. |
| `ALLOW_DIAGRAM` | Flag | Permit code generation from informal diagram inputs (`.puml`, `.mmd`, `.dot`); without it `fsmc` rejects them. |

### Generated Files

| Configuration | Files added to the target |
| :--- | :--- |
| `TARGET cpp` (default, split) | `<stem>_ports.hpp`, `<stem>_fsm.hpp` |
| `TARGET cpp LAYOUT single` | `<stem>_fsm.hpp` |
| `TARGET cpp ... C_ABI` | the above plus `<stem>_c.h`, `<stem>_c.cpp` |
| `TARGET c99` | `<stem>.h`, `<stem>.c` |
| any, with `MANIFEST` | additionally `<stem>.manifest.json` |

!!! note "Automatic Dependency Tracking"
    On the **Ninja** and **Unix Makefiles** generators the function passes `--depfile <stem>.d` to `fsmc` and sets `DEPFILE` on the custom command, so changes to any imported model file trigger regeneration. Other generators fall back to the explicit model dependency.

!!! tip "Cross-Compilation (`FSMC_HOST_EXECUTABLE`)"
    When cross-compiling (ARM Cortex-M, RISC-V, Emscripten), pass `-DFSMC_HOST_EXECUTABLE=/path/to/host/fsmc` so `fsmc_target_sources` runs the host compiler binary instead of a cross-compiled executable.

!!! warning "Deprecated Aliases"
    Older keywords are still accepted as shims and map to the options above: `STANDALONE` (= `LAYOUT single`), `MODULAR` (= `RUNTIME external`), `EMIT_C_ABI` (= `C_ABI`), `EMIT_MANIFEST` (= `MANIFEST`), `ALLOW_DIAGRAM_CODEGEN` (= `ALLOW_DIAGRAM`) and `TARGET_LANG` (= `TARGET`). Use the new names in new code.

---

## 3. Integration Examples

### (a) C++17 Split Headers

```cmake
cmake_minimum_required(VERSION 3.16)
project(AvionicsApp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(fsmc GIT_REPOSITORY https://github.com/simoneCavalleri/fsmc.git GIT_TAG main)
FetchContent_MakeAvailable(fsmc)

add_executable(avionics_app src/main.cpp src/sensors.cpp)
target_link_libraries(avionics_app PRIVATE fsmc_runtime)

# Emits flight_control_ports.hpp + flight_control_fsm.hpp. HAL code can include only the ports header.
fsmc_target_sources(avionics_app
    DIAGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/models/flight_control.sysml
    NAME FlightControlFSM
    NAMESPACE avionics
    LAYOUT split
    MANIFEST
)
```

### (b) C++17 With a Shared External Runtime

```cmake
# Export the runtime header once (fsmc --export-runtime <dir>) or use your own include path.
add_executable(multi_fsm_app src/main.cpp)
target_include_directories(multi_fsm_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsm)

foreach(model IN ITEMS pump valve heater)
    fsmc_target_sources(multi_fsm_app
        DIAGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/models/${model}.sysml
        NAMESPACE plant::${model}
        LAYOUT single
        RUNTIME external
        RUNTIME_HEADER "fsm.hpp"
    )
endforeach()
```

Each header includes the shared `fsm.hpp` instead of embedding its own copy of the runtime. Calling the function in a loop is fine because file names come from the model names (`pump_fsm.hpp`, `valve_fsm.hpp`, ...).

### (c) Pure-C99 Bare-Metal (No C++ Anywhere)

```cmake
cmake_minimum_required(VERSION 3.16)
project(mcu_firmware LANGUAGES C)        # enable_language(CXX) is NOT required

include(FetchContent)
FetchContent_Declare(fsmc GIT_REPOSITORY https://github.com/simoneCavalleri/fsmc.git GIT_TAG main)
FetchContent_MakeAvailable(fsmc)         # builds fsmc on the HOST; or set FSMC_HOST_EXECUTABLE

add_executable(mcu_firmware src/main.c)
set_target_properties(mcu_firmware PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    LINKER_LANGUAGE C                    # nothing is linked from the C++ runtime
)

# Emits watchdog_controller.h + watchdog_controller.c (+ manifest), added to mcu_firmware.
fsmc_target_sources(mcu_firmware
    DIAGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/models/watchdog_controller.sysml
    TARGET c99
    MANIFEST
)
```

!!! tip "Several machines from one SysML package"
    Call `fsmc_target_sources` once per machine with `STATE_DEF <Name>` and a distinct `OUTPUT_STEM`, adding `IMPORT_DIRS` for shared packages. See [Step 9 of the tutorials](../tutorials/09_baremetal_c99_and_multi_fsm.md).

See [Native Pure-C99 Backend](../runtime_api/c99_backend.md) for the generated API.
