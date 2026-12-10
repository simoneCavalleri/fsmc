# Split Interfaces, External PODs, Pure C99 ABI & System Manifests

`fsmc` is engineered to integrate cleanly into large multi-FSM codebases, bare-metal HAL layers, and cross-language systems (C99, Rust, Python, legacy C++).

---

## 1. Split Headers by Default (`*_ports.hpp` + `*_fsm.hpp`)

When compiling into a directory (`-d <dir>`, default `--layout split`), `fsmc` emits two decoupled headers:

```bash
fsmc -i motor.sysml -d build --namespace motor
# Produces:
#   build/motor_ports.hpp  (I/O ports, external type aliases, registers, events, ServicesContract)
#   build/motor_fsm.hpp    (transition table, state machine engine, constexpr MotorIrSha256)
```

### Why Split?
- **Zero `fsm.hpp` Dependency in `*_ports.hpp`**: Hardware drivers and HAL translation units include **only** `motor_ports.hpp`. Modifying states, guards, or transitions in the model does **not** trigger recompilation of HAL drivers.
- **Single-Header Mode (`-o <file>` or `--layout single`)**: `-o build/motor_fsm.hpp` writes **one** self-contained header combining runtime, ports, and FSM engine (quick prototypes, stdout emission); with `-d <dir>` pass `--layout single` for the same result. Multi-file layouts always need `-d`.

---

## 2. Sharing External POD Types Across Multiple FSMs (`external_ref`)

In multi-FSM architectures, two state machines exchanging a shared struct (e.g. `shared::BatteryStatus`) should not generate duplicate, incompatible C++ structs.

In canonical `ir-json` (`schemas/fsm_ir.schema.json`), declare a language-agnostic `external_ref` on a type definition:

```json
{
  "name": "BatteryStatus",
  "kind": "struct",
  "external_ref": {
    "module": "shared_types",
    "symbol": "shared.BatteryStatus"
  }
}
```

The C++ backend lowers `external_ref` into:

```cpp
#include "shared_types.hpp"

namespace charger_pkg {
using BatteryStatus = ::shared::BatteryStatus;
}
```

Both `ChargerFsm` and `DriveFsm` reference the exact same `::shared::BatteryStatus` type with zero conversion and zero copy overhead (`std::is_same_v<charger_pkg::BatteryStatus, drive_pkg::BatteryStatus>`).

---

## 3. Typed Zero-Vtable Services (`ServicesContract`)

External algorithms (control laws, math helpers, HAL drivers) are decoupled from the FSM through **typed service contracts**. The full lifecycle has three steps:

1. **Declare** the contract in `.ir.json` (`"services": [...]`), in SysML v2 / diagrams (`@fsm:service compute_pwm(temp_c: int32_t) -> int32_t pure=true noexcept=true`), or in a sidecar `.fsm.yaml` (`services:`).
2. **Invoke** it inside a transition or state action (`ActionCallOp` with optional `result_target` writing directly to an `OutPort` or `Register`):
   ```json
   {
     "kind": "action_call",
     "function_name": "compute_pwm",
     "arguments": ["temp_c"],
     "result_target": "pwm_duty",
     "result_scope": "OutPort"
   }
   ```
3. **Inject** any concrete C++17 struct (zero virtual inheritance, zero vtable) into `<Model>WithServices<CustomServices>`. `*_ports.hpp` emits an expression-SFINAE validator (`<Model>ServicesContract<Srv>`) that verifies method names, arity, and types at compile time:

```cpp
struct ControlLawService {
    // Works with regular methods, overloads, and templates — zero vtable overhead
    [[nodiscard]] int32_t compute_pwm(int32_t temp_c) const noexcept {
        return (temp_c - 20) * 2;
    }
};

thermal::ThermalControllerRegisters reg{};
ControlLawService srv{};
thermal::ThermalControllerWithServices<ControlLawService> sm(reg, srv);
```

If `ControlLawService` is missing a required method or has an incompatible return/parameter type, compilation fails immediately with a clear `static_assert` pointing to the exact expected signature.

---

## 4. Pure C99 Zero-Allocation ABI (`--c-abi`)

Pass `--c-abi` together with `-d <dir>` (or `C_ABI` in `fsmc_target_sources`; `-o <file>` is rejected for multi-file output) to generate a strict C99 (`-std=c99 -Wall -Wextra -Werror -pedantic`) FFI layer alongside the C++17 headers:

```bash
fsmc -i thermal_controller.ir.json -d out --stem thermal_controller --c-abi
# Produces:
#   out/thermal_controller_ports.hpp
#   out/thermal_controller_fsm.hpp
#   out/thermal_controller_c.h     (Pure C99 extern "C" header)
#   out/thermal_controller_c.cpp   (Zero-heap C++17 placement-new bridge)
```

### Key Guarantees
- **Zero Dynamic Allocations**: The caller allocates `thermal_controller_fsm_t` on the stack or in static memory. The bridge uses placement-new only and enforces `static_assert(sizeof(CppInstance) <= sizeof(thermal_controller_fsm_t))` and `static_assert(alignof(CppInstance) <= alignof(thermal_controller_fsm_t))`.
- **Full Execution Parity**: Exposes event dispatchers (`<prefix>_dispatch_<event>`), sampled control-loop steps (`<prefix>_step`), timed progression (`<prefix>_tick(fsm, delta_ms, in, out)`), local POD `struct` port definitions, and deterministic binary checkpointing (`<prefix>_snapshot_size`, `<prefix>_save_snapshot`, `<prefix>_restore_snapshot`).
- **C99 Callback Services (`<prefix>_services_t`)**: Models declaring typed services receive a C function-pointer table with `void* user_data` and `<prefix>_init_with_services(&fsm, &srv)`.
- **Spec-to-Code Attestation**: `<prefix>_ir_sha256()` returns the exact 64-character hex SHA-256 of the canonical `FsmIr`.

### Pure C99 Consumer Example

```c
#include "thermal_controller_c.h"

static int32_t my_compute_pwm(void* user_data, int32_t temp_c) {
    int32_t gain = *(int32_t*)user_data;
    return (temp_c - 20) * gain;
}

void run_controller(void) {
    int32_t gain = 2;
    thermal_controller_services_t srv = { &gain, my_compute_pwm };
    thermal_controller_fsm_t fsm;
    thermal_controller_in_ports_t in_ports = { 55 };
    thermal_controller_out_ports_t out_ports = { 0 };

    thermal_controller_init_with_services(&fsm, &srv);
    thermal_controller_dispatch_enable(&fsm, &in_ports, &out_ports);
    thermal_controller_dispatch_sample(&fsm, &in_ports, &out_ports);
    /* out_ports.pwm_duty == 70 */

    /* Sampled step, timed progression (ms), and deterministic binary snapshots */
    uint8_t snap[256];
    size_t written = 0, read_sz = 0;
    thermal_controller_step(&fsm, &in_ports, &out_ports);
    thermal_controller_tick(&fsm, 50, &in_ports, &out_ports);
    thermal_controller_save_snapshot(&fsm, snap, sizeof(snap), &written);
    thermal_controller_restore_snapshot(&fsm, snap, written, &read_sz);

    thermal_controller_destroy(&fsm);
}
```

---

## 5. System Manifest, Real-Time Bounds & SHA-256 Attestation (`--manifest`)

Pass `--manifest` (or `--manifest=<path.json>`) to emit a canonical `*.manifest.json` conforming to `schemas/fsm_manifest.schema.json`:

```bash
fsmc -i thermal_controller.ir.json -d out --stem thermal_controller --c-abi --manifest
```

The manifest records `ir_sha256`, generated artifact paths, states, ports, registers, events, typed services, external types, requirements, verification status, and static real-time **scheduling bounds** (`wcet_max_microsteps`, `max_event_queue_bound`, `zeno_free`) computed by `WcetAnalysisPass` and `EventQueueBoundPass`:

```json
"scheduling": {
  "wcet_max_microsteps": 1,
  "max_event_queue_bound": 2,
  "zeno_free": true
}
```

The exact same `ir_sha256` digest is embedded across all three artifacts:

1. `*.manifest.json` (`"ir_sha256": "..."`)
2. `*_fsm.hpp` (`inline constexpr std::string_view <Model>IrSha256 = "...";`)
3. `*_c.h` (`#define <PREFIX>_IR_SHA256 "..."` and `const char* <prefix>_ir_sha256(void);`)

Both `schemas/fsm_ir.schema.json` and `schemas/fsm_manifest.schema.json` are continuously validated against live compiler outputs by `scripts/verify_schemas.py` in CI.

See [`examples/07_modular_toolchain_c_abi/`](https://github.com/simoneCavalleri/fsmc/tree/main/examples/07_modular_toolchain_c_abi) for a complete runnable CMake project combining split headers, external PODs, `ServicesContract`, and `--c-abi`.

---

## 6. Native Bare-Metal Pure-C99 (`--target c99`) & Zero-Heap Outbox

When the target MCU toolchain has **no C++ compiler or C++ runtime at all**, pass `--target c99` (or `TARGET c99` in `fsmc_target_sources`) instead of `--c-abi`. See the full [Native Pure-C99 Backend](c99_backend.md) reference:

```bash
fsmc -i watchdog_controller.sysml --target c99 -d gen --stem watchdog_controller --manifest
# Produces:
#   watchdog_controller.h              (Strict ISO C99 header)
#   watchdog_controller.c              (Strict ISO C99 implementation — zero C++)
#   watchdog_controller.manifest.json  (System integration manifest + SHA-256)
```

| Feature | `--target c99` (Native Bare-Metal C99) | `--target cpp --c-abi` (C99 FFI over C++17) |
| :--- | :--- | :--- |
| **Target Compiler** | Pure ISO C99 compiler (`gcc -std=c99`, `clang`, IAR, Keil) | C++17 compiler for `*_c.cpp` + C99/Rust/Python caller |
| **Generated Files** | `<stem>.h` + `<stem>.c` | `<stem>_ports.hpp` + `<stem>_fsm.hpp` + `<stem>_c.h` + `<stem>_c.cpp` |
| **HFSM Lowering** | Automatic middle-end flattening (`TargetCapabilities::c99_baremetal()`) | Full C++17 template HFSM engine wrapped via placement-new |
| **Snapshots & Services** | Built-in FNV-1a checksummed binary snapshots & C callback `services_t` | Built-in binary snapshots & C callback `services_t` |
| **Signal Outbox** | Static `out_ports_t.outbox[]` + `outbox_count` | Static `OutPorts::outbox` (`std::array`) + `outbox_count` |

### Deterministic Multi-FSM Event Routing (`OutPorts::outbox`)

Transitions that emit events (`send new EvOverTemp(sensor_temp_c) via link;` in SysML v2.0 or `SignalEmitOp` in `FsmIr`) append typed records into a fixed-capacity, zero-heap `outbox` array inside `OutPorts` (`out_ports_t` in C99). System integrators route emitted events deterministically between state machines without dynamic queues or RTOS heap allocation.

See [`examples/08_baremetal_c99_controller/`](https://github.com/simoneCavalleri/fsmc/tree/main/examples/08_baremetal_c99_controller) and [`examples/09_sysmlv2_multi_fsm_system/`](https://github.com/simoneCavalleri/fsmc/tree/main/examples/09_sysmlv2_multi_fsm_system) for complete Pure-C99 showcases.
