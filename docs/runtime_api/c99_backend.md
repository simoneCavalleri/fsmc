# Native Pure-C99 Backend (`--target c99`)

`fsmc` includes a first-class, production-grade **Native ISO C99 Backend** (`--target c99`) engineered for safety-critical microcontrollers, DSPs, RTOS firmware, and cross-language FFI consumers where **no C++ compiler or C++ runtime exists on the target**.

Unlike `--c-abi` (which wraps the C++17 template engine behind an `extern "C"` placement-new bridge), `--target c99` lowers the verified `FsmIr` directly into **100% standalone ISO C99** (`<stem>.h` + `<stem>.c`) compiling cleanly under `-std=c99 -Wall -Wextra -Werror -pedantic -Wstrict-prototypes -Wmissing-prototypes -Wshadow`.

---

## 1. When to Choose `--target c99` vs `--target cpp` vs `--c-abi`

| Dimension | Native Pure-C99 (`--target c99`) | Unified C++17 (`--target cpp`) | C99 FFI Bridge (`--target cpp --c-abi`) |
| :--- | :--- | :--- | :--- |
| **Target Compiler** | Pure ISO C99 (`gcc -std=c99`, `clang`, IAR, Keil, Green Hills) | C++17 / C++20 / C++23 | C++17 for `*_c.cpp` + ISO C99 / Rust / Python caller |
| **Generated Files** | `<stem>.h` + `<stem>.c` | `<stem>.hpp` (`single`) or `<stem>_ports.hpp` + `<stem>_fsm.hpp` (`split`) | `<stem>_ports.hpp` + `<stem>_fsm.hpp` + `<stem>_c.h` + `<stem>_c.cpp` |
| **CLI Output Flag** | `-d <dir> [--stem <name>]` | `-o <file.hpp>` (`single`) or `-d <dir>` (`split`) | `-d <dir> [--stem <name>]` |
| **Heap Allocations** | **0 bytes** (no `malloc` / `free`) | **0 bytes** (no `new` / `delete`) | **0 bytes** (stack/static aligned storage + placement-new) |
| **HFSM Lowering** | Automatic `TargetCapabilities::c99_baremetal()` lowering + LCA entry/exit | Compile-time C++17 template table | C++17 template engine exposed via opaque C handle |
| **Concurrency Wrappers** | Single-thread / RTOS task (`fsm_t` per instance) | `fsm::fsm`, `fsm::spsc_fsm` (ISR), `fsm::thread_safe_fsm` | Caller-managed synchronization over opaque `fsm_t` |
| **Services Injection** | `<prefix>_services_t` function-pointer table + `void* user_data` | Zero-vtable `ServicesContract<Srv>` template | `<prefix>_services_t` function-pointer table + `void* user_data` |
| **Snapshots** | Built-in 32-bit FNV-1a checksummed binary serialize/restore | `fsm::serialize_state` / `fsm::snapshot_recorder` | `<prefix>_save_snapshot` / `<prefix>_restore_snapshot` |

!!! tip "3-Way Differential Equivalence Guarantee"
    Every release of `fsmc` verifies step-by-step behavioral equivalence across **`IrSimulator == C++17 == Pure-C99`** on hierarchical states, history recovery, orthogonal regions, timed transitions, deferred events, typed payloads, and `outbox` signal emission.

---

## 2. Compiling Models to Pure-C99

Because Pure-C99 emits both a header (`<stem>.h`) and an implementation unit (`<stem>.c`), always specify an output directory via `-d` / `--out-dir` (passing `-o <file>` is rejected for multi-file targets):

```bash
# 1. Fast static & C99 lowering validation (no files written — ideal for CI / IDE save hooks)
fsmc -i watchdog_controller.sysml --target c99 --check

# 2. Emit watchdog_controller.h + watchdog_controller.c + system manifest + Ninja/Make depfile
fsmc -i watchdog_controller.sysml --target c99 \
     -d build/gen --stem watchdog_controller \
     --manifest --depfile build/gen/watchdog_controller.d

# 3. Compile all 'state def' machines in a SysML v2 package to Pure-C99 in one invocation
fsmc -i thermal_subsystem.sysml -I ./protocols --target c99 -d build/gen --all-machines
```

### CMake Integration (`fsmc_target_sources`)

`cmake/FsmcTools.cmake` natively supports pure C targets without linking any C++ library:

```cmake
cmake_minimum_required(VERSION 3.20)
project(mcu_firmware LANGUAGES C)

include(FsmcTools)

add_executable(mcu_firmware src/main.c)
set_target_properties(mcu_firmware PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    LINKER_LANGUAGE C
)

fsmc_target_sources(mcu_firmware
    DIAGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/models/watchdog_controller.sysml
    TARGET c99
    MANIFEST
)
```

`fsmc_target_sources` automatically generates `watchdog_controller.h` and `watchdog_controller.c`, wires `--depfile` for incremental rebuilds when imported `.sysml` files change, adds the `.c` file to `mcu_firmware`, and registers the generated include directory.

---

## 3. Automatic Bare-Metal Lowering (`TargetCapabilities::c99_baremetal()`)

Before emitting C99 code, `fsmc` runs the target-specific middle-end lowering pipeline configured by `TargetCapabilities::c99_baremetal()`:

1. **Fork/Join Synchronization (`fork-join-lowering`)**: Lowers UML Fork and Join pseudostates into deterministic synchronized transitions.
2. **Shallow & Deep History (`history-lowering`)**: Lowers `[H]` and `[H*]` pseudostates into explicit typed tracking registers inside `<prefix>_registers_t` so resumed composite states restore their exact active configuration without dynamic memory.
3. **Orthogonal Regions (`orthogonal-product`)**: Flattens concurrent parallel regions into deterministic Cartesian product states while preserving per-region timers (`ortho_elapsed_ms[]`).
4. **Connective Junctions & Choices (`connective-junction-chaining` + `choice-inlining`)**: Collapses multi-hop Stateflow/SysML junction chains and dynamic choice branches into direct guarded transitions.
5. **Continuous Change Triggers (`sampled-change-trigger`)**: Lowers `when(expr)` edge triggers into discrete $z^{-1}$ register comparisons evaluated during `<prefix>_step()`.
6. **Hierarchical LCA Actions & Native Static Queues**: Composite state `entry` / `exit` actions execute in exact UML 2.5 Least Common Ancestor (LCA) order (`exit` innermost-to-LCA, transition action, `entry` LCA-to-innermost), and deferred events use a zero-heap static queue inside `<prefix>_fsm_t`.

---

## 4. Generated Pure-C99 Header & Type Contract

Given a state machine named `WatchdogController`, `fsmc` derives:

- **Snake-case function/type prefix**: `watchdog_controller` (`<prefix>`)
- **Uppercase macro/enum prefix**: `WATCHDOG_CONTROLLER` (`<UPPER>`)
- **Spec-to-code attestation macro**: `#define WATCHDOG_CONTROLLER_IR_SHA256 "<64-hex-chars>"`

### 4.1 State & Dispatch Status Enums

```c
typedef enum {
    WATCHDOG_CONTROLLER_STATE_STANDBY = 0,
    WATCHDOG_CONTROLLER_STATE_ACTIVE = 1,
    WATCHDOG_CONTROLLER_STATE_SAFE_SHUTDOWN = 2,
    WATCHDOG_CONTROLLER_STATE_COUNT = 3
} watchdog_controller_state_t;

typedef enum {
    WATCHDOG_CONTROLLER_STATUS_OK = 0,             /* Transition taken (or internal action executed) */
    WATCHDOG_CONTROLLER_STATUS_GUARD_REJECTED = 1, /* Event matched state, but guard evaluated to false */
    WATCHDOG_CONTROLLER_STATUS_IGNORED = 2,        /* Event not handled (or deferred) in current state */
    WATCHDOG_CONTROLLER_STATUS_INVALID_ARG = 3     /* NULL pointer or failed signal payload validator */
} watchdog_controller_status_t;
```

### 4.2 The 4-Domain Memory Structs in C99

`fsmc` preserves strict 4-domain datapath segregation in ISO C99 (inserting `uint8_t _reserved;` when a domain has zero fields, since ISO C99 forbids empty structs):

1. **`<prefix>_in_ports_t`**: Read-only sensor snapshot passed as `const <prefix>_in_ports_t*` to dispatch/step/tick calls.
2. **`<prefix>_out_ports_t`**: Write-only actuator outputs mutated by transition/state actions, plus optional static `outbox[]` when the model emits signals (`send msg via port`).
3. **`<prefix>_registers_t`**: Persistent $z^{-1}$ extended-state variables stored inline inside `<prefix>_fsm_t.regs`.
4. **`<prefix>_services_t`** *(emitted when the model uses typed services or unresolved symbolic guard names)*: Function-pointer table with an opaque `void* user_data` context pointer:

```c
typedef struct {
    void* user_data;
    /* Typed service calls declared via calc def / @fsm:service / sidecar */
    uint32_t (*compute_duty)(void* user_data, uint32_t temp);
    /* Any symbolic guard identifier not bound to an inline expression becomes a C callback */
    bool (*is_hw_interlock_closed)(void* user_data);
} watchdog_controller_services_t;
```

!!! info "Shared External C Types (`external_ref`)"
    When an `FsmIr` type declares an `external_ref` (`{"module": "hal_types", "symbol": "hal_adc_frame_t"}`), the C99 header automatically emits `#include "hal_types.h"` and `typedef hal_adc_frame_t <prefix>_adc_frame_t;`, enabling zero-copy struct sharing across multiple C99 state machines and handwritten HAL drivers.

### 4.3 Transparent Zero-Heap Instance Struct (`<prefix>_fsm_t`)

`<prefix>_fsm_t` is a transparent, stack/static-allocatable struct containing only the fields required by the model's features:

```c
typedef struct {
    watchdog_controller_state_t state;
    watchdog_controller_registers_t regs;
    uint64_t state_elapsed_ms;
    bool invariant_violated;
    /* Conditionally emitted only when used by the model: */
    /* uint64_t composite_elapsed_ms[WATCHDOG_CONTROLLER_STATE_COUNT]; */
    /* uint64_t ortho_elapsed_ms[N]; */
    /* watchdog_controller_services_t services; */
    /* watchdog_controller_deferred_event_t deferred_queue[16U]; size_t deferred_count; */
} watchdog_controller_fsm_t;
```

---

## 5. Complete Generated Function Reference

| Function Signature | Description |
| :--- | :--- |
| `void <p>_init(<p>_fsm_t* fsm)` | Initializes `fsm` to its initial state, resets registers to model defaults, and executes initial entry chain. |
| `void <p>_init_with_ports(<p>_fsm_t* fsm, const <p>_in_ports_t* in, <p>_out_ports_t* out)` | Initializes `fsm` while passing initial `in`/`out` port structs to root/initial `entry` actions. |
| `void <p>_init_with_services(<p>_fsm_t* fsm, const <p>_services_t* srv)` | *(Emitted when services exist)* Binds the C callback table `srv` and initializes `fsm`. |
| `void <p>_destroy(<p>_fsm_t* fsm)` | Resets `fsm` cleanly (no-op on memory since zero heap is allocated). |
| `<p>_state_t <p>_current_state(const <p>_fsm_t* fsm)` | Returns the active `<p>_state_t` enum value. |
| `const char* <p>_state_name(<p>_state_t state)` | Converts a state enum value to its human-readable model state name string. |
| `const char* <p>_ir_sha256(void)` | Returns the 64-character FIPS 180-4 SHA-256 hex digest of the compiled `FsmIr`. |
| `bool <p>_has_invariant_violation(const <p>_fsm_t* fsm)` | Returns `true` if any state `assert constraint` invariant evaluated to `false`. |
| `<p>_status_t <p>_dispatch_<event>(<p>_fsm_t* fsm, [payload_args...,] const <p>_in_ports_t* in, <p>_out_ports_t* out)` | Dispatches a discrete event. Scalar payload attributes are passed by value; struct payloads are passed by `const T*`. |
| `<p>_status_t <p>_step(<p>_fsm_t* fsm, const <p>_in_ports_t* in, <p>_out_ports_t* out)` | Evaluates anonymous completion transitions, `do` activities, and sampled `when(...)` change triggers. |
| `<p>_status_t <p>_tick(<p>_fsm_t* fsm, uint64_t delta_ms, const <p>_in_ports_t* in, <p>_out_ports_t* out)` | Advances leaf, composite, and orthogonal region timers by `delta_ms` and fires mature `after(...)` transitions. |
| `size_t <p>_snapshot_size(const <p>_fsm_t* fsm)` | Returns the exact byte size required to serialize `fsm` (including header + 32-bit FNV-1a checksum). |
| `bool <p>_save_snapshot(const <p>_fsm_t* fsm, uint8_t* buf, size_t cap, size_t* written)` | Serializes active state, timers, deferred queue, and registers into `buf` with an FNV-1a integrity checksum. |
| `bool <p>_restore_snapshot(<p>_fsm_t* fsm, const uint8_t* buf, size_t len, size_t* read_sz)` | Verifies magic header, schema size, and FNV-1a checksum before atomically restoring `fsm` (preserves bound `services`). |

---

## 6. End-to-End Bare-Metal C99 Example

Below is a complete ISO C99 control loop exercising service callbacks, guard rejection, `after(100ms)` watchdog timeouts via `_tick()`, and FNV-1a binary snapshot recovery (from [`examples/08_baremetal_c99_controller/`](https://github.com/simoneCavalleri/fsmc/tree/main/examples/08_baremetal_c99_controller)):

```c
#include <assert.h>
#include <string.h>
#include "watchdog_controller.h"

typedef struct {
    uint32_t gain;
    uint32_t calls;
} pid_ctx_t;

static uint32_t hal_compute_duty(void* user_data, uint32_t temp) {
    pid_ctx_t* ctx = (pid_ctx_t*)user_data;
    ctx->calls += 1U;
    if (temp <= 20U) return 0U;
    uint32_t duty = (temp - 20U) * ctx->gain;
    return (duty > 100U) ? 100U : duty;
}

int main(void) {
    pid_ctx_t ctx = { 2U, 0U };
    watchdog_controller_services_t srv = { &ctx, hal_compute_duty };
    watchdog_controller_fsm_t fsm;
    watchdog_controller_in_ports_t in_p = { 0 };
    watchdog_controller_out_ports_t out_p = { 0 };

    /* 1. Initialize with injected C99 callback table */
    watchdog_controller_init_with_services(&fsm, &srv);
    assert(watchdog_controller_current_state(&fsm) == WATCHDOG_CONTROLLER_STATE_STANDBY);

    /* 2. Arm and sample (invokes hal_compute_duty -> writes out_p.pwm_duty = 70) */
    in_p.temp_c = 55;
    assert(watchdog_controller_dispatch_ev_arm(&fsm, &in_p, &out_p) == WATCHDOG_CONTROLLER_STATUS_OK);
    assert(watchdog_controller_dispatch_ev_sample(&fsm, &in_p, &out_p) == WATCHDOG_CONTROLLER_STATUS_OK);
    assert(out_p.pwm_duty == 70 && fsm.regs.sample_count == 1);

    /* 3. Advance 60ms and save an FNV-1a checksummed snapshot into stack/NVRAM buffer */
    uint8_t snap[128];
    size_t written = 0U, read_sz = 0U;
    watchdog_controller_tick(&fsm, 60U, &in_p, &out_p);
    assert(watchdog_controller_save_snapshot(&fsm, snap, sizeof(snap), &written));

    /* 4. Advance another 50ms -> total 110ms >= 100ms timeout -> transitions to SafeShutdown */
    watchdog_controller_tick(&fsm, 50U, &in_p, &out_p);
    assert(watchdog_controller_current_state(&fsm) == WATCHDOG_CONTROLLER_STATE_SAFE_SHUTDOWN);

    /* 5. Restore checkpoint -> resumes Active state with exact 60ms elapsed timer */
    watchdog_controller_restore_snapshot(&fsm, snap, written, &read_sz);
    assert(watchdog_controller_current_state(&fsm) == WATCHDOG_CONTROLLER_STATE_ACTIVE);

    watchdog_controller_destroy(&fsm);
    return 0;
}
```

---

## 7. Multi-FSM Static `outbox` Event Routing in C99

When a model emits output events (for example `send msg via link;` in OMG SysML v2.0), `<prefix>_out_ports_t` embeds a bounded static `outbox` array:

```c
#define SENSOR_MONITOR_FSM_MAX_OUTBOX 8U

typedef enum {
    SENSOR_MONITOR_FSM_OUT_NONE = 0,
    SENSOR_MONITOR_FSM_OUT_EV_OVER_TEMP = 1
} sensor_monitor_fsm_emitted_event_tag_t;

typedef struct {
    sensor_monitor_fsm_emitted_event_tag_t tag;
    const char* port;
    struct {
        int32_t peak_temp;
    } ev_over_temp;
} sensor_monitor_fsm_emitted_event_t;
```

In a bare-metal superloop or RTOS task, routing events between state machines requires **zero dynamic queues and zero heap**:

```c
sensor_monitor_fsm_dispatch_ev_sample(&sensor, &s_in, &s_out);

for (size_t i = 0U; i < s_out.outbox_count; ++i) {
    if (s_out.outbox[i].tag == SENSOR_MONITOR_FSM_OUT_EV_OVER_TEMP) {
        cooling_actuator_fsm_dispatch_ev_over_temp(
            &cooler,
            s_out.outbox[i].ev_over_temp.peak_temp,
            &c_in, &c_out);
    }
}
```

Continue to **[Step 9 Tutorial: Bare-Metal Pure-C99 & Multi-FSM Systems](../tutorials/09_baremetal_c99_and_multi_fsm.md)** for a complete hands-on walkthrough!
