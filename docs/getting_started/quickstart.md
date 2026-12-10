# Quickstart Tutorial

This tutorial walks through creating a complete, production-ready aerospace sub-system state machine from scratch, verifying its safety properties, and embedding it in C++ using **`fsmc`**.

---

## Scenario: Autonomous UAV Flight Controller

We will model a flight mission state machine with three operating modes:

1. **Preflight**: Sensor calibration and motor arming.
2. **Navigating**: Waypoint navigation with emergency low-battery fail-safe return.
3. **Landed**: Final disarm and shutdown.

---

## Step 1: Author the State Machine Model

Choose your preferred modeling syntax to define the UAV state machine with typed I/O ports and internal registers:

=== "OMG SysML v2 (`uav_mission.sysml`)"
    ```sysml
    package UavMissionSystem {
        private import ScalarValues::*;

        item def CalibrationOk;
        item def TakeoffCmd;
        item def AreaReached;
        item def LowBatteryEvent;
        item def ResumeMissionCmd;
        item def TouchdownEvent;
        item def ShutdownCmd;

        state def UavMissionStatechart {
            in isGpsLocked : Boolean;
            in batteryLevel : Real { assert constraint { batteryLevel >= 0.0 and batteryLevel <= 100.0 } }
            out waypointReached : Boolean;
            attribute cycleCounter : Integer = 0;

            entry; then SensorCalib;

            state SensorCalib {
                transition cal first SensorCalib accept CalibrationOk then SystemReady;
            }
            state SystemReady {
                transition takeoff first SystemReady accept TakeoffCmd if isGpsLocked then WaypointNav;
            }
            state WaypointNav {
                transition wp first WaypointNav accept AreaReached do action { assign waypointReached := true; } then HoverPause;
                transition low1 first WaypointNav accept LowBatteryEvent if batteryLevel < 20.0 then ReturnToHome;
            }
            state HoverPause {
                transition res first HoverPause accept ResumeMissionCmd then WaypointNav;
                transition low2 first HoverPause accept LowBatteryEvent if batteryLevel < 20.0 then ReturnToHome;
            }
            state ReturnToHome {
                transition td first ReturnToHome accept TouchdownEvent then Landed;
            }
            state Landed {
                transition sd first Landed accept ShutdownCmd then FinalShutdown;
            }
            state FinalShutdown;
        }
    }
    ```

=== "PlantUML (`uav_mission.puml`)"
    ```plantuml
    @startuml
    [*] --> SensorCalib

    SensorCalib --> SystemReady : CalibrationOk
    SystemReady --> WaypointNav : TakeoffCmd [in.isGpsLocked]
    
    WaypointNav --> HoverPause : AreaReached / out.waypointReached=true
    WaypointNav --> ReturnToHome : LowBatteryEvent [in.batteryLevel < 20.0]
    
    HoverPause --> WaypointNav : ResumeMissionCmd
    HoverPause --> ReturnToHome : LowBatteryEvent [in.batteryLevel < 20.0]
    
    ReturnToHome --> Landed : TouchdownEvent
    Landed --> [*] : ShutdownCmd
    @enduml
    ```

---

## Step 2: Validate and Formally Verify the State Machine

First run the fast check. It validates the model and confirms it can be lowered for the target backend, without writing any file (add `-t c99` to check the bare-metal C99 backend):

```bash
fsmc -i uav_mission.sysml --check
```

Then run the full verification with `--verify` (`-V`): middle-end passes for deadlock detection, choice completeness, interval domain analysis and LTL/CTL properties:

```bash
fsmc -i uav_mission.sysml --verify
```

Expected output:
```text
============================================================================
 Formal Model Verification Report: UavMissionStatechart
============================================================================
 Input File:       uav_mission.sysml
 States:           7
 Total Events:     7
 Transitions:      8
 Choice Nodes:     0
 Deferred Triggers:0
----------------------------------------------------------------------------
 Diagnostics:
  (No warnings or errors detected. Model is formally sound!)
----------------------------------------------------------------------------
 Verification Status: PASSED (Model Sound & Properties Verified)
============================================================================
```

---

## Step 3: Generate Code (C++17 or Pure-C99)

Choose your target. `-o <file>` writes a single file; `-d <dir>` writes a set of files.

=== "C++17"
    Compile the verified model into a self-contained, zero-allocation C++17+ header inside namespace `avionics`:

    ```bash
    fsmc -i uav_mission.sysml -o uav_mission_fsm.hpp --target cpp --namespace avionics --name UavMissionFSM
    ```

    Prefer split headers (`gen/uav_mission_ports.hpp` + `gen/uav_mission_fsm.hpp`) so hardware drivers only include the ports header:

    ```bash
    fsmc -i uav_mission.sysml -d gen --stem uav_mission --layout split --namespace avionics --name UavMissionFSM
    ```

=== "Pure-C99"
    Compile to native ISO C99 for a C-only toolchain (no C++ compiler or runtime needed). Multi-file output requires `-d`:

    ```bash
    fsmc -i uav_mission.sysml -t c99 -d gen --stem uav_mission
    # -> gen/uav_mission.h + gen/uav_mission.c
    ```

!!! tip "Compiling From Visual Diagrams"
    If you chose `uav_mission.puml` instead of SysML v2, add `--allow-diagram` to permit C++ code generation from a visual diagram format.

---

## Step 4: Write the Application

=== "C++17"
    Create `main.cpp`:

    ```cpp
    #include "uav_mission_fsm.hpp"
    #include <cassert>
    #include <iostream>

    int main() {
        using namespace avionics;

        // 1. Initialize internal registers and state machine
        UavMissionFSMRegisters reg{0};
        UavMissionFSM fsm(reg);

        // 2. Setup I/O port structures
        UavMissionFSMInPorts in;
        in.batteryLevel = 98.5;
        in.isGpsLocked = true;
        UavMissionFSMOutPorts out;

        assert(in.validate_contracts());
        std::cout << "Current State: " << fsm.current_state_name() << "\n";
        // Output: SensorCalib

        // 3. Dispatch calibration completion event
        fsm.dispatch(CalibrationOk{}, in, out);
        std::cout << "Current State: " << fsm.current_state_name() << "\n";
        // Output: SystemReady

        // 4. Dispatch takeoff command (guard evaluated against in.isGpsLocked)
        auto result = fsm.dispatch(TakeoffCmd{}, in, out);
        if (result.is_success()) {
            std::cout << "Takeoff successful. Current State: " << fsm.current_state_name() << "\n";
            // Output: WaypointNav
        }

        // 5. Simulate battery drop in InPorts and dispatch LowBatteryEvent
        in.batteryLevel = 14.2; // Critical level (< 20.0)
        auto safe_res = fsm.dispatch(LowBatteryEvent{}, in, out);
        if (safe_res.is_success()) {
            std::cout << "Emergency fail-safe activated. Transitioned to: "
                      << fsm.current_state_name() << "\n";
            // Output: ReturnToHome
        }

        return 0;
    }
    ```

    ---

=== "Pure-C99"
    Create `main.c`. Function names derive from the model name (`UavMissionStatechart` becomes the `uav_mission_statechart_` prefix); ports are plain structs and every call returns a status code:

    ```c
    #include <assert.h>
    #include <stdio.h>
    #include <string.h>

    #include "uav_mission.h"

    int main(void) {
        uav_mission_statechart_fsm_t fsm;
        uav_mission_statechart_in_ports_t in;
        uav_mission_statechart_out_ports_t out;

        memset(&in, 0, sizeof(in));
        memset(&out, 0, sizeof(out));
        in.batteryLevel = 98.5f;
        in.isGpsLocked = true;

        uav_mission_statechart_init(&fsm);
        assert(uav_mission_statechart_current_state(&fsm) == UAV_MISSION_STATECHART_STATE_SENSOR_CALIB);

        uav_mission_statechart_dispatch_calibration_ok(&fsm, &in, &out);
        assert(uav_mission_statechart_current_state(&fsm) == UAV_MISSION_STATECHART_STATE_SYSTEM_READY);

        /* Guard reads in.isGpsLocked */
        assert(uav_mission_statechart_dispatch_takeoff_cmd(&fsm, &in, &out) == UAV_MISSION_STATECHART_STATUS_OK);
        assert(uav_mission_statechart_current_state(&fsm) == UAV_MISSION_STATECHART_STATE_WAYPOINT_NAV);

        in.batteryLevel = 14.2f; /* critical (< 20.0) */
        uav_mission_statechart_dispatch_low_battery_event(&fsm, &in, &out);
        assert(uav_mission_statechart_current_state(&fsm) == UAV_MISSION_STATECHART_STATE_RETURN_TO_HOME);

        printf("Final state: %s\n", uav_mission_statechart_state_name(uav_mission_statechart_current_state(&fsm)));
        uav_mission_statechart_destroy(&fsm);
        return 0;
    }
    ```

---

## Step 5: Compile and Run

=== "C++17"
    ```bash
    g++ -std=c++17 main.cpp -o uav_app -Wall -Wextra -Werror -pedantic -pthread
    ./uav_app
    ```

=== "Pure-C99"
    ```bash
    cc -std=c99 -Wall -Wextra -Werror -pedantic -Igen main.c gen/uav_mission.c -o uav_app
    ./uav_app
    ```

Output:
```text
Current State: SensorCalib
Current State: SystemReady
Takeoff successful. Current State: WaypointNav
Emergency fail-safe activated. Transitioned to: ReturnToHome
```

Next: automate generation with [CMake integration](integration_guide.md), explore the [Native Pure-C99 Backend](../runtime_api/c99_backend.md) and the [tutorials](../tutorials/index.md). The planned Rust (`no_std`) target is described in the [Multi-Target Roadmap](../runtime_api/multi_target_roadmap.md).
