# Step 9: Bare-Metal Pure-C99 & Multi-FSM SysML v2 Systems

In [Step 8](08_modular_toolchain_and_c_abi.md), we wrapped a C++17 state machine behind a C99 ABI bridge (`--c-abi`). Many safety-critical microcontrollers (8/16/32-bit automotive, avionics, and industrial MCUs), however, ship with **C-only toolchains** where no C++ compiler or standard library is permitted.

In this tutorial—mirroring runnable showcases [`examples/08_baremetal_c99_controller/`](https://github.com/simoneCavalleri/fsmc/tree/main/examples/08_baremetal_c99_controller) and [`examples/09_sysmlv2_multi_fsm_system/`](https://github.com/simoneCavalleri/fsmc/tree/main/examples/09_sysmlv2_multi_fsm_system)—you will:

1. Model a multi-machine OMG SysML v2.0 thermal subsystem with shared protocol imports (`private import`) and conjugated ports (`~PortDef`).
2. Inspect and validate all machines in the workspace using `--list-machines`, `--check`, and `--verify`.
3. Generate **100% Native ISO C99** (`--target c99`) for all machines at once using `-d` and `--all-machines`.
4. Drive a deterministic, zero-heap C99 control loop with `services_t` callbacks, static `outbox` event routing, and FNV-1a checksummed binary snapshots.

---

## 1. Multi-File SysML v2.0 Subsystem Model

Create two standard SysML v2.0 files: a shared protocol package (`shared_protocol.sysml`) and the subsystem containing two communicating state machines (`thermal_subsystem.sysml`).

### `shared_protocol.sysml`

```sysml
package SharedThermalProtocol {
    private import ScalarValues::*;

    item def EvSample;
    item def EvCoolComplete;

    item def EvOverTemp {
        attribute peak_temp : Integer;
    }

    port def ThermalAlertPort {
        out item over_temp : EvOverTemp;
    }
}
```

### `thermal_subsystem.sysml`

Notice how `SensorMonitorFsm` binds `ThermalAlertPort` (sending `EvOverTemp`), while `CoolingActuatorFsm` binds the conjugated `~ThermalAlertPort` (receiving `EvOverTemp`):

```sysml
package ThermalSubsystem {
    private import ScalarValues::*;
    private import SharedThermalProtocol::*;

    state def SensorMonitorFsm {
        in sensor_temp_c : Integer;
        out temp_c : Integer;
        ref port link : ThermalAlertPort;
        attribute alerts_sent : Integer := 0;

        entry; then Monitoring;

        state Monitoring;
        state OverTempLatched;

        transition t_trip
            first Monitoring
            accept EvSample
            if sensor_temp_c >= 85
            do action EmitAlert {
                assign temp_c := sensor_temp_c;
                assign alerts_sent := alerts_sent + 1;
                item msg : EvOverTemp {
                    attribute :>> peak_temp = sensor_temp_c;
                }
                send msg via link;
            }
            then OverTempLatched;

        transition t_clear
            first OverTempLatched
            accept EvSample
            if sensor_temp_c < 75
            do action ClearTemp {
                assign temp_c := sensor_temp_c;
            }
            then Monitoring;
    }

    state def CoolingActuatorFsm {
        in temp_c : Integer;
        out fan_pwm : Integer;
        ref port link : ~ThermalAlertPort;
        attribute last_peak_temp : Integer := 0;

        entry; then Standby;

        state Standby;
        state ActiveCooling;

        transition t_engage
            first Standby
            accept cmd : EvOverTemp
            do action StartFan {
                assign last_peak_temp := cmd.peak_temp;
                assign fan_pwm := 100;
            }
            then ActiveCooling;

        transition t_stop
            first ActiveCooling
            accept EvCoolComplete
            do action StopFan {
                assign fan_pwm := 0;
            }
            then Standby;
    }
}
```

---

## 2. Discover, Check & Formally Verify

Before generating code, query the machines inside the SysML v2 package and validate C99 bare-metal compatibility:

```bash
# 1. Discover all 'state def' machines in JSON format (for build scripts or IDEs)
fsmc -i thermal_subsystem.sysml -I . --list-machines=json

# 2. Fast static + C99 bare-metal lowering check (verifies imports, types, and lowering without writing files)
fsmc -i thermal_subsystem.sysml -I . --state-def SensorMonitorFsm --target c99 --check
fsmc -i thermal_subsystem.sysml -I . --state-def CoolingActuatorFsm --target c99 --check

# 3. Exhaustive LTL/CTL & interval verification
fsmc -i thermal_subsystem.sysml -I . --state-def SensorMonitorFsm -V
```

---

## 3. Compile to Native Pure-C99 (`--target c99`)

You can compile a specific machine with `--state-def <Name> --stem <file_stem>`, or compile every machine in the package at once with `--all-machines`:

```bash
# Option A: Compile all machines in the package in one command
fsmc -i thermal_subsystem.sysml -I . --target c99 -d gen --all-machines --manifest
# Produces in gen/:
#   sensor_monitor_fsm.h, sensor_monitor_fsm.c, sensor_monitor_fsm.manifest.json
#   cooling_actuator_fsm.h, cooling_actuator_fsm.c, cooling_actuator_fsm.manifest.json

# Option B: Compile individual machines with custom file stems and Make/Ninja depfiles
fsmc -i thermal_subsystem.sysml -I . --state-def SensorMonitorFsm \
     --target c99 -d gen --stem sensor_monitor --depfile gen/sensor_monitor.d
fsmc -i thermal_subsystem.sysml -I . --state-def CoolingActuatorFsm \
     --target c99 -d gen --stem cooling_actuator --depfile gen/cooling_actuator.d
```

!!! info "Automatic Dependency Tracking (`--depfile`)"
    The generated `.d` file lists both `thermal_subsystem.sysml` and the imported `shared_protocol.sysml`. When using `fsmc_target_sources(... TARGET c99)` in CMake with Ninja or Unix Makefiles, editing `shared_protocol.sysml` automatically rebuilds both C99 state machines!

---

## 4. Write the Pure-C99 Bare-Metal Control Loop

Create `main.c` and compile it with a **pure ISO C99 compiler** (`cc -std=c99 -Wall -Wextra -Werror -pedantic`):

```c
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cooling_actuator.h"
#include "sensor_monitor.h"

int main(void) {
    sensor_monitor_fsm_fsm_t sensor;
    cooling_actuator_fsm_fsm_t cooler;

    sensor_monitor_fsm_init(&sensor);
    cooling_actuator_fsm_init(&cooler);

    /* Cycle 1: Over-temperature (92 C) -> Sensor latches and emits EvOverTemp(92) into static outbox */
    sensor_monitor_fsm_in_ports_t s_in = { 0 };
    sensor_monitor_fsm_out_ports_t s_out = { 0 };
    cooling_actuator_fsm_in_ports_t c_in = { 0 };
    cooling_actuator_fsm_out_ports_t c_out = { 0 };

    s_in.sensor_temp_c = 92;
    assert(sensor_monitor_fsm_dispatch_ev_sample(&sensor, &s_in, &s_out) == SENSOR_MONITOR_FSM_STATUS_OK);
    assert(sensor_monitor_fsm_current_state(&sensor) == SENSOR_MONITOR_FSM_STATE_OVER_TEMP_LATCHED);
    assert(s_out.outbox_count == 1U);
    assert(s_out.outbox[0].tag == SENSOR_MONITOR_FSM_OUT_EV_OVER_TEMP);

    /* Deterministic zero-heap bus routing: forward Sensor outbox -> Cooler */
    c_in.temp_c = s_out.temp_c;
    for (size_t i = 0U; i < s_out.outbox_count; ++i) {
        if (s_out.outbox[i].tag == SENSOR_MONITOR_FSM_OUT_EV_OVER_TEMP) {
            cooling_actuator_fsm_dispatch_ev_over_temp(
                &cooler,
                s_out.outbox[i].ev_over_temp.peak_temp,
                &c_in, &c_out);
        }
    }

    assert(cooling_actuator_fsm_current_state(&cooler) == COOLING_ACTUATOR_FSM_STATE_ACTIVE_COOLING);
    assert(c_out.fan_pwm == 100);

    /* Checkpoint Cooler state into a stack buffer with 32-bit FNV-1a integrity protection */
    uint8_t snap[128];
    size_t written = 0U, read_sz = 0U;
    assert(cooling_actuator_fsm_save_snapshot(&cooler, snap, sizeof(snap), &written));

    /* Cycle 2: Cool complete -> Standby, then restore snapshot back to ActiveCooling */
    cooling_actuator_fsm_dispatch_ev_cool_complete(&cooler, &c_in, &c_out);
    assert(cooling_actuator_fsm_current_state(&cooler) == COOLING_ACTUATOR_FSM_STATE_STANDBY);

    assert(cooling_actuator_fsm_restore_snapshot(&cooler, snap, written, &read_sz));
    assert(cooling_actuator_fsm_current_state(&cooler) == COOLING_ACTUATOR_FSM_STATE_ACTIVE_COOLING);

    printf("Multi-FSM Pure-C99 subsystem verified (SHA-256: %.12s...)\n",
           sensor_monitor_fsm_ir_sha256());
    return 0;
}
```

Compile and run with any C99 compiler—no `g++`, no `libstdc++`, and zero dynamic allocations:

```bash
cc -std=c99 -Wall -Wextra -Werror -pedantic -Igen \
   main.c gen/sensor_monitor.c gen/cooling_actuator.c -o thermal_app
./thermal_app
```

---

## 5. CMake Integration for Pure-C99 Targets

In CMake, pass `TARGET c99` (and optional `STATE_DEF` / `IMPORT_DIRS`) to `fsmc_target_sources`:

```cmake
add_executable(thermal_app main.c)
set_target_properties(thermal_app PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    LINKER_LANGUAGE C
)

fsmc_target_sources(thermal_app
    DIAGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/thermal_subsystem.sysml
    IMPORT_DIRS ${CMAKE_CURRENT_SOURCE_DIR}
    STATE_DEF SensorMonitorFsm
    OUTPUT_STEM sensor_monitor
    TARGET c99
)

fsmc_target_sources(thermal_app
    DIAGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/thermal_subsystem.sysml
    IMPORT_DIRS ${CMAKE_CURRENT_SOURCE_DIR}
    STATE_DEF CoolingActuatorFsm
    OUTPUT_STEM cooling_actuator
    TARGET c99
)
```

---

## Summary & Next Steps

- **Full Pure-C99 API Reference**: See [Native Pure-C99 Backend (`--target c99`)](../runtime_api/c99_backend.md) for all generated structs, deferred queues, `services_t` callbacks, and lowering passes.
- **Mixed C++17 / C99 FFI**: See [Step 8: Modular Toolchain & C99 ABI](08_modular_toolchain_and_c_abi.md) when combining C++17 services with external C/Rust/Python callers via `--c-abi`.
