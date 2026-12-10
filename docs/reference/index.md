# Technical Reference Hub

Welcome to the **`fsmc` Technical Reference Hub**. This section provides complete, normative, and syntax-level documentation for all compiler interfaces, command-line utilities, runtime types, and formal metamodels.

---

## Reference Chapters

| Document | Scope & Contents | Target Audience |
| :--- | :--- | :--- |
| **[CLI Reference](../getting_started/cli_usage.md)** | Full syntax, options, and optimization flags for `fsmc` and `fsm-opt`. | Developers, Build Engineers |
| **[Runtime C++ API Reference](../runtime_api/reference.md)** | Formal reference for `fsm::fsm`, `fsm::spsc_fsm`, `fsm::thread_safe_fsm`, `fsm::config`, concepts, and traits. | Firmware, Embedded Engineers |
| **[Native Pure-C99 Backend Reference](../runtime_api/c99_backend.md)** | `--target c99`: generated header contract, function API, services, snapshots, outbox and lowering. | MCU / Bare-Metal Engineers |
| **[Split C++17 & C99 FFI Bridge](../runtime_api/c_abi_and_split_interfaces.md)** | `*_ports.hpp` + `*_fsm.hpp` split, `external_ref`, `ServicesContract`, `--c-abi`, manifests. | Integrators, FFI Authors |
| **[CMake Integration Reference](cmake_integration.md)** | Macro reference (`fsmc_target_sources`), imported targets, and toolchain variables. | DevOps, System Integrators |
| **[Canonical IR AST Specification](../internals/fsm_ir_specification.md)** | Formal schema and data structures of the canonical `FsmIr` AST representation. | Compiler Contributors |
| **[Master Test Suite Catalog](test_suite_catalog.md)** | Exhaustive traceability catalog of all automated test suites and CTest targets. | QA, Safety Auditors |

---

## Quick Navigation

```mermaid
graph LR
    Ref["Technical Reference Hub"] --> CLI["CLI Driver (fsmc & fsm-opt)"]
    Ref --> Cpp["C++ Runtime API Reference"]
    Ref --> C99["Native Pure-C99 Backend"]
    Ref --> FFI["Split C++17 & C99 FFI Bridge"]
    Ref --> CMake["CMake Build Targets"]
    Ref --> IR["Canonical FsmIr AST"]
    Ref --> Catalog["Test Suite Catalog"]
```
