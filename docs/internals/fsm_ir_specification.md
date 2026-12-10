# Formal Intermediate Representation (`FsmIr`) Specification

This document provides the formal specification of the **`FsmIr` (Finite State Machine Intermediate Representation)** in `fsmc`. `FsmIr` is the unified, strongly-typed directed graph and semantic model that sits at the center of the compiler pipeline:

```
[ Frontend Parsers ] ──▶  FsmIr  ──▶ [ PassManager ] ──▶ [ Codegen Backends & Serializers ]
(SysML v2, Cameo XMI,     (AST)      (34 Registered      (C++17+, Pure-C99, JSON, SysML v2,
 SCXML, Stateflow XML,                Passes)             Cameo, SCXML, Stateflow, SMV,
 PlantUML, Mermaid, DOT,                                  Mermaid, PlantUML, DOT, RTM)
 JSON, nuXmv SMV)
```

---

## 1. Core Schema & AST Data Structures

`FsmIr` represents hierarchical statecharts according to the **OMG UML 2.5**, **OMG SysML v2**, and **W3C SCXML** statechart specifications, extended with support for **Extended Finite State Machines (EFSM)** and **Formal Verification Properties (LTL/CTL)**.

### 1.1 Modular Architecture & `FsmIr` Root Container

The IR subsystem is organized in modular, single-responsibility header files under `include/fsm/ir/`:

| Module Header | Description |
| :--- | :--- |
| [`deterministic_id.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/deterministic_id.hpp) | Deterministic 64-bit FNV-1a canonical ID generator (`compute_deterministic_id`). |
| [`state_kind.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/state_kind.hpp) | `StateKind` structural classification enum and string serializers. |
| [`transition_edge_kind.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/transition_edge_kind.hpp) | `TransitionEdgeKind` edge semantics (`External`, `Internal`, `Local`). |
| [`port_definition.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/port_definition.hpp) | Typed MBSE input/output ports (`PortDefinition`, `PortDirection`, `min_value`, `max_value`, constraints). |
| [`signal_definition.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/signal_definition.hpp) | Typed signals, payload attributes (`SignalAttribute`), and predicate validators. |
| [`variable_definition.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/variable_definition.hpp) | State variables (`VariableDefinition`) with `physical_unit`, `VariableTypeKind`, and SMT domains. |
| [`enum_definition.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/enum_definition.hpp) | User-defined enumerations (`EnumDefinition`, `EnumLiteral`) with optional integer values. |
| [`struct_definition.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/struct_definition.hpp) | User-defined compound structures (`StructDefinition`, `StructField`) for typed ports and registers. |
| [`type_definition.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/type_definition.hpp) | Compound user-defined types metamodel (`TypeDefinition`, `TypeKind`: `Enum`, `Struct`, `Alias`). |
| [`data_type.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/data_type.hpp) | Primitive, array, and structured type system (`DataType`, `PrimitiveTypeKind`). |
| [`clock_definition.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/clock_definition.hpp) | Clock definitions and state permanence time limits (`ClockDefinition`, `TimeInvariant`). |
| [`concurrency_semantics.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/concurrency_semantics.hpp) | Concurrency semantics metadata (`ConcurrencySemantics`, `DispatchModel`, `OrthogonalConflictModel`). |
| [`expression.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/expression.hpp) | Algebraic expression AST metamodel (`ExpressionAstNode`, `ExpressionKind`, `ExpressionOp`). |
| [`action.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/action.hpp) | Action invocation signatures (`ActionSignature`), assignment operators (`AssignmentOp`), and algebraic assignments. |
| [`guard.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/guard.hpp) | Composable boolean guard AST trees (`GuardAstNode`, `GuardOp`). |
| [`formal_property.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/formal_property.hpp) | Temporal logic AST (`PropertyAstNode`, `TemporalOp`, `FormalProperty`). |
| [`trigger.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/trigger.hpp) | Strongly-typed `SignalTrigger`, `TimeTrigger` (after/every with units), `AnonymousTrigger`. |
| [`region.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/region.hpp) | Orthogonal regions (`OrthogonalRegion`) and submachine references (`SubmachineRef`). |
| [`state_node.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/state_node.hpp) | Hierarchical state graph node (`StateNode`). |
| [`transition_edge.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/transition_edge.hpp) | Directed transition edge representation (`TransitionEdge`). |
| [`event_model.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/event_model.hpp) | Event models and choice pseudostates (`ChoiceNodeModel`). |
| [`fsm_graph_ops.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/fsm_graph_ops.hpp) | Graph utility algorithms, topological sort, and cycle detection. |
| [`fsm_ir.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/fsm_ir.hpp) | Root `FsmIr` container, type lookup API, semantic validator, and canonicalizer. |
| [`fsm_ir_serializer.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/fsm_ir_serializer.hpp) | Canonical JSON schema exporter and serializer (`fsm::ir::FsmIrSerializer`). |
| [`fsm_ir_deserializer.hpp`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/fsm_ir_deserializer.hpp) | Canonical JSON schema parser and deserializer (`fsm::ir::FsmIrDeserializer`). |

#### `FsmIr` Root Schema:

| Field | Type | Description |
| :--- | :--- | :--- |
| `id` | `std::string` | Unique deterministic identifier for the state machine. |
| `name` | `std::string` | Canonical name of the state machine class. |
| `package` | `std::string` | Backend-agnostic package / namespace identifier (e.g. `"avionics.guidance"`). |
| `initial_state_id` / `initial_state` | `std::string` | Deterministic identifier and unqualified name of the root initial state. |
| `concurrency` / `execution_semantics` | `ConcurrencySemantics`, `ExecutionSemantics` | Mathematical dispatch, orthogonal conflict, and preemption semantics. |
| `satisfies_reqs` | `std::vector<std::string>` | Model-level requirement traceability identifiers. |
| `states` | `std::vector<StateNode>` | Ordered collection of all state nodes in the graph. |
| `transitions` | `std::vector<TransitionEdge>` | Ordered collection of all directed transition edges. |
| `ports` | `std::vector<PortDefinition>` | Typed `InPorts` / `OutPorts` with formal domain range contracts (`min_value`, `max_value`, `constraint`). |
| `signals` | `std::vector<SignalDefinition>` | Canonical source of truth for all events and typed signals (`SignalDefinition`). |
| `clocks` | `std::vector<ClockDefinition>` | Timed Automata continuous clocks. |
| `variables` | `std::vector<VariableDefinition>` | State variables (internal `Registers`) with types, units, initial values, and SMT bounds (EFSM). |
| `custom_types` | `std::vector<TypeDefinition>` | Canonical source of truth for user-defined compound types (`Enum`, `Struct`, `Alias`). |
| `attributes` | `std::unordered_map<std::string, std::string>` | Extensible metadata key-value pairs (e.g., standard, version, domain-specific annotations). |
| `properties` | `std::vector<FormalProperty>` | Formal temporal logic properties (LTL/CTL, Invariants, Safety/Liveness). |
| `guards` | `std::vector<GuardModel>` | Guard predicate identifiers synthesized from transition conditions. |
| `actions` | `std::vector<ActionModel>` | Action routine identifiers synthesized from transitions and state entry/exit actions. |
| `choice_nodes` | `std::vector<ChoiceNodeModel>` | Dynamic choice pseudostate descriptors. |
| `bindings` | `std::vector<BindingConnector>` | Structural port and signal connectors (SysML v2 `bind` / `connect`). |

---

### 1.2 `StateNode`
Represents atomic states, composite hierarchical states, orthogonal regions, pseudostates, and sub-machine statecharts:

| Field | Type | Description |
| :--- | :--- | :--- |
| `id` | `std::string` | Deterministic FNV-1a 64-bit unique hash. |
| `name` | `std::string` | Local state identifier (e.g., `"Manual"`). |
| `fqn` | `std::string` | Fully qualified hierarchical path (e.g., `"Operating.Running.Manual"`). |
| `kind` | `StateKind` | Structural classification: `Atomic`, `Composite`, `Parallel`, `Initial`, `Final`, `ShallowHistory`, `DeepHistory`, `Choice`, `Junction`, `Fork`, `Join`. |
| `parent_state` | `std::string` | Immediate parent state name (or empty if top-level). |
| `parent_id` | `std::optional<std::string>` | Deterministic ID of the parent state node. |
| `children_ids` | `std::vector<std::string>` | List of child state deterministic IDs for composite states. |
| `orthogonal_regions` | `std::vector<OrthogonalRegion>` | Parallel sub-regions for `Parallel` orthogonal states. |
| `submachine` | `std::optional<SubmachineRef>` | Reusable external sub-machine statechart invocation and port mappings. |
| `is_composite` | `bool` | Flag indicating whether this state contains nested sub-states. |
| `initial_sub_state` | `std::string` | Default sub-state entered when this composite state is entered. |
| `has_history` | `bool` | Shallow history restoration enabled (`[H]`). |
| `has_deep_history` | `bool` | Deep history restoration enabled (`[H*]`). |
| `entry_actions` / `exit_actions` | `std::vector<ActionSignature>` | Ordered sequence of entry and exit action invocations. |
| `outgoing_transitions` | `std::vector<uint32_t>` | Contiguous indices into `FsmIr::transitions` for $O(1)$ graph traversal. |
| `incoming_transitions` | `std::vector<uint32_t>` | Contiguous indices into `FsmIr::transitions` for $O(1)$ graph traversal. |
| `do_activity` | `std::optional<std::string>` | Asynchronous background worker or coroutine. |
| `deferred_events` | `std::vector<std::string>` | List of event types deferred while active in this state. |
| `traceability_reqs` | `std::vector<std::string>` | Requirements satisfied by this state (e.g. `["REQ-SAFETY-01"]`). |
| `description` | `std::string` | Documentation comments or human-readable description. |

---

### 1.3 `TransitionEdge` & Structured Triggers
Represents a directed transition between states or pseudostates, with full support for Fork/Join synchronization:

| Field | Type | Description |
| :--- | :--- | :--- |
| `id` | `std::string` | Deterministic FNV-1a unique hash computed over source, target, trigger, and guard. |
| `source` / `target` | `std::string` | Source and target state names (`source_id` / `target_id` hold deterministic IDs). |
| `source_ids` / `target_ids` | `std::vector<std::string>` | Multi-source endpoints for **Join** and multi-target endpoints for **Fork** synchronization. |
| `clock_resets` | `std::vector<std::string>` | Timed Automata clocks reset when the transition fires. |
| `event` | `std::string` | Triggering event name (or empty for anonymous transitions). |
| `trigger` | `TriggerVariant` | Type-safe variant: `SignalTrigger`, `TimeTrigger`, `AnonymousTrigger`. |
| `guard` / `guard_ast` | `std::optional<std::string>`, `std::optional<GuardAstNode>` | Raw guard string and structured boolean AST representation (`AND`, `OR`, `NOT`). |
| `condition_action` | `std::optional<ActionSignature>` | Immediate condition action (`[guard] / { cond_act }`). |
| `transition_action` | `std::optional<ActionSignature>` | Transition effect action executed during state exit/entry. |
| `kind` | `TransitionEdgeKind` | `External` (default lifecycle), `Internal` (in-place execution), `Local`. |
| `priority` | `std::uint32_t` | Evaluation precedence contract (`1 = Highest, 2 = Next, ..., 0 = Default`). |
| `target_is_history` / `target_is_deep_history` | `bool` | Target is shallow `[H]` or deep `[H*]` history. |
| `traceability_reqs` | `std::vector<std::string>` | Requirement traceability tags linked to this edge. |

#### Structured Trigger Types (`trigger.hpp`):
1. **`SignalTrigger`**:
   - `name`: Signal event identifier (e.g. `"ConnectCmd"`).
   - `parameters`: `std::vector<SignalParameter>` with typed arguments.
   - `payload_binding`: Context argument variable binding.
2. **`TimeTrigger`**:
   - `kind`: `TimeTriggerKind::After` (single-shot timeout) or `TimeTriggerKind::Every` (periodic timer).
   - `duration_value`: Numeric value (e.g. `500.0`).
   - `unit`: `TimeUnit::Milliseconds`, `Seconds`, `Minutes`, `Hours`, `Microseconds`.
   - `duration_ms()`: Helper returning duration converted to milliseconds.
   - `dynamic_expression`: Optional dynamic timeout formula (e.g. `"timeout_val + 10"`).
3. **`AnonymousTrigger`**:
   - `is_completion`: `true` for standard completion transitions evaluated upon state entry completion.

---

### 1.4 `PortDefinition` & MBSE Domain Contracts (`port_definition.hpp`)

`PortDefinition` represents typed input and output ports conforming to OMG SysML v2 and MBSE specifications:

```cpp
enum class PortDirection : std::uint8_t { In, Out, InOut };

struct PortDefinition {
    std::string name;
    DataType type{PrimitiveTypeKind::Float32};
    PortDirection direction{PortDirection::In};
    std::optional<double> min_value;   // Lower range contract bound
    std::optional<double> max_value;   // Upper range contract bound
    std::string constraint;            // Formal assert constraint (e.g. "self >= 0.0 and self <= 100.0")
    std::string default_value;
    std::optional<std::string> physical_unit;
    std::string description;
};
```

#### MBSE 4-Domain Mapping:
- **`direction == PortDirection::In`**: Mapped to the read-only `InPorts` domain structure with contract assertion verification (`validate_contracts()`).
- **`direction == PortDirection::Out`**: Mapped to the single-assignment `OutPorts` domain structure.

---

### 1.5 `FormalProperty` & Temporal Logic AST (LTL / CTL)
Enables formal verification via the built-in model checker and external symbolic verification suites (nuXmv / SMV):

```cpp
enum class TemporalOp : std::uint8_t {
    Atom, Globally, Finally, Next, Until, Release, Implies, Equivalent, And, Or, Not,
    EX, AX, EF, AF, EG, AG, EU, AU
};

struct PropertyAstNode {
    TemporalOp op{TemporalOp::Atom};
    std::string atom;
    std::vector<PropertyAstNode> children;
};

struct FormalProperty {
    std::string id;
    std::string name;
    std::string description;
    PropertyKind kind{PropertyKind::Safety}; // Safety, Liveness, Invariant, Reachability, DeadlockFreedom
    std::string raw_formula;                 // e.g. "G (LowBattery -> F (SafeLand))"
    std::optional<PropertyAstNode> ast;
    std::string traceability_req;
};
```

---

### 1.6 State Variables & Physical Units (`variable_definition.hpp`)
```cpp
struct VariableDefinition {
    std::string name;
    DataType type{PrimitiveTypeKind::UInt32};
    std::string initial_value{"0"};
    std::optional<std::string> physical_unit; // e.g. "[mm/s]", "[degC]"
    std::optional<int64_t> min_value;         // Bounded domain for SMT/interval verification
    std::optional<int64_t> max_value;
    std::optional<std::size_t> register_index{std::nullopt};
    std::string description;
};

struct ActionAssignment {
    std::string target_variable;                        // Target register or port (e.g. "retry_count")
    AssignmentOp op{AssignmentOp::Assign};              // =, +=, -=, *=, /=, %=, <<=, >>=, &=, |=, ^=
    std::string expression;                             // Canonical text representation (e.g. "retry_count + 1")
    std::optional<ExpressionAstNode> expr_ast;          // Structured algebraic expression AST
};
```

---

### 1.7 Structured Data Metamodels (`enum_definition.hpp` & `struct_definition.hpp`)

`fsmc` supports user-defined structured data types for ports, signals, and internal register memory:

```cpp
// include/fsm/ir/enum_definition.hpp
struct EnumLiteral {
    std::string name;
    std::optional<int64_t> value;
    std::string description;
};

struct EnumDefinition {
    std::string name;
    std::vector<EnumLiteral> literals;
    std::string description;

    [[nodiscard]] bool has_literal(std::string_view lit_name) const;
    [[nodiscard]] std::optional<int64_t> get_literal_value(std::string_view lit_name) const;
};

// include/fsm/ir/struct_definition.hpp
struct StructField {
    std::string name;
    std::string type;
    std::string default_value;
    std::optional<std::string> unit;
    std::optional<double> min_value;
    std::optional<double> max_value;
    std::string description;
};

struct StructDefinition {
    std::string name;
    std::vector<StructField> fields;
    std::string description;

    [[nodiscard]] const StructField* find_field(std::string_view field_name) const;
};
```

These definitions are preserved losslessly across all 9 supported frontends and diagram serializers, and map to clean C++17/20 `enum class` and `struct` declarations in generated code.

---

## 2. Deterministic Identifier Generation (64-Bit FNV-1a)

To guarantee order-invariant, reproducible builds and lossless round-tripping across diagram formats, `fsmc` computes deterministic 64-bit FNV-1a hashes:

### State Node Identifier
```
StateId = FNV-1a(FQN)
```
*Example*: For `Operating.Running.Manual`, `StateId` is `"id_4b8f1a23c09e88d1"`.

### Transition Edge Identifier
```
TransitionId = FNV-1a(SourceFQN -> TargetFQN : Trigger [GuardAST])
```
*Example*: For `Standby->Navigating:StartMission[HasTelemetry]`, `TransitionId` is `"id_a912cf304b7891e2"`.


---

## 3. Diagram Inline Directives (`@fsm:`)

Inline directives allow visual diagrams (`.puml`, `.mmd`, `.dot`) to declare typed ports, registers, signals, deferred events, formal temporal properties, and submachine references inside native comments:

```plantuml
@startuml
state Standby
state Navigating {
    ' @fsm:state name=Navigating do_activity="async_sensor_poll" satisfies=["REQ-NAV-01"]
    ' @fsm:defer [EmergencyHold]
    state CoarseNav
    state FineNav
}

' @fsm:signal EvTelemetry{const TelemetryPacket* ptr, uint32_t len} validator="ptr != nullptr && len > 0"

Standby --> Navigating : StartMission [HasTelemetry] / ArmNav
@enduml
```

For the complete normative reference of all supported `@fsm:*` directives, see [Visual Diagrams & Directives Reference](../formal_languages/diagrams.md#2-embedded-directives-fsm).

---

## 4. Canonical JSON Serialization Schema

`FsmIr` serializes directly to a canonical JSON schema via [`FsmIrSerializer`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/fsm_ir_serializer.hpp) and parses back from JSON via [`FsmIrDeserializer`](https://github.com/simoneCavalleri/fsmc/blob/main/include/fsm/ir/fsm_ir_deserializer.hpp):

```json
{
  "id": "id_3a91b2c4e",
  "name": "IndustrialController",
  "ns": "industrial",
  "initial_state_id": "Standby",
  "thread_safe": true,
  "satisfies_reqs": ["REQ-SAFETY-01", "REQ-REALTIME-02"],
  "ports": [
    {
      "name": "sensor_temp",
      "type": "float",
      "direction": "in",
      "min_value": -50.0,
      "max_value": 150.0,
      "constraint": "self >= -50.0 and self <= 150.0"
    },
    {
      "name": "heater_power",
      "type": "float",
      "direction": "out",
      "min_value": 0.0,
      "max_value": 100.0
    }
  ],
  "variables": [
    {
      "name": "retry_count",
      "type": "uint32_t",
      "initial_value": "0",
      "min_value": 0,
      "max_value": 5,
      "description": "Connection retry attempts"
    }
  ],
  "properties": [
    {
      "id": "id_7f10b2c1",
      "name": "SafeLandingOnBatteryLow",
      "kind": "Safety",
      "raw_formula": "G (LowBattery -> F (SafeLand))",
      "ast": "G (LowBattery -> F (SafeLand))",
      "traceability_req": "REQ-SAFE-09",
      "description": "Guarantees safe landing within finite steps upon low battery"
    }
  ],
  "signals": [
    {
      "name": "EvPacketRecv",
      "attributes": [{"name": "ptr", "type": "const uint8_t*", "default": ""}],
      "validators": ["len > 0", "ptr != nullptr"]
    }
  ],
  "states": [
    {
      "id": "id_10a8f9c01",
      "name": "Standby",
      "fqn": "Standby",
      "kind": "Atomic",
      "parent_id": null,
      "children_ids": [],
      "orthogonal_regions": [],
      "submachine": null,
      "deferred_events": [],
      "traceability_reqs": ["REQ-SYS-01"],
      "do_activity": null
    },
    {
      "id": "id_88e401b2a",
      "name": "Operating",
      "fqn": "Operating",
      "kind": "Parallel",
      "parent_id": null,
      "children_ids": ["id_motion", "id_diag"],
      "orthogonal_regions": [
        {
          "id": "reg_motion",
          "name": "MotionRegion",
          "initial_state_id": "Manual",
          "state_ids": ["Manual", "Auto"]
        }
      ],
      "submachine": null,
      "deferred_events": [],
      "traceability_reqs": ["REQ-SAFETY-01"],
      "do_activity": "async_sensor_poll"
    }
  ],
  "transitions": [
    {
      "id": "id_f9104ac9",
      "source_id": "Standby",
      "target_id": "Operating",
      "source_ids": ["Standby"],
      "target_ids": ["Operating"],
      "kind": "External",
      "trigger": "StartCmd",
      "guard_ast": "SafetyOk && !EStop",
      "action_sig": "ctx.on_start(payload)",
      "assignments": [
        {"variable": "retry_count", "expression": "retry_count + 1"}
      ]
    }
  ]
}
```

---

## 5. Lossless Round-Trip Guarantee

```
SysML v2 --(parse)--> FsmIr --(serialize)--> PlantUML --(parse)--> FsmIr --(serialize)--> Mermaid
```

All structural hierarchies, orthogonal regions, guard boolean trees, formal verification properties, EFSM variables, and traceability requirements are preserved without loss of semantic precision.

---

## 6. Modular Toolchain Contracts

`FsmIr` defines explicit, versioned, fail-closed JSON contracts designed for composable MBSE toolchains—allowing external SysML parsers, math/HAL libraries, multi-FSM orchestrators, CI pipelines, and automated tooling to interoperate without coupling to internal compiler APIs:

- **Canonical `ir-json` Schema (`schemas/fsm_ir.schema.json`)**: Versioned with `"ir_schema_version": "1.0"`, ingested directly via `fsmc -f ir-json` (or `.ir.json` extension) and validated by the mandatory `verify-ir-integrity` pass (`E_IR_ROOT`, `E_IR_DUP_ID`, `E_IR_HIERARCHY`, `E_IR_DANGLING_REF`, `E_IR_TYPE_MISMATCH`). Preserves `source_line` on states and transitions.
- **Language-Agnostic External Type References (`external_ref`)**: `TypeDefinition` supports `"external_ref": { "module": "shared_types", "symbol": "shared.BatteryStatus" }`, lowered by the C++ backend into `#include "shared_types.hpp"` and `using BatteryStatus = ::shared::BatteryStatus;` inside `*_ports.hpp`.
- **Explicit Typed Services (`services` + `ActionCallOp::result_target`)**: Declares typed service signatures (`name`, `params`, `return_type`, `pure`, `noexcept`) verified at compile time via C++17 expression-SFINAE (`<Model>ServicesContract<Srv>`) and exposed as C99 function pointers (`<prefix>_services_t`) under `--c-abi` and in the native Pure-C99 backend (`--target c99`).
- **System Manifest (`schemas/fsm_manifest.schema.json`)**: Emitted via `--manifest[=<file>]` containing `ir_sha256` (pure C++ FIPS 180-4 SHA-256 matching `constexpr <Model>IrSha256` in `*_fsm.hpp` and `<prefix>_ir_sha256()` in `*_c.h`), generated artifact paths, ports, registers, events, services, external types, requirements, verification summary, and static real-time `scheduling` bounds (`wcet_max_microsteps`, `max_event_queue_bound`, `zeno_free`).

## 7. Target Capabilities & Backend Lowering

`FsmIr` is target-neutral. `TargetCapabilities` (`include/fsm/ir/target_capabilities.hpp`) describes which IR constructs a backend can emit natively; the lowering pipeline rewrites everything else before code generation:

| Capability profile | Used by | Effect on the IR |
| :--- | :--- | :--- |
| C++17 runtime (default) | `--target cpp`, `--c-abi` | HFSM, history, orthogonal regions and deferred events are kept; handled by the template runtime. |
| `TargetCapabilities::c99_baremetal()` | `--target c99` (`C99Generator`) | `fork-join-lowering`, `history-lowering`, `orthogonal-product`, `choice-inlining`, `connective-junction-chaining` and `sampled-change-trigger` flatten the model; the generated `<prefix>_fsm_t` carries state, registers, timers and an optional static deferred queue. |

The same `ir_sha256` of the canonical IR is embedded in every artifact (`*.manifest.json`, `<Model>IrSha256`, `<prefix>_ir_sha256()` in both `*_c.h` and the native `<stem>.h`). The `IrSimulator`, C++17 and Pure-C99 outputs are verified step-by-step equivalent by the differential test suite.
