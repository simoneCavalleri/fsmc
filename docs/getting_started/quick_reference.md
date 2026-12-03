# Developer Quick Reference (Cheat Sheet)

A single-page reference covering the universal `fsmc` / `fsm-opt` CLI workflow, verification commands, C++ transition table DSL, and runtime execution engines.

!!! note "Workflow Modes"
    You can compile formal SysML v2.0 / Stateflow / SCXML / diagram models into **C++17+** (`--target cpp`, compiles under C++17/20/23) or **Native Bare-Metal Pure-C99** (`--target c99`) via **`fsmc`**, or author transition tables directly in C++ using the header-only **`<fsm/fsm.hpp>`** runtime library. For the planned Rust (`no_std`) backend RFC, see the [Multi-Target Roadmap](../runtime_api/multi_target_roadmap.md).

---

## 1. Command-Line Interface & Formal Verification

Rule of thumb: `-o <file>` writes **one file**; `-d <dir> [--stem <name>]` writes **a set of files** (split headers, C ABI, Pure-C99, `--all-machines`).

```bash
# Fast validation (no files written): static/semantic checks + target lowering
fsmc -i flight.sysml --check
fsmc -i flight.sysml --check -t c99

# C++17 code generation
fsmc -i flight.sysml -o flight_fsm.hpp                          # single self-contained header
fsmc -i flight.sysml -d gen --layout split --manifest           # gen/flight_ports.hpp + gen/flight_fsm.hpp
fsmc -i flight.sysml -o flight_fsm.hpp --runtime external       # shared runtime (see --export-runtime <dir>)
fsmc -i flight.sysml -d gen --c-abi                             # adds gen/flight_c.h + gen/flight_c.cpp

# Native bare-metal Pure-C99 (flight.h + flight.c, zero C++ runtime)
fsmc -i flight.sysml --target c99 -d gen --stem flight --manifest

# Multi-FSM SysML v2.0 workspace: discovery, one machine, or all machines
fsmc -i subsystem.sysml -I ./protocols --list-machines=json
fsmc -i subsystem.sysml -I ./protocols --state-def SensorMonitorFsm --target c99 -d gen --stem sensor
fsmc -i subsystem.sysml -I ./protocols --target c99 -d gen --all-machines

# Build-system integration: Make/Ninja dependency file
fsmc -i flight.sysml -d gen --depfile gen/flight.d

# Formal verification (invariants, deadlocks, unreachable states)
fsmc -i flight.sysml --verify

# Ad-hoc temporal logic verification (LTL & CTL)
fsmc -i flight.sysml --verify --ltl "G (LowBattery -> F Landed)"
fsmc -i flight.sysml --verify --ctl "AG (EF Standby)"

# Model transpilation: -e/--emit <ir|sysml2|scxml|xstate|smv|stateflow|cameo|plantuml|mermaid|dot>
fsmc -i flight.sysml -e stateflow -o flight_sf.xml
fsmc -i flight.sysml -e scxml -o flight.scxml
fsmc -i flight.sysml -e mermaid -o flight.mmd
fsmc -i flight.sysml -e smv -o flight.smv

# Requirement Traceability Matrix (RTM) & MC/DC test harness ('=' is required to give --rtm a file)
fsmc -i flight.sysml --req-audit --rtm=rtm.md --harness flight_test.cpp

# Interactive IR trace simulation & counterexample GTest export
fsmc -i flight.sysml --simulate --trace events.json
fsmc -i flight.sysml --verify --cex-gtest flight_cex_test.cpp

# Diagnostics control
fsmc -i flight.sysml --check -Werror --diagnostics=json         # warnings are errors, JSON output
fsmc -i flight.sysml -d gen -w                                  # suppress all warnings
fsmc -i flight.sysml -d gen -Wno-W0202 --verbose                # suppress one code, print summaries

# IR inspection / optimization
fsm-opt -i flight.sysml -O2 --metrics -e ir -o flight.ir.json
```

---

## 2. Defining Transition Tables (C++ Runtime DSL)

```cpp
// Method A: fsm::row Type Declarations
using MyTable = fsm::transition_table<
    fsm::row<Idle, EvStart, Running>,
    fsm::row<Running, EvSpeedUp, Running>::when<SpeedLimitGuard>::then<AccelerateAction>,
    fsm::row<Running, fsm::anonymous_event, EmergencyStop>::when<OverheatGuard>,
    fsm::row<Fault, EvRecover, fsm::history<Operational, Standby>>
>;

// Method B: fsm::on Fluent Builder
using MyTable = fsm::transition_table<
    decltype(fsm::on<EvStart>().from<Idle>().to<Running>()),
    decltype(fsm::on<EvStop>().from<Running>().to<Idle>().action<StopMotors>())
>;

// Guard Combinators
using SafeToArm = fsm::and_<BatteryOkGuard, fsm::not_<CoverOpenGuard>>;
using DwellGuard = fsm::in_state_for<10>; // Active for 10 periodic step() ticks
```

---

## 3. Runtime Engine Instantiation & Policy Configuration

```cpp
#include <fsm/fsm.hpp> // Unified runtime umbrella (or "fsm.hpp" via --export-runtime)

// 1. Synchronous Control Loop (Zero-Heap, O(1) WCET, Flight Recorder & Timers)
using SyncFSM = fsm::make_fsm<
    MyTable,
    fsm::with_ports<InPorts, OutPorts>,
    fsm::with_registers<Registers>,
    fsm::with_services<Services>,
    fsm::with_trace_buffer<64>,
    fsm::with_timer_capacity<8>
>;

// 2. Lock-Free SPSC Engine (Wait-Free ISR Ingress)
using SpscFSM = fsm::make_spsc_fsm<
    MyTable,
    fsm::with_registers<Registers>,
    fsm::with_queue_capacity<128>
>;

// 3. Multi-Threaded Active Object (std::future & Chrono Timers)
using AsyncFSM = fsm::make_thread_safe_fsm<
    MyTable,
    fsm::with_registers<Registers>,
    fsm::with_services<Services>,
    fsm::with_queue_capacity<256>
>;
```

---

## 4. The 4-Domain Datapath Signatures

`fsmc` strictly segregates memory into 4 orthogonal domains across all backends:

| Domain | Mutability in Guards | Mutability in Actions | Bound At |
| :--- | :--- | :--- | :--- |
| **`InPorts`** | Read-Only | Read-Only | Call-site per cycle (`dispatch(ev, in, out)`) |
| **`OutPorts`** | Inaccessible | Read-Write | Call-site per cycle (`dispatch(ev, in, out)`) |
| **`Registers`** | Read-Only | Read-Write | Machine construction |
| **`Services`** | Inaccessible | Injected Reference | Machine construction |

```cpp
// Guard: Read-only access to InPorts, Registers, and Event payload
struct TargetReachableGuard {
    bool operator()(const InPorts& in, const Registers& reg, const MoveCmd& ev) const noexcept {
        return (in.gps_lock && ev.altitude <= reg.max_altitude);
    }
};

// Action: Read-write OutPorts and Registers, injected Services
struct FireMotorsAction {
    void operator()(OutPorts& out, Registers& reg, Services& srv) const {
        out.pwm_duty = 0.85f;
        reg.ignition_count++;
        srv.hardware_timer.start();
    }
};
```

---

## 5. Execution API Cheat Sheet

```cpp
SyncFSM fsm(initial_regs, srv);

// 1. Reactive event dispatch
fsm::dispatch_result res = fsm.dispatch(EvStart{}, in, out);
if (res.is_success()) { /* Transition succeeded */ }

// 2. Sampled periodic control loop step (IEC 61131-3)
fsm::step_result step_res = fsm.step(in, out);
if (step_res.has_transitioned()) { /* Sampled threshold fired */ }

// 3. Deterministic Real-Time Timer Tick
std::size_t expired = fsm.tick(std::chrono::milliseconds(10));

// 4. Introspection & Blackbox Flight Recorder
assert(fsm.is_in<Running>());
std::string_view current = fsm.current_state_name();
uint32_t count = fsm.registers().ignition_count;
std::size_t trace_count = fsm.observer().recorder().size();

// 5. Lock-Free SPSC / Thread-Safe Engines
spsc.post(SensorDataEvent{raw_adc});
Registers snap = spsc.snapshot_registers(); // Seqlock atomic copy

// 6. Zero-Heap Binary Snapshot Serialization
std::array<std::uint8_t, 256> snapshot_buf{};
std::size_t written = 0;
fsm.serialize(snapshot_buf, written);
fsm.deserialize(snapshot_buf);
```

---

## 6. Pure-C99 Generated API Cheat Sheet

For `fsmc -i flight.sysml --target c99 -d gen`, a machine named `Flight` generates `gen/flight.h` + `gen/flight.c`. `<p>` is the snake_case model name (`flight`) and `<P>` its upper-case form. No C++ compiler, runtime library or heap is needed.

```c
#include "flight.h"

flight_fsm_t fsm;                          /* transparent struct: state, regs, timers (stack or static) */
flight_in_ports_t in = {0};                /* read-only sensor snapshot */
flight_out_ports_t out = {0};              /* actuators + static outbox[]/outbox_count when the model emits events */

/* Lifecycle */
flight_init(&fsm);                         /* or flight_init_with_ports(&fsm, &in, &out) */
flight_init_with_services(&fsm, &srv);     /* typed services / symbolic guards: struct of C callbacks + void* user_data */
flight_destroy(&fsm);

/* Execution: every call returns flight_status_t (OK, GUARD_REJECTED, IGNORED, INVALID_ARG) */
flight_status_t st = flight_dispatch_ev_start(&fsm, &in, &out);   /* payload attributes are extra arguments */
flight_step(&fsm, &in, &out);              /* periodic control-loop step (sampled triggers, do-activities) */
flight_tick(&fsm, 10U, &in, &out);         /* advance timers by delta_ms; fires after(...) transitions */

/* Introspection */
if (flight_current_state(&fsm) == FLIGHT_STATE_RUNNING) { /* ... */ }
const char* name = flight_state_name(flight_current_state(&fsm));
const char* sha  = flight_ir_sha256();     /* 64-hex spec-to-code attestation */
bool bad = flight_has_invariant_violation(&fsm);

/* Zero-heap outbox: route events emitted via `send ... via port` to another machine */
for (size_t i = 0U; i < out.outbox_count; ++i) { route(&out.outbox[i]); }

/* Checksummed binary snapshots (32-bit FNV-1a) */
uint8_t buf[128]; size_t written = 0U, read_sz = 0U;
flight_save_snapshot(&fsm, buf, sizeof(buf), &written);
flight_restore_snapshot(&fsm, buf, written, &read_sz);
```

| Task | C++17 | Pure-C99 |
| :--- | :--- | :--- |
| Create | `Flight fsm(reg, srv);` | `flight_init_with_services(&fsm, &srv);` |
| Dispatch event | `fsm.dispatch(EvStart{}, in, out)` | `flight_dispatch_ev_start(&fsm, &in, &out)` |
| Periodic step | `fsm.step(in, out)` | `flight_step(&fsm, &in, &out)` |
| Advance time | `fsm.tick(std::chrono::milliseconds(10))` | `flight_tick(&fsm, 10U, &in, &out)` |
| Test state | `fsm.is_in<Running>()` | `flight_current_state(&fsm) == FLIGHT_STATE_RUNNING` |
| Snapshot | `fsm.serialize(buf, written)` | `flight_save_snapshot(&fsm, buf, cap, &written)` |

Full reference: [Native Pure-C99 Backend](../runtime_api/c99_backend.md).
