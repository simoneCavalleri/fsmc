# Frequently Asked Questions (FAQ) & Troubleshooting

This reference answers common architectural questions, explains compiler diagnostics, and provides a quick troubleshooting checklist for `fsmc`.

---

## 1. Troubleshooting & Diagnostics Checklist

| Symptom / Diagnostic | Probable Cause | Recommended Fix |
| :--- | :--- | :--- |
| **`no matching function for call to 'operator()'` in Guard** | Guard's `operator()` is not marked `const`. | Add `const noexcept` to the guard struct's `operator()` signature. |
| **`binding reference to type 'InPorts' discards qualifiers`** | Action or Guard attempts to accept `InPorts&` as non-const. | Change parameter to `const InPorts&`. Input ports are strictly immutable. |
| **`step()` returns `step_status::steady` unexpectedly** | No continuous anonymous transitions (`fsm::anonymous_event`) originated from the active state, or guard evaluated to `false`. | Use `sm.dispatch(Event{})` for discrete events, or ensure continuous guards are satisfied. |
| **Warning `W0301: Overlapping Guard Intervals`** | Multiple transitions leave the same state on the same event with overlapping conditions. | Make guard intervals disjoint or assign explicit priorities (e.g. `priority: 1`). |
| **Linker error: missing symbols** | `fsmc` headers not included or generated FSM file not linked. | Ensure `fsmc_target_sources(your_target ...)` is in `CMakeLists.txt` or `#include <fsm/fsm.hpp>`. |
| **`Multi-file output ... requires -d/--out-dir`** | Passed `-o <file>` with `--target c99`, `--layout split`, `--c-abi`, or `--all-machines`. | Switch to `-d <dir> [--stem <name>]`. Use `-o <file>` only for single-file output (single-header C++ or `-e <fmt>`). |
| **`Direct code generation blocked`** | Input is a visual diagram (`.puml`, `.mmd`, `.dot`) without typed contracts. | Attach a typed sidecar (`-s model.fsm.yaml`), pass `--allow-diagram`, or use `--check` / `-V` / `-e <fmt>`. |
| **`Unexpected positional argument` after `--rtm` or `--manifest`** | Passed a space-separated filename (e.g. `--rtm rtm.md`). | Optional values require `=`: use `--rtm=rtm.md`, `--manifest=out.manifest.json`, or `--list-machines=json`. |
| **CI build fails on a known non-fatal warning (e.g. `W0202`)** | `-Werror` promotes all warnings (such as intentional terminal trap states) to errors. | Suppress only that diagnostic code with `-Wno-W0202` (repeatable), or silence all warnings with `-w`. |

---

## 2. Frequently Asked Questions (FAQ)

### Q1: Why does the compiler reject my Guard or Action signature?

**Cause**: The compiler uses template metaprogramming concepts to automatically inject only the parameters your functor requests.

Common mistakes:

1. **Guard `operator()` is non-const**:
   ```cpp
   // [WRONG]: Non-const operator
   struct OverTemp { bool operator()(const MotorInPorts& in) { return in.temp > 80.0f; } };

   // [CORRECT]: Const operator
   struct OverTemp { bool operator()(const MotorInPorts& in) const noexcept { return in.temp > 80.0f; } };
   ```

2. **Action takes `InPorts` as mutable**:
   ```cpp
   // [WRONG]: Mutable input port
   struct BadAction { void operator()(MotorInPorts& in) const {} };

   // [CORRECT]: Const input port and mutable output port
   struct GoodAction { void operator()(const MotorInPorts& in, MotorOutPorts& out) const noexcept {} };
   ```

---

### Q2: Is `fsmc` compatible with `-fno-exceptions` and `-fno-rtti`?

**Yes, natively.**

- `fsmc` does not use `throw`, `catch`, or `try`. All transition outcomes are returned deterministically via `dispatch_result` and `step_result`.
- State identification uses `constexpr std::string_view name` and compile-time type indices, eliminating all runtime RTTI (`typeid` / `dynamic_cast`).

---

### Q3: Why does `step()` not process my discrete event?

**Cause**: `step()` and `dispatch()` serve two different execution domains:

- **`dispatch(Event{})`**: Evaluates discrete event triggers on the caller stack.
- **`step([dt], in, out)`**: Evaluates continuous anonymous transitions (clock ticks / sensor thresholds / `in_state_for<N>` dwell).

To fire an event, call `sm.dispatch(Event{})`.

---

### Q4: Can I use C++ Lambdas for Guards and Actions?

`fsm::row` is a compile-time type list requiring named functor types (structs). This guarantees:

1. **Zero runtime overhead**: Compiles into direct branch instructions with zero indirect function pointers.
2. **Formal Verifiability**: Enables the compiler to analyze guard satisfiability formally and model check properties in nuXmv.

To define custom logic, write a lightweight 1-line struct:

```cpp
struct IsArmedGuard { bool operator()(const InPorts& in) const noexcept { return in.armed; } };
```

---

### Q5: How do Timers work when state changes before timeout?

In asynchronous execution ([`fsm::thread_safe_fsm`](thread_safe_fsm.md)), **`post_state_timeout(event, duration)`** automatically captures the active state at registration time:

- If an external event causes the state machine to transition before the timer expires, the obsolete timeout is **silently discarded with zero side-effects** when popped from the priority queue.

---

### Q6: In a Pure Logic / Stateless state machine, do I ever need to call `step()`?

**In 99% of cases, NO.**

A pure logic or stateless state machine (e.g. protocol parser, UI navigation, turn-based game loop) is purely event-driven: it only reacts to explicit events via `sm.dispatch(Event{})`.

Calling `step()` is only necessary in the rare case where your model defines **spontaneous / anonymous sequence transitions** (transitions without an `on Event` trigger) or discrete cycle dwell timers (`in_state_for<Ticks>`).

---

### Q7: When should I use `--target c99` vs `--c-abi`?

- Use **`--target c99`** when your target toolchain is **C-only** (no C++ compiler, no `libstdc++`, strict `-std=c99 -pedantic` MCU firmware). It generates standalone `<stem>.h` + `<stem>.c` directly from lowered `FsmIr` (`TargetCapabilities::c99_baremetal()`). See [Native Pure-C99 Backend](c99_backend.md).
- Use **`--target cpp --c-abi`** when you want to keep the full C++17 runtime (or existing C++17 service implementations) while exposing an `extern "C"` zero-allocation FFI handle to C, Rust, or Python callers. See [Split Interfaces & C99 FFI Bridge](c_abi_and_split_interfaces.md).

---

### Q8: Why does my generated Pure-C99 struct contain `uint8_t _reserved;`?

ISO C99 strictly forbids empty `struct` definitions (`struct foo {};` is a constraint violation under `-pedantic -Werror`). Whenever a model has zero `InPorts`, zero `OutPorts`, or zero `Registers`, `C99Generator` emits a 1-byte `uint8_t _reserved;` placeholder so the generated header compiles cleanly under `-std=c99 -Wall -Wextra -Werror -pedantic`.
