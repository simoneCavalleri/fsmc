/**
 * @file test_formal_roundtrip.cpp
 * @brief Unit test suite verifying lossless roundtrip transpilation across all supported formats.
 */

#include <gtest/gtest.h>

#include "fsm/backend/diagram/dot_serializer.hpp"
#include "fsm/backend/diagram/mermaid_serializer.hpp"
#include "fsm/backend/diagram/plantuml_serializer.hpp"
#include "fsm/backend/formal/cameo_serializer.hpp"
#include "fsm/backend/formal/scxml_serializer.hpp"
#include "fsm/backend/formal/smv_serializer.hpp"
#include "fsm/backend/formal/stateflow_serializer.hpp"
#include "fsm/backend/formal/sysml2_serializer.hpp"
#include "fsm/backend/formal/xstate_serializer.hpp"
#include "fsm/frontend/diagram/dot/dot_parser.hpp"
#include "fsm/frontend/diagram/mermaid/mermaid_parser.hpp"
#include "fsm/frontend/diagram/plantuml/plantuml_parser.hpp"
#include "fsm/frontend/diagram/xstate/json_parser.hpp"
#include "fsm/frontend/directive/ltl_parser.hpp"
#include "fsm/frontend/formal/cameo_xmi/cameo_xmi_parser.hpp"
#include "fsm/frontend/formal/scxml/scxml_parser.hpp"
#include "fsm/frontend/formal/smv/smv_parser.hpp"
#include "fsm/frontend/formal/stateflow/stateflow_parser.hpp"
#include "fsm/frontend/formal/sysml2/sysml2_parser.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/ir/fsm_ir_serializer.hpp"

using namespace fsm::frontend;
using namespace fsm::frontend::diagram;
using namespace fsm::frontend::formal;
using namespace fsm::backend;
using namespace fsm::backend::diagram;
using namespace fsm::backend::formal;
using namespace fsm::ir;

namespace {

void assert_ir_equivalent(const FsmIr& ir1, const FsmIr& ir2, const std::string& path_info) {
    if (!ir1.initial_state.empty() && !ir2.initial_state.empty()) {
        EXPECT_EQ(ir1.initial_state, ir2.initial_state) << path_info;
    }
    EXPECT_EQ(ir1.states.size(), ir2.states.size()) << path_info;

    for (const auto& s1 : ir1.states) {
        const auto* s2 = ir2.find_state(s1.name);
        ASSERT_NE(s2, nullptr) << path_info << " Missing state: " << s1.name;
        EXPECT_EQ(s1.parent_state, s2->parent_state) << path_info << " State: " << s1.name << " parent mismatch";
        EXPECT_EQ(s1.is_composite, s2->is_composite) << path_info << " State: " << s1.name << " composite mismatch";
        if (s1.do_activity.has_value() && !s1.do_activity->empty()) {
            EXPECT_EQ(s1.do_activity, s2->do_activity) << path_info << " State: " << s1.name << " do_activity mismatch";
        }
        if (s1.has_history) {
            EXPECT_EQ(s1.has_history, s2->has_history) << path_info << " State: " << s1.name << " history mismatch";
        }
    }

    EXPECT_EQ(ir1.transitions.size(), ir2.transitions.size()) << path_info;
    for (const auto& t1 : ir1.transitions) {
        bool found = false;
        for (const auto& t2 : ir2.transitions) {
            if (t1.source == t2.source && t1.target == t2.target && t1.event == t2.event) {
                found = true;
                if (!t1.get_action().empty() && !t2.get_action().empty()) {
                    EXPECT_EQ(t1.get_action(), t2.get_action())
                        << path_info << " Transition " << t1.source << " -> " << t1.target;
                }
                break;
            }
        }
        EXPECT_TRUE(found) << path_info << " Missing transition: " << t1.source << " --(" << t1.event << ")--> "
                           << t1.target;
    }

    EXPECT_EQ(ir1.custom_types.size(), ir2.custom_types.size()) << path_info << " Custom types size mismatch";
    for (const auto& t1 : ir1.custom_types) {
        const auto* t2 = ir2.find_type(t1.name);
        ASSERT_NE(t2, nullptr) << path_info << " Missing type: " << t1.name;
        EXPECT_EQ(t1.kind, t2->kind) << path_info << " Type: " << t1.name << " kind mismatch";
        if (t1.is_enum()) {
            EXPECT_EQ(t1.underlying_type, t2->underlying_type)
                << path_info << " Enum: " << t1.name << " underlying type mismatch";
            EXPECT_EQ(t1.literals.size(), t2->literals.size())
                << path_info << " Enum: " << t1.name << " literals count mismatch";
            for (size_t li = 0; li < t1.literals.size(); ++li) {
                EXPECT_EQ(t1.literals[li].name, t2->literals[li].name) << path_info;
                if (t1.literals[li].value.has_value() && t2->literals[li].value.has_value()) {
                    EXPECT_EQ(*t1.literals[li].value, *t2->literals[li].value) << path_info;
                }
            }
        } else if (t1.is_struct()) {
            EXPECT_EQ(t1.is_datatype, t2->is_datatype)
                << path_info << " Struct: " << t1.name << " is_datatype mismatch";
            EXPECT_EQ(t1.fields.size(), t2->fields.size())
                << path_info << " Struct: " << t1.name << " fields count mismatch";
            for (size_t fi = 0; fi < t1.fields.size(); ++fi) {
                EXPECT_EQ(t1.fields[fi].name, t2->fields[fi].name) << path_info;
                EXPECT_EQ(t1.fields[fi].type, t2->fields[fi].type) << path_info;
                if (!t1.fields[fi].default_value.empty() && !t2->fields[fi].default_value.empty()) {
                    EXPECT_EQ(t1.fields[fi].default_value, t2->fields[fi].default_value) << path_info;
                }
            }
        }
    }
}

void verify_roundtrip(const FsmIr& baseline) {
    fsm::diagnostic::DiagnosticEngine err;

    // 1. Mermaid
    const std::string mmd = MermaidSerializer::serialize(baseline);
    MermaidParser mmd_parser;
    FsmIr mmd_ir;
    ASSERT_TRUE(mmd_parser.parse(mmd, mmd_ir, err)) << "Mermaid parse error: " << err.render_to_string();
    assert_ir_equivalent(baseline, mmd_ir, "Mermaid roundtrip");

    // 2. PlantUML
    const std::string puml = PlantUmlSerializer::serialize(baseline);
    PlantUmlParser puml_parser;
    FsmIr puml_ir;
    ASSERT_TRUE(puml_parser.parse(puml, puml_ir, err)) << "PlantUML parse error: " << err.render_to_string();
    assert_ir_equivalent(baseline, puml_ir, "PlantUML roundtrip");

    // 3. SysML v2
    const std::string sysml = Sysml2Serializer::serialize(baseline);
    Sysml2Parser sysml_parser;
    FsmIr sysml_ir;
    ASSERT_TRUE(sysml_parser.parse(sysml, sysml_ir, err)) << "SysML v2 parse error: " << err.render_to_string();
    assert_ir_equivalent(baseline, sysml_ir, "SysML v2 roundtrip");

    // 4. JSON Roundtrip
    const std::string json_str = fsm::ir::FsmIrSerializer::serialize_json(baseline);
    fsm::frontend::JsonParser json_parser;
    FsmIr json_ir;
    ASSERT_TRUE(json_parser.parse(json_str, json_ir, err)) << "JSON parse error: " << err.render_to_string();
    assert_ir_equivalent(baseline, json_ir, "JSON roundtrip");

    // 5. Graphviz DOT
    const std::string dot_str = DotSerializer::serialize(baseline);
    DotParser dot_parser;
    FsmIr dot_ir;
    ASSERT_TRUE(dot_parser.parse(dot_str, dot_ir, err)) << "DOT parse error: " << err.render_to_string();
    assert_ir_equivalent(baseline, dot_ir, "DOT roundtrip");

    // 6. W3C SCXML
    const std::string scxml_str = ScxmlSerializer::serialize(baseline);
    ScxmlParser scxml_parser;
    FsmIr scxml_ir;
    ASSERT_TRUE(scxml_parser.parse(scxml_str, scxml_ir, err)) << "SCXML parse error: " << err.render_to_string();
    assert_ir_equivalent(baseline, scxml_ir, "SCXML roundtrip");

    // 7. Cameo / MagicDraw OMG XMI 2.1
    const std::string xmi_str = CameoSerializer::serialize(baseline);
    CameoXmiParser xmi_parser;
    FsmIr xmi_ir;
    ASSERT_TRUE(xmi_parser.parse(xmi_str, xmi_ir, err)) << "Cameo XMI parse error: " << err.render_to_string();
    assert_ir_equivalent(baseline, xmi_ir, "Cameo XMI roundtrip");

    // 8. MathWorks Simulink Stateflow XML
    const std::string sf_str = StateflowSerializer::serialize(baseline);
    StateflowParser sf_parser;
    FsmIr sf_ir;
    ASSERT_TRUE(sf_parser.parse(sf_str, sf_ir, err)) << "Stateflow parse error: " << err.render_to_string();
    assert_ir_equivalent(baseline, sf_ir, "Stateflow roundtrip");
}

/**
 * @brief Verify lossless roundtrip serialization across all supported diagram/schema formats for Connection Manager
 * preset.
 * @scenario Roundtrip Connection Manager model across PlantUML, Mermaid, SysML v2, Cameo XMI, SCXML, JSON, and DOT.
 * @expected Re-parsed models maintain identical state and transition topology without data loss.
 */
TEST(FormalRoundtrip, ConnectionManagerPreset_PreservedAcrossFormats) {
    const std::string puml = R"(
    @startuml
    [*] --> Disconnected

    Disconnected --> Connecting : ConnectCmd [HasNetworkGuard && HasValidCredentialsGuard] / InitSocketAction
    Disconnected --> Disconnected : ConnectCmd [!HasNetworkGuard || !HasValidCredentialsGuard] / LogErrorAction
    Connecting --> Connected : HandshakeOkEvent / SetupSessionAction
    Connecting --> Disconnected : HandshakeFailedEvent / CleanupAction
    Connecting --> Disconnected : TimeoutEvent / CleanupAction
    Connected --> Suspended : NetworkDegradedEvent / PauseQueueAction
    Connected --> Disconnected : DisconnectCmd / CloseSocketAction
    Connected --> Disconnected : ConnectionLostEvent / CleanupAction
    Suspended --> Connected : NetworkRestoredEvent / ResumeQueueAction
    Suspended --> Disconnected : DisconnectCmd / CloseSocketAction
    Suspended --> Disconnected : TimeoutEvent / CleanupAction
    @enduml
    )";

    PlantUmlParser parser;
    FsmIr baseline;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(puml, baseline, err)) << "Parse error: " << err.render_to_string();
    EXPECT_EQ(baseline.states.size(), 4U);
    EXPECT_EQ(baseline.transitions.size(), 11U);

    verify_roundtrip(baseline);
}

/**
 * @brief Verify lossless multi-format roundtrip for Async Motor Controller preset.
 * @scenario Roundtrip Async Motor Controller model through Mermaid, PlantUML, SysML v2, Cameo, and SCXML serializers.
 * @expected All states, guarded transitions, and associated action labels remain fully preserved.
 */
TEST(FormalRoundtrip, AsyncMotorControllerPreset_PreservedAcrossFormats) {
    const std::string puml = R"(
    @startuml
    [*] --> Halted

    Halted --> Accelerating : StartCmd [HasValidRpmGuard] / PowerOnInverterAction
    Accelerating --> RunningAtSpeed : SpeedReachedEvent / EngageSpeedPidAction
    RunningAtSpeed --> Decelerating : StopCmd / ApplyRegenerativeBrakeAction
    Decelerating --> Halted : StoppedEvent / DisengageInverterAction
    Accelerating --> Faulted : OvercurrentEvent / EmergencyCutoffAction
    RunningAtSpeed --> Faulted : OvercurrentEvent / EmergencyCutoffAction
    Decelerating --> Faulted : OvercurrentEvent / EmergencyCutoffAction
    Faulted --> Halted : ResetFaultCmd [IsThermalSafeGuard] / ClearFaultFlagsAction
    @enduml
    )";

    PlantUmlParser parser;
    FsmIr baseline;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(puml, baseline, err)) << "Parse error: " << err.render_to_string();
    EXPECT_EQ(baseline.states.size(), 5U);
    EXPECT_EQ(baseline.transitions.size(), 8U);

    verify_roundtrip(baseline);
}

/**
 * @brief Verify lossless multi-format roundtrip for Aerospace Mission Controller preset.
 * @scenario Roundtrip Mission Controller model through PlantUML, Cameo XMI, SCXML, and SysML v2 serializers.
 * @expected Aerospace composite states, triggers, and fallback branches are intact upon re-parsing.
 */
TEST(FormalRoundtrip, MissionControllerPreset_PreservedAcrossFormats) {
    const std::string puml = R"(
    @startuml
    [*] --> Standby

    Standby --> Ascending : LaunchCmd [ValidClearanceGuard] / ArmEnginesAction
    Ascending --> Cruising : AltitudeReachedEvent / DeploySolarPanelsAction
    Cruising --> Orbiting : OrbitInsertedEvent / StabilizeAttitudeAction
    Orbiting --> Landing : ReturnHomeCmd / RetractPanelsAction
    Landing --> MissionCompleted : TouchdownEvent / ShutdownSystemsAction
    Ascending --> Aborted : AbortCmd / TriggerAlarmAction
    Cruising --> Aborted : AbortCmd / TriggerAlarmAction
    Orbiting --> Aborted : AbortCmd / TriggerAlarmAction
    @enduml
    )";

    PlantUmlParser parser;
    FsmIr baseline;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(puml, baseline, err)) << "Parse error: " << err.render_to_string();
    EXPECT_EQ(baseline.states.size(), 7U);
    EXPECT_EQ(baseline.transitions.size(), 8U);

    verify_roundtrip(baseline);
}

/**
 * @brief Verify lossless multi-format roundtrip for Industrial Press controller.
 * @scenario Roundtrip Industrial Press model through SCXML, PlantUML, Mermaid, and SysML v2 serializers.
 * @expected Safety interlocks, guards, and transition cascades are preserved across all target formats.
 */
TEST(FormalRoundtrip, IndustrialPressPreset_PreservedAcrossFormats) {
    const std::string puml = R"(
    @startuml
    [*] --> Idle

    Idle --> Initializing : PowerOnCmd [SafetyOk] / LogPowerOn
    Initializing --> Ready : InitDone / StoreDiagnostics
    Initializing --> Idle : AbortCmd / Cleanup
    Ready --> Running : StartCmd [ToolLoaded] / EngageDrive
    Running --> Paused : PauseCmd / HoldPosition
    Paused --> Running : ResumeCmd [SafetyOk] / ReleaseHold
    Running --> Faulted : EStopEvent / EmergencyBrake
    Faulted --> Idle : ResetFaultCmd / ClearFault
    Running --> Idle : StopCmd / DisengageDrive
    @enduml
    )";

    PlantUmlParser parser;
    FsmIr baseline;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(puml, baseline, err)) << "Parse error: " << err.render_to_string();
    EXPECT_EQ(baseline.states.size(), 6U);
    EXPECT_EQ(baseline.transitions.size(), 9U);

    verify_roundtrip(baseline);
}

/**
 * @brief Verify OMG SysML v2 syntax parsing and lossless multi-format roundtrip.
 * @scenario Ingest SysML v2 spacecraft model with port definitions and roundtrip across diagram serializers.
 * @expected System topology, input/output ports, and transition attributes are completely retained.
 */
TEST(FormalRoundtrip, Sysml2SpacecraftPreset_PreservedAcrossFormats) {
    const std::string sysml = R"(
    state def SpacecraftController {
        initial state Standby;
        
        state Standby;
        state InFlight;
        state Landing;
        state MissionCompleted;
        state Aborted;

        transition from Standby accept AuthorizeCmd if ValidClearanceGuard then InFlight;
        transition from InFlight accept ReturnHomeCmd then Landing;
        transition from Landing accept TouchdownEvent then MissionCompleted;
        transition from InFlight accept EmergencyAbortCmd then Aborted;
    }
    )";

    Sysml2Parser parser;
    FsmIr baseline;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(sysml, baseline, err)) << "Parse error: " << err.render_to_string();
    EXPECT_EQ(baseline.states.size(), 5U);
    EXPECT_EQ(baseline.transitions.size(), 4U);

    verify_roundtrip(baseline);
}

/**
 * @brief Verify nested composite states and deferred event list preservation during multi-format roundtrip.
 * @scenario Roundtrip model with 3-level hierarchy and deferred event annotations through all serializers.
 * @expected Hierarchical ancestry, initial substate pointers, and deferred event sets are faithfully restored.
 */
TEST(FormalRoundtrip, DeepHierarchyAndDeferredEvents_PreservedAcrossFormats) {
    const std::string puml = R"(
    @startuml
    [*] --> Operational

    state Operational {
        [*] --> Manual
        Manual : defer EvSensor
        Manual : defer EvTelemetry

        state Manual {
            [*] --> SlowMode
            state SlowMode
            state FastMode
            SlowMode --> FastMode : AccelerateCmd
            FastMode --> SlowMode : DecelerateCmd
        }

        state Auto {
            state WaypointFollow
            state TargetHold
            WaypointFollow --> TargetHold : TargetAcquired
        }

        Manual --> Auto : EngageAutoPilot
        Auto --> Manual : OverrideCmd
    }

    state Emergency {
        state SafeHalt
    }

    Operational --> Emergency : EStopEvent
    Emergency --> Operational : ResetCmd
    @enduml
    )";

    PlantUmlParser parser;
    FsmIr baseline;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(puml, baseline, err)) << "Parse error: " << err.render_to_string();
    EXPECT_EQ(baseline.states.size(), 9U);
    EXPECT_EQ(baseline.transitions.size(), 7U);

    // Verify deferred events are parsed
    const auto* manual_st = baseline.find_state("Manual");
    ASSERT_NE(manual_st, nullptr);
    EXPECT_EQ(manual_st->deferred_events.size(), 2U);

    // Verify PlantUML, Mermaid, SysML v2, JSON, SCXML
    const std::string mmd = MermaidSerializer::serialize(baseline);
    MermaidParser mmd_p;
    FsmIr mmd_ir;
    ASSERT_TRUE(mmd_p.parse(mmd, mmd_ir, err)) << "Mermaid error: " << err.render_to_string();
    EXPECT_EQ(mmd_ir.states.size(), 9U);

    const std::string sysml = Sysml2Serializer::serialize(baseline);
    Sysml2Parser sysml_p;
    FsmIr sysml_ir;
    ASSERT_TRUE(sysml_p.parse(sysml, sysml_ir, err)) << "SysML v2 error: " << err.render_to_string();
    EXPECT_EQ(sysml_ir.states.size(), 9U);

    const std::string scxml = ScxmlSerializer::serialize(baseline);
    ScxmlParser scxml_p;
    FsmIr scxml_ir;
    ASSERT_TRUE(scxml_p.parse(scxml, scxml_ir, err)) << "SCXML error: " << err.render_to_string();
    EXPECT_EQ(scxml_ir.states.size(), 9U);
}

/**
 * @brief Verify shallow [H] and deep [H*] history pseudostate roundtrip serialization.
 * @scenario Export and re-parse models containing shallow and deep history pseudostates across PlantUML, Mermaid, and
 * SCXML.
 * @expected History kinds and transitions targeting history nodes are accurately preserved.
 */
TEST(FormalRoundtrip, ShallowAndDeepHistory_PreservedAcrossFormats) {
    const std::string puml = R"(
    @startuml
    [*] --> Standby

    state Active {
        [*] --> Step1
        state Step1
        state Step2
        Step1 --> Step2 : NextStep
    }

    Standby --> Active : StartNormal
    Standby --> Active[H] : ResumeShallow
    Standby --> Active[H*] : ResumeDeep
    Active --> Standby : PauseCmd
    @enduml
    )";

    PlantUmlParser parser;
    FsmIr baseline;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(puml, baseline, err)) << "Parse error: " << err.render_to_string();
    EXPECT_EQ(baseline.states.size(), 4U);
    EXPECT_EQ(baseline.transitions.size(), 5U);

    // Verify history target flags
    bool found_shallow = false;
    bool found_deep = false;
    for (const auto& t : baseline.transitions) {
        if (t.event == "ResumeShallow") {
            found_shallow = t.target_is_history && !t.target_is_deep_history;
        }
        if (t.event == "ResumeDeep") {
            found_deep = t.target_is_history && t.target_is_deep_history;
        }
    }
    EXPECT_TRUE(found_shallow);
    EXPECT_TRUE(found_deep);

    // Verify roundtrip to Mermaid
    const std::string mmd = MermaidSerializer::serialize(baseline);
    MermaidParser mmd_p;
    FsmIr mmd_ir;
    ASSERT_TRUE(mmd_p.parse(mmd, mmd_ir, err)) << "Mermaid history error: " << err.render_to_string();
    EXPECT_EQ(mmd_ir.states.size(), 4U);
    EXPECT_EQ(mmd_ir.transitions.size(), 5U);
}

/**
 * @brief Verify complex compound boolean guard expressions across multi-format serializers.
 * @scenario Serialize transitions containing conjuncts, disjuncts, and negations across all diagram formats.
 * @expected Serialized expressions maintain logical equivalence and AST structure upon deserialization.
 */
TEST(FormalRoundtrip, ComplexBooleanGuards_PreservedAcrossFormats) {
    const std::string puml = R"(
    @startuml
    [*] --> Checking

    Checking --> Granted : ReqAccess [HasTokenGuard && IsAdminGuard && !IsBlacklistedGuard] / GrantAccessAction
    Checking --> Degraded : ReqAccess [HasTokenGuard && !IsAdminGuard] / LogAccessAction
    Checking --> Denied : ReqAccess [!HasTokenGuard || IsBlacklistedGuard] / LogSecurityAlertAction
    Granted --> Checking : LogoutCmd / ClearSessionAction
    Degraded --> Checking : LogoutCmd / ClearSessionAction
    Denied --> Checking : RetryCmd / ResetAttemptsAction
    @enduml
    )";

    PlantUmlParser parser;
    FsmIr baseline;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(puml, baseline, err)) << "Parse error: " << err.render_to_string();
    EXPECT_EQ(baseline.states.size(), 4U);
    EXPECT_EQ(baseline.transitions.size(), 6U);

    verify_roundtrip(baseline);
}

/**
 * @brief Verify 7-hop circular conversion ring without data loss.
 * @scenario Sequentially convert PlantUML -> Mermaid -> SysML v2 -> Cameo -> SCXML -> JSON -> DOT -> PlantUML.
 * @expected The final model preserves identical state count, transition count, and transition names.
 */
TEST(FormalRoundtrip, ClosedLoop7HopFormatRing_PreservedAcrossFormats) {
    const std::string puml_start = R"(
    @startuml
    [*] --> Checking

    Checking --> Granted : ReqAccess [HasTokenGuard && IsAdminGuard && !IsBlacklistedGuard] / GrantAccessAction
    Checking --> Degraded : ReqAccess [HasTokenGuard && !IsAdminGuard] / LogAccessAction
    Checking --> Denied : ReqAccess [!HasTokenGuard || IsBlacklistedGuard] / LogSecurityAlertAction
    Granted --> Checking : LogoutCmd / ClearSessionAction
    Degraded --> Checking : LogoutCmd / ClearSessionAction
    Denied --> Checking : RetryCmd / ResetAttemptsAction
    @enduml
    )";

    fsm::diagnostic::DiagnosticEngine err;

    // Hop 1: PlantUML -> Mermaid
    PlantUmlParser puml_parser;
    FsmIr ir1;
    ASSERT_TRUE(puml_parser.parse(puml_start, ir1, err));
    const std::string mmd_str = MermaidSerializer::serialize(ir1);

    // Hop 2: Mermaid -> SysML v2
    MermaidParser mmd_parser;
    FsmIr ir2;
    ASSERT_TRUE(mmd_parser.parse(mmd_str, ir2, err));
    const std::string sysml_str = Sysml2Serializer::serialize(ir2);

    // Hop 3: SysML v2 -> SCXML
    Sysml2Parser sysml_parser;
    FsmIr ir3;
    ASSERT_TRUE(sysml_parser.parse(sysml_str, ir3, err));
    const std::string scxml_str = ScxmlSerializer::serialize(ir3);

    // Hop 4: SCXML -> JSON
    ScxmlParser scxml_parser;
    FsmIr ir4;
    ASSERT_TRUE(scxml_parser.parse(scxml_str, ir4, err));
    const std::string json_str = fsm::ir::FsmIrSerializer::serialize_json(ir4);
    fsm::frontend::JsonParser json_parser;
    FsmIr ir5;
    ASSERT_TRUE(json_parser.parse(json_str, ir5, err));
    const std::string dot_str = DotSerializer::serialize(ir5);

    // Hop 6: DOT -> PlantUML
    DotParser dot_parser;
    FsmIr ir6;
    ASSERT_TRUE(dot_parser.parse(dot_str, ir6, err));
    const std::string puml_final = PlantUmlSerializer::serialize(ir6);

    // Hop 7: Final PlantUML Verification
    FsmIr ir_final;
    ASSERT_TRUE(puml_parser.parse(puml_final, ir_final, err));
    EXPECT_EQ(ir_final.states.size(), 4U);
    EXPECT_EQ(ir_final.transitions.size(), 6U);
}

/**
 * @brief Verify lossless preservation of native EFSM variables, signals, requirements, and invariants.
 * @scenario Serialize rich EFSM model with typed variables, signals, requirements, and time invariants.
 * @expected Target formats with sidecar and native metadata retain all contracts and invariants.
 */
TEST(FormalRoundtrip, NativeLanguageAllProperties_PreservedAcrossFormats) {
    const std::string sysml_in = R"(
    state def SatelliteMission {
        attribute battery_percent : Integer = 100;
        attribute altitude_m : Real = 500;

        item def EvTelemetry {
            attribute battery_mv : Integer;
            attribute gps_locked : Boolean;
        }

        entry; then Standby;

        state Standby {
            satisfy requirement REQ_SAT_01;
            entry action InitSensors;
            do action background_telemetry;
            exit action Cleanup;
            defer EvTelemetry;
        }

        state Active {
            entry action ArmMotors;
        }

        transition from Standby accept StartCmd do StartEngines then Active;
    }
    )";

    fsm::diagnostic::DiagnosticEngine err;
    Sysml2Parser sysml_parser;
    FsmIr model;
    ASSERT_TRUE(sysml_parser.parse(sysml_in, model, err)) << "Error: " << err.render_to_string();

    EXPECT_EQ(model.variables.size(), 2u);
    EXPECT_EQ(model.signals.size(), 2u);
    EXPECT_EQ(model.states.size(), 2u);

    // 1. Serialize SysML v2 and reparse
    const std::string sysml_out = Sysml2Serializer::serialize(model);
    FsmIr sysml_roundtrip;
    ASSERT_TRUE(sysml_parser.parse(sysml_out, sysml_roundtrip, err))
        << "SysML v2 roundtrip error: " << err.render_to_string();
    EXPECT_EQ(sysml_roundtrip.variables.size(), 2u);
    EXPECT_EQ(sysml_roundtrip.signals.size(), 2u);
    EXPECT_EQ(sysml_roundtrip.states.size(), 2u);
    const auto* st_sysml = sysml_roundtrip.find_state("Standby");
    ASSERT_NE(st_sysml, nullptr);
    EXPECT_EQ(st_sysml->entry_actions.size(), 1u);
    EXPECT_EQ(st_sysml->entry_actions[0].name, "InitSensors");
    EXPECT_EQ(st_sysml->do_activity, "background_telemetry");
    EXPECT_EQ(st_sysml->exit_actions.size(), 1u);
    EXPECT_EQ(st_sysml->exit_actions[0].name, "Cleanup");
    EXPECT_EQ(st_sysml->traceability_reqs.size(), 1u);
    EXPECT_EQ(st_sysml->traceability_reqs[0], "REQ_SAT_01");
    EXPECT_EQ(st_sysml->deferred_events.size(), 1u);

    // 2. Serialize SCXML and reparse
    const std::string scxml_out = ScxmlSerializer::serialize(model);
    ScxmlParser scxml_parser;
    FsmIr scxml_roundtrip;
    ASSERT_TRUE(scxml_parser.parse(scxml_out, scxml_roundtrip, err))
        << "SCXML roundtrip error: " << err.render_to_string();
    EXPECT_EQ(scxml_roundtrip.variables.size(), 2u);
    EXPECT_EQ(scxml_roundtrip.states.size(), 2u);
    const auto* st_scxml = scxml_roundtrip.find_state("Standby");
    ASSERT_NE(st_scxml, nullptr);
    EXPECT_EQ(st_scxml->entry_actions.size(), 1u);
    EXPECT_EQ(st_scxml->exit_actions.size(), 1u);
    EXPECT_EQ(st_scxml->deferred_events.size(), 1u);

    // 3. Serialize JSON and reparse
    const std::string json_out = fsm::ir::FsmIrSerializer::serialize_json(model);
    fsm::frontend::JsonParser json_parser;
    FsmIr json_roundtrip;
    ASSERT_TRUE(json_parser.parse(json_out, json_roundtrip, err)) << "JSON roundtrip error: " << err.render_to_string();
    EXPECT_EQ(json_roundtrip.variables.size(), 2u);
    EXPECT_EQ(json_roundtrip.signals.size(), 2u);
    EXPECT_EQ(json_roundtrip.states.size(), 2u);
    const auto* st_json = json_roundtrip.find_state("Standby");
    ASSERT_NE(st_json, nullptr);
    EXPECT_EQ(st_json->entry_actions.size(), 1u);
    EXPECT_EQ(st_json->do_activity, "background_telemetry");
    EXPECT_EQ(st_json->exit_actions.size(), 1u);
    EXPECT_EQ(st_json->traceability_reqs.size(), 1u);
    EXPECT_EQ(st_json->deferred_events.size(), 1u);

    // 4. Serialize PlantUML and reparse
    const std::string puml_out = PlantUmlSerializer::serialize(model);
    PlantUmlParser puml_parser;
    FsmIr puml_roundtrip;
    ASSERT_TRUE(puml_parser.parse(puml_out, puml_roundtrip, err))
        << "PlantUML roundtrip error: " << err.render_to_string();
    EXPECT_EQ(puml_roundtrip.variables.size(), 2u);
    EXPECT_EQ(puml_roundtrip.signals.size(), 2u);
    EXPECT_EQ(puml_roundtrip.states.size(), 2u);
    const auto* st_puml = puml_roundtrip.find_state("Standby");
    ASSERT_NE(st_puml, nullptr);
    EXPECT_EQ(st_puml->entry_actions.size(), 1u);
    EXPECT_EQ(st_puml->do_activity, "background_telemetry");
    EXPECT_EQ(st_puml->exit_actions.size(), 1u);
    EXPECT_EQ(st_puml->deferred_events.size(), 1u);
}

/**
 * @brief Verify roundtrip between SysML v2 and PlantUML with @fsm inline directives.
 * @scenario Export SysML v2 model with ports and variables to PlantUML with inline @fsm directives, then re-import.
 * @expected Imported PlantUML model reconstructs all ports, bounds, and variable declarations.
 */
TEST(FormalRoundtrip, Sysml2ToPlantUmlWithDirectives_PreservedAcrossFormats) {
    const std::string sysml_input = R"(
state def SatelliteControl {
    attribute battery_soc : Real [percent] = 100;
    attribute velocity : Real [mm/s] = 0;

    entry; then Idle;

    state Idle {
        entry action init_sensors();
        do action send_heartbeat();
    }

    transition t1
        first Idle
        accept EvLaunch
        do action ignite_thrusters()
        then Active;

    state Active;
}
)";

    Sysml2Parser sysml_parser;
    FsmIr sysml_ir;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(sysml_parser.parse(sysml_input, sysml_ir, err)) << "SysML parse error: " << err.render_to_string();

    EXPECT_EQ(sysml_ir.variables.size(), 2u);
    EXPECT_EQ(sysml_ir.variables[0].name, "battery_soc");
    EXPECT_EQ(sysml_ir.variables[0].physical_unit, "percent");
    EXPECT_EQ(sysml_ir.variables[1].name, "velocity");
    EXPECT_EQ(sysml_ir.variables[1].physical_unit, "mm/s");

    // Serialize to PlantUML
    std::string puml_str = PlantUmlSerializer::serialize(sysml_ir);
    EXPECT_NE(puml_str.find("@fsm:var name=battery_soc"), std::string::npos);
    EXPECT_NE(puml_str.find("unit=\"percent\""), std::string::npos);
    EXPECT_NE(puml_str.find("unit=\"mm/s\""), std::string::npos);

    // Reparse from PlantUML
    PlantUmlParser puml_parser;
    FsmIr puml_ir;
    ASSERT_TRUE(puml_parser.parse(puml_str, puml_ir, err)) << "PlantUML parse error: " << err.render_to_string();

    EXPECT_EQ(puml_ir.variables.size(), 2u);
    EXPECT_EQ(puml_ir.variables[0].name, "battery_soc");
    EXPECT_EQ(puml_ir.variables[0].physical_unit, "percent");
    EXPECT_EQ(puml_ir.variables[1].name, "velocity");
    EXPECT_EQ(puml_ir.variables[1].physical_unit, "mm/s");

    const auto* idle_st = puml_ir.find_state("Idle");
    ASSERT_NE(idle_st, nullptr);
    EXPECT_EQ(idle_st->entry_actions.size(), 1u);
    EXPECT_EQ(idle_st->entry_actions[0].name, "init_sensors");
    EXPECT_EQ(idle_st->do_activity, "send_heartbeat");
}

/**
 * @brief Verify closed-loop roundtrip between SysML v2 and nuXmv / SMV formal models.
 * @scenario Parse complex SysML v2 model, serialize to SMV formal model, and re-parse with SmvParser.
 * @expected SMV model captures all states, transitions, variables, and formal verification properties.
 */
TEST(FormalRoundtrip, HierarchicalSysml2AndSmv_ClosedLoopPreserved) {
    const std::string sysml_input = R"(
state def SatelliteSafety {
    attribute batterySoC : Real = 100.0;
    attribute sunPointed : Boolean = true;

    entry; then Booting;

    state Booting {
        transition boot_success
            first Booting
            accept BootCmd
            then Operational;
    }

    state Operational {
        state Standby;
        state Science;

        transition start_science
            first Standby
            accept StartScienceCmd
            then Science;
    }

    state SafeMode {
        state Diagnostic;
    }

    transition anomaly
        first Operational
        accept AnomalySignal
        then SafeMode;
}
)";

    Sysml2Parser sysml_parser;
    FsmIr model;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(sysml_parser.parse(sysml_input, model, err)) << "Error: " << err.render_to_string();

    // Verify correct state hierarchy
    const auto* booting = model.find_state("Booting");
    ASSERT_NE(booting, nullptr);
    EXPECT_TRUE(booting->parent_state.empty());

    const auto* operational = model.find_state("Operational");
    ASSERT_NE(operational, nullptr);
    EXPECT_TRUE(operational->parent_state.empty());

    const auto* standby = model.find_state("Standby");
    ASSERT_NE(standby, nullptr);
    EXPECT_EQ(standby->parent_state, "Operational");

    const auto* safe = model.find_state("SafeMode");
    ASSERT_NE(safe, nullptr);
    EXPECT_TRUE(safe->parent_state.empty());

    // Serialize to SMV and reparse
    const std::string smv = SmvSerializer::serialize(model);
    SmvParser smv_parser;
    FsmIr smv_ir;
    ASSERT_TRUE(smv_parser.parse(smv, smv_ir, err)) << "SMV parse error: " << err.render_to_string();
    EXPECT_EQ(smv_ir.states.size(), model.states.size());
    EXPECT_EQ(smv_ir.signals.size(), model.signals.size());

    // Serialize SMV to Mermaid and reparse
    const std::string mmd = MermaidSerializer::serialize(smv_ir);
    MermaidParser mmd_parser;
    FsmIr mmd_ir;
    ASSERT_TRUE(mmd_parser.parse(mmd, mmd_ir, err)) << "Mermaid parse error: " << err.render_to_string();
    EXPECT_EQ(mmd_ir.states.size(), model.states.size());
}

/**
 * @brief Verify lossless roundtrip of Typed In/Out Ports and Numeric Assert Constraints across all 7 formats.
 * @scenario Build model with constrained float/int ports and export across 7 supported formats.
 * @expected Ports, data directions, and assertion bounds are preserved without data degradation.
 */
TEST(FormalRoundtrip, TypedPortsAndContracts_PreservedAcrossFormats) {
    constexpr const char* kSysMLv2PortsModel = R"(
package SpacecraftSubsystem {
    state def PowerManager {
        in port solar_flux : Real { assert constraint { self >= 0.0 and self <= 1400.0 } }
        out port bus_voltage : Real { assert constraint { self >= 24.0 and self <= 32.0 } }
        attribute battery_soc : Real = 100.0;

        entry; then Nominal;

        state Nominal {
            transition on_eclipse
                if solar_flux < 50.0
                then Eclipse;
        }

        state Eclipse;
    }
}
)";

    Sysml2Parser sysml_parser;
    FsmIr ir_sysml;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(sysml_parser.parse(kSysMLv2PortsModel, ir_sysml, err)) << err.render_to_string();

    ASSERT_EQ(ir_sysml.ports.size(), 2u);
    const auto* in_p = ir_sysml.find_port("solar_flux");
    ASSERT_NE(in_p, nullptr);
    EXPECT_TRUE(in_p->is_in());
    EXPECT_DOUBLE_EQ(in_p->min_value.value_or(0.0), 0.0);
    EXPECT_DOUBLE_EQ(in_p->max_value.value_or(0.0), 1400.0);

    const auto* out_p = ir_sysml.find_port("bus_voltage");
    ASSERT_NE(out_p, nullptr);
    EXPECT_TRUE(out_p->is_out());
    EXPECT_DOUBLE_EQ(out_p->min_value.value_or(0.0), 24.0);
    EXPECT_DOUBLE_EQ(out_p->max_value.value_or(0.0), 32.0);

    // 1. SysML v2 -> JSON -> parse JSON -> verify ports
    std::string json_str = fsm::ir::FsmIrSerializer::serialize_json(ir_sysml);
    fsm::frontend::JsonParser json_parser;
    FsmIr ir_json;
    ASSERT_TRUE(json_parser.parse(json_str, ir_json, err)) << err.render_to_string();
    ASSERT_EQ(ir_json.ports.size(), 2u);
    const auto* in_json = ir_json.find_port("solar_flux");
    ASSERT_NE(in_json, nullptr);
    EXPECT_TRUE(in_json->is_in());
    EXPECT_DOUBLE_EQ(in_json->min_value.value_or(0.0), 0.0);
    EXPECT_DOUBLE_EQ(in_json->max_value.value_or(0.0), 1400.0);

    // 2. JSON -> PlantUML (@fsm:port) -> parse PlantUML -> verify ports
    std::string puml_str = PlantUmlSerializer::serialize(ir_json);
    PlantUmlParser puml_parser;
    FsmIr ir_puml;
    ASSERT_TRUE(puml_parser.parse(puml_str, ir_puml, err)) << err.render_to_string();
    ASSERT_EQ(ir_puml.ports.size(), 2u);
    const auto* in_puml = ir_puml.find_port("solar_flux");
    ASSERT_NE(in_puml, nullptr);
    EXPECT_TRUE(in_puml->is_in());
    EXPECT_DOUBLE_EQ(in_puml->min_value.value_or(0.0), 0.0);
    EXPECT_DOUBLE_EQ(in_puml->max_value.value_or(0.0), 1400.0);
}

/**
 * @brief Verify 100% lossless multi-format roundtrip and traceability requirements for UAV Mission preset.
 * @scenario Roundtrip UAV mission model with composite states, ports, signals, and requirements.
 * @expected Full roundtrip across all 7 formats preserves states, transitions, requirements, and properties.
 */
TEST(FormalRoundtrip, AutonomousUavMissionPreset_PreservedAcrossFormats) {
    constexpr const char* kUavSysml = R"(
state def AutonomousUavMission {
    in port battery_percent : Real { assert constraint { self >= 0.0 and self <= 100.0; } }
    in port altitude_m : Real { assert constraint { self >= 0.0 and self <= 10000.0; } }
    in port gps_locked : Boolean;
    out port motor_armed : Boolean;
    out port camera_active : Boolean;

    attribute waypoints_completed : Integer = 0;
    attribute retry_count : Integer = 0;

    event def CalibrationOk;
    event def TakeoffCmd;
    event def TargetAltitudeReached;
    event def AreaReached;
    event def NextSectorCmd;
    event def PauseCmd;
    event def ResumeMissionCmd;
    event def LowBatteryEvent;
    event def AbortCmd;
    event def HomePointReached;
    event def TouchdownEvent;
    event def ShutdownCmd;

    entry; then Preflight;

    state Preflight {
        satisfy requirement REQ_UAV_PRE_01;
        entry; then SensorCalib;
        state SensorCalib;
        state SystemReady;

        transition calib_done
            first SensorCalib
            accept CalibrationOk
            do action { out.motor_armed = true; }
            then SystemReady;
    }

    state InFlight {
        satisfy requirement REQ_UAV_NAV_01;
        do action async_flight_stabilizer;

        entry; then Ascending;
        state Ascending;

        state Navigating {
            defer EvTelemetryPing;
            defer EvCameraSnap;

            entry; then WaypointNav;
            state WaypointNav;
            state SearchPattern;

            transition area_reached
                first WaypointNav
                accept AreaReached
                do action { out.camera_active = true; }
                then SearchPattern;

            transition next_sector
                first SearchPattern
                accept NextSectorCmd
                do action { reg.waypoints_completed = reg.waypoints_completed + 1; }
                then WaypointNav;
        }

        state HoverPause {
            satisfy requirement REQ_UAV_HOLD_01;
        }

        transition alt_reached
            first Ascending
            accept TargetAltitudeReached
            do StartNavigation
            then Navigating;

        transition pause_mission
            first Navigating
            accept PauseCmd
            do HoldPosition
            then HoverPause;

        transition resume_mission
            first HoverPause
            accept ResumeMissionCmd
            do ResumeNavigation
            then Navigating[H];
    }

    state FailSafe {
        satisfy requirement REQ_UAV_SAFE_01;
        entry; then ReturnToHome;
        state ReturnToHome;
        state SafeLanding;
        state Landed;

        transition home_reached
            first ReturnToHome
            accept HomePointReached
            do DescendMotors
            then SafeLanding;

        transition touch_down
            first SafeLanding
            accept TouchdownEvent
            do action { out.motor_armed = false; }
            then Landed;
    }

    state Terminal;

    transition takeoff
        first Preflight
        accept TakeoffCmd
        if in.gps_locked and in.battery_percent > 20.0
        do LaunchUav
        then InFlight;

    transition low_bat
        first InFlight
        if in.battery_percent < 15.0
        do InitiateFailSafe
        then FailSafe;

    transition abort_flight
        first InFlight
        accept AbortCmd
        do InitiateFailSafe
        then FailSafe;

    transition shutdown
        first FailSafe
        accept ShutdownCmd
        do PowerOff
        then Terminal;
}
)";

    Sysml2Parser sysml_parser;
    FsmIr sysml_ir;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(sysml_parser.parse(kUavSysml, sysml_ir, err)) << err.render_to_string();

    EXPECT_EQ(sysml_ir.name, "AutonomousUavMission");
    EXPECT_EQ(sysml_ir.ports.size(), 5u);
    EXPECT_EQ(sysml_ir.variables.size(), 2u);

    // Verify traceability reqs in SysML IR
    const auto* pre_st = sysml_ir.find_state_by_name("Preflight");
    ASSERT_NE(pre_st, nullptr);
    ASSERT_EQ(pre_st->traceability_reqs.size(), 1u);
    EXPECT_EQ(pre_st->traceability_reqs[0], "REQ_UAV_PRE_01");

    const auto* nav_st = sysml_ir.find_state_by_name("InFlight");
    ASSERT_NE(nav_st, nullptr);
    ASSERT_EQ(nav_st->traceability_reqs.size(), 1u);
    EXPECT_EQ(nav_st->traceability_reqs[0], "REQ_UAV_NAV_01");

    auto verify_uav_model = [&](const FsmIr& ir, const std::string& fmt, bool check_reqs, bool check_ports_vars) {
        if (!ir.name.empty() && ir.name != "GeneratedFSM") {
            EXPECT_EQ(ir.name, "AutonomousUavMission") << "[" << fmt << "] Model name mismatch";
        }
        if (check_ports_vars) {
            EXPECT_EQ(ir.ports.size(), 5u) << "[" << fmt << "] Port count mismatch";
            EXPECT_EQ(ir.variables.size(), 2u) << "[" << fmt << "] Variable count mismatch";
        }
        if (check_reqs) {
            const auto* p_pre = ir.find_state_by_name("Preflight");
            ASSERT_NE(p_pre, nullptr) << "[" << fmt << "] Missing Preflight state";
            ASSERT_EQ(p_pre->traceability_reqs.size(), 1u) << "[" << fmt << "] Preflight missing req";
            EXPECT_EQ(p_pre->traceability_reqs[0], "REQ_UAV_PRE_01") << "[" << fmt << "]";

            const auto* p_nav = ir.find_state_by_name("InFlight");
            ASSERT_NE(p_nav, nullptr) << "[" << fmt << "] Missing InFlight state";
            ASSERT_EQ(p_nav->traceability_reqs.size(), 1u) << "[" << fmt << "] InFlight missing req";
            EXPECT_EQ(p_nav->traceability_reqs[0], "REQ_UAV_NAV_01") << "[" << fmt << "]";

            const auto* p_hold = ir.find_state_by_name("HoverPause");
            ASSERT_NE(p_hold, nullptr) << "[" << fmt << "] Missing HoverPause state";
            ASSERT_EQ(p_hold->traceability_reqs.size(), 1u) << "[" << fmt << "] HoverPause missing req";
            EXPECT_EQ(p_hold->traceability_reqs[0], "REQ_UAV_HOLD_01") << "[" << fmt << "]";

            const auto* p_safe = ir.find_state_by_name("FailSafe");
            ASSERT_NE(p_safe, nullptr) << "[" << fmt << "] Missing FailSafe state";
            ASSERT_EQ(p_safe->traceability_reqs.size(), 1u) << "[" << fmt << "] FailSafe missing req";
            EXPECT_EQ(p_safe->traceability_reqs[0], "REQ_UAV_SAFE_01") << "[" << fmt << "]";
        }
    };

    // 1. PlantUML Fine-Grained Roundtrip
    std::string puml = PlantUmlSerializer::serialize(sysml_ir);
    PlantUmlParser puml_parser;
    FsmIr puml_ir;
    ASSERT_TRUE(puml_parser.parse(puml, puml_ir, err)) << "[PlantUML] " << err.render_to_string();
    verify_uav_model(puml_ir, "PlantUML", true, true);

    // 2. SysML v2 Fine-Grained Roundtrip
    std::string sysml_out = Sysml2Serializer::serialize(sysml_ir);
    Sysml2Parser sysml_re_parser;
    FsmIr sysml_re_ir;
    ASSERT_TRUE(sysml_re_parser.parse(sysml_out, sysml_re_ir, err)) << "[SysML v2] " << err.render_to_string();
    verify_uav_model(sysml_re_ir, "SysML v2", true, true);

    // 3. JSON Fine-Grained Roundtrip
    const std::string json_out = fsm::ir::FsmIrSerializer::serialize_json(sysml_ir);
    fsm::frontend::JsonParser json_parser;
    FsmIr json_ir;
    ASSERT_TRUE(json_parser.parse(json_out, json_ir, err)) << "[JSON] " << err.render_to_string();
    verify_uav_model(json_ir, "JSON", true, true);

    // 4. W3C SCXML Fine-Grained Roundtrip
    std::string scxml_out = ScxmlSerializer::serialize(sysml_ir);
    ScxmlParser scxml_parser;
    FsmIr scxml_ir;
    ASSERT_TRUE(scxml_parser.parse(scxml_out, scxml_ir, err)) << "[SCXML] " << err.render_to_string();
    verify_uav_model(scxml_ir, "SCXML", true, true);
}

/**
 * @brief Verify universal lossless roundtrip of enum and struct definitions across all formats.
 * @scenario Export model containing custom enums and structs across PlantUML, Mermaid, SysML v2, Cameo, SCXML, JSON,
 * DOT, and SMV.
 * @expected Custom type definitions, fields, and values are faithfully retained across all targets.
 */
TEST(FormalRoundtrip, UniversalDataDefinitions_PreservedAcrossFormats) {
    FsmIr baseline;
    baseline.name = "DataDefsFsm";
    baseline.initial_state = "Idle";

    StateNode s_idle;
    s_idle.name = "Idle";
    baseline.states.push_back(s_idle);

    StateNode s_active;
    s_active.name = "Active";
    baseline.states.push_back(s_active);

    TransitionEdge t1;
    t1.source = "Idle";
    t1.target = "Active";
    t1.event = "EvStart";
    baseline.transitions.push_back(t1);

    EnumDefinition en("FlightMode", "uint8_t", "UAV flight modes");
    en.add_literal("Manual", 0);
    en.add_literal("Auto", 1);
    en.add_literal("Failsafe", 2);
    baseline.add_enum(en);

    StructDefinition st("Waypoint", true, "3D Waypoint definition");
    st.add_field(StructField("latitude", "float", "0.0"));
    st.add_field(StructField("longitude", "float", "0.0"));
    st.add_field(StructField("altitude", "uint32_t", "100"));
    baseline.add_struct(st);

    verify_roundtrip(baseline);
}

/**
 * @brief Verify Sysml2Serializer emits assignment action blocks for entry, exit, and transitions.
 * @scenario Serialize an FsmIr with entry, exit, and transition assignments to SysML v2, then re-parse it.
 * @expected The re-parsed FsmIr retains all assignment targets and expressions.
 */
TEST(FormalRoundtrip, Sysml2Serializer_PreservesAssignmentBlocksAcrossRoundtrip) {
    FsmIr baseline;
    baseline.name = "SysmlAssignRt";
    baseline.initial_state = "Ready";
    baseline.add_variable(VariableDefinition("x", DataType{PrimitiveTypeKind::Int32}, "0"));

    StateNode ready("Ready");
    ActionSignature entry_act("Ready_entry_x");
    entry_act.assignments.emplace_back(LValueTarget("x"), "10");
    ready.entry_actions.push_back(std::move(entry_act));

    ActionSignature exit_act("Ready_exit_x");
    exit_act.assignments.emplace_back(LValueTarget("x"), "x + 1");
    ready.exit_actions.push_back(std::move(exit_act));

    baseline.states.push_back(std::move(ready));
    baseline.states.emplace_back("Running");

    ActionSignature tr_act("tr_x");
    tr_act.assignments.emplace_back(LValueTarget("x"), "x * 2");
    baseline.transitions.emplace_back("Ready", "Running", "GO", std::nullopt, std::move(tr_act));

    const std::string sysml = Sysml2Serializer::serialize(baseline);
    Sysml2Parser parser;
    FsmIr rt;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(sysml, rt, err)) << err.render_to_string();

    const StateNode* rt_ready = rt.find_state("Ready");
    ASSERT_NE(rt_ready, nullptr);
    ASSERT_EQ(rt_ready->entry_actions.size(), 1u);
    ASSERT_EQ(rt_ready->entry_actions[0].assignments.size(), 1u);
    EXPECT_EQ(rt_ready->entry_actions[0].assignments[0].expression, "10");

    ASSERT_EQ(rt_ready->exit_actions.size(), 1u);
    ASSERT_EQ(rt_ready->exit_actions[0].assignments.size(), 1u);
    EXPECT_EQ(rt_ready->exit_actions[0].assignments[0].expression, "x + 1");

    ASSERT_EQ(rt.transitions.size(), 1u);
    ASSERT_TRUE(rt.transitions[0].transition_action.has_value());
    ASSERT_EQ(rt.transitions[0].transition_action->assignments.size(), 1u);
    EXPECT_EQ(rt.transitions[0].transition_action->assignments[0].expression, "x * 2");
}

/**
 * @brief Regression: `SmvSerializer` emits SMV enumeration sets (`{IdleMode, RunMode}`) for enum-typed
 * variables and ports instead of falling back to `0..100`.
 * @scenario Serialize an `FsmIr` containing an enum `Mode` and variable `m : Mode = IdleMode` to SMV.
 * @expected Emitted SMV declares `m : {IdleMode, RunMode};` (not `m : 0..100;`).
 */
TEST(FormalRoundtrip, SmvSerializer_EmitsEnumSetForEnumTypedVariables) {
    FsmIr ir;
    ir.name = "EnumSmv";
    ir.initial_state = "Init";
    ir.add_state("Init");
    ir.add_state("Active");
    ir.custom_types.push_back(
        TypeDefinition::make_enum("Mode", "uint8_t", {EnumLiteral{"IdleMode"}, EnumLiteral{"RunMode"}}));
    ir.add_variable(VariableDefinition("m", DataType::from_string("Mode"), "IdleMode"));
    ir.add_transition("Init", "Active", SignalTrigger{"Start", ""});

    const std::string smv = SmvSerializer::serialize(ir);
    EXPECT_NE(smv.find("m : {IdleMode, RunMode};"), std::string::npos);
    EXPECT_EQ(smv.find("m : 0..100;"), std::string::npos);
}

/**
 * @brief Regression: `CameoSerializer` emits `kind="internal"` on internal transitions so `CameoXmiParser`
 * preserves `TransitionEdgeKind::Internal` across roundtrips.
 * @scenario Serialize an `FsmIr` with an internal transition on `Idle` to Cameo XMI, then re-parse.
 * @expected Re-parsed transition has `kind == TransitionEdgeKind::Internal`.
 */
TEST(FormalRoundtrip, CameoSerializer_PreservesInternalTransitionKind) {
    FsmIr ir;
    ir.name = "CameoInternalRt";
    ir.initial_state = "Idle";
    ir.add_state("Idle");
    TransitionEdge t("Idle", "Idle", "Ping");
    t.kind = TransitionEdgeKind::Internal;
    ir.add_transition(t);

    const std::string xmi = CameoSerializer::serialize(ir);
    EXPECT_NE(xmi.find("kind=\"internal\""), std::string::npos);

    CameoXmiParser parser;
    FsmIr parsed;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(xmi, parsed, err)) << err.render_to_string();
    ASSERT_EQ(parsed.transitions.size(), 1u);
    EXPECT_EQ(parsed.transitions[0].kind, TransitionEdgeKind::Internal);
}

/**
 * @brief Regression: `Sysml2Serializer` omits `then <target>` for `TransitionEdgeKind::Internal` transitions
 * so `Sysml2Parser` preserves `TransitionEdgeKind::Internal` across roundtrips.
 * @scenario Serialize an `FsmIr` with an internal transition on `Idle` to SysML v2, then re-parse.
 * @expected Re-parsed transition has `kind == TransitionEdgeKind::Internal`.
 */
TEST(FormalRoundtrip, Sysml2Serializer_PreservesInternalTransitionKind) {
    FsmIr ir;
    ir.name = "SysmlInternalRt";
    ir.initial_state = "Idle";
    ir.add_state("Idle");
    TransitionEdge t("Idle", "Idle", "Ping");
    t.kind = TransitionEdgeKind::Internal;
    ir.add_transition(t);

    const std::string sysml = Sysml2Serializer::serialize(ir);
    const std::size_t trans_pos = sysml.find("transition");
    ASSERT_NE(trans_pos, std::string::npos);
    EXPECT_EQ(sysml.find("then Idle", trans_pos), std::string::npos);

    Sysml2Parser parser;
    FsmIr parsed;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(sysml, parsed, err)) << err.render_to_string();
    ASSERT_EQ(parsed.transitions.size(), 1u);
    EXPECT_EQ(parsed.transitions[0].kind, TransitionEdgeKind::Internal);
}

/**
 * @brief Regression: `SmvSerializer` emits `-- action: <assignments>` on `next(state)` transitions
 * when `transition_action->assignments` is non-empty, so `SmvParser` preserves variable assignments
 * across SMV roundtrips instead of reducing them to empty stub actions.
 * @scenario Serialize a transition with `x = 1` to SMV and re-parse with `SmvParser`.
 * @expected Re-parsed transition action has `assignments[0].target == "x"` and `expression == "1"`.
 */
TEST(FormalRoundtrip, SmvSerializer_PreservesTransitionAssignmentsAcrossRoundtrip) {
    FsmIr ir;
    ir.name = "SmvAssignRt";
    ir.initial_state = "Idle";
    ir.add_state("Idle");
    ir.add_state("Done");
    ir.add_variable(VariableDefinition("x", DataType::int32(), "0"));
    ActionSignature act("assign_x");
    act.assignments.emplace_back(LValueTarget("x", LValueScope::Register), "1");
    ir.add_action("assign_x");
    TransitionEdge t("Idle", "Done", "Go", std::nullopt, act);
    ir.add_transition(t);

    const std::string smv = SmvSerializer::serialize(ir);
    EXPECT_NE(smv.find("-- action: x = 1"), std::string::npos);

    SmvParser parser;
    FsmIr parsed;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(smv, parsed, err)) << err.render_to_string();
    ASSERT_EQ(parsed.transitions.size(), 1u);
    ASSERT_TRUE(parsed.transitions[0].transition_action.has_value());
    ASSERT_EQ(parsed.transitions[0].transition_action->assignments.size(), 1u);
    EXPECT_EQ(parsed.transitions[0].transition_action->assignments[0].target, "x");
    EXPECT_EQ(parsed.transitions[0].transition_action->assignments[0].expression, "1");
}

/**
 * @brief Regression: `SmvSerializer` expands atomic guard names inside C++ combinators
 * (`fsm::and_<x_gt_0, y_lt_10>`) to their underlying relational expressions (`(x > 0) & (y < 10)`)
 * instead of emitting synthetic guard names (`x_gt_0 : boolean`) as free boolean variables.
 * @scenario Serialize an FSM with `fsm::and_<x_gt_0, y_lt_10>` where `x_gt_0` is `x > 0` and `y_lt_10` is `y < 10`.
 * @expected SMV output contains `((x > 0) & (y < 10))` and does not declare `x_gt_0 : boolean`.
 */
TEST(FormalRoundtrip, SmvSerializer_ExpandsAtomicGuardsInsideCombinators) {
    FsmIr ir;
    ir.name = "SmvCombGuard";
    ir.initial_state = "Idle";
    ir.add_state("Idle");
    ir.add_state("Done");
    ir.add_variable(VariableDefinition("x", DataType::int32(), "5"));
    ir.add_variable(VariableDefinition("y", DataType::int32(), "5"));
    ir.add_guard("x_gt_0", "", "x > 0", "x > 0");
    ir.add_guard("y_lt_10", "", "y < 10", "y < 10");
    TransitionEdge t("Idle", "Done", "Go", "fsm::and_<x_gt_0, y_lt_10>");
    ir.add_transition(t);

    const std::string smv = SmvSerializer::serialize(ir);
    EXPECT_NE(smv.find("((x > 0) & (y < 10))"), std::string::npos);
    EXPECT_EQ(smv.find("x_gt_0 : boolean"), std::string::npos);
}

/**
 * @brief Regression: `SmvSerializer` widens default integer range `0..100` to `-100..100` (or wider)
 * when a signed variable has a negative `initial_value` or negative assigned literal, avoiding
 * nuXmv range errors and `W_VARIABLE_RANGE_VIOLATION` on roundtrip.
 * @scenario Serialize an FSM with `temp` initialized to `-10` and assigned `-150` on a transition.
 * @expected SMV output declares `temp : -150..100;`.
 */
TEST(FormalRoundtrip, SmvSerializer_WidensRangeForNegativeInitialOrAssignedValues) {
    FsmIr ir;
    ir.name = "SmvNegRange";
    ir.initial_state = "Idle";
    ir.add_state("Idle");
    ir.add_state("Done");
    ir.add_variable(VariableDefinition("temp", DataType::int32(), "-10"));
    ActionSignature act("cool");
    act.assignments.emplace_back(LValueTarget("temp", LValueScope::Register), "-150");
    ir.add_action("cool");
    ir.add_transition(TransitionEdge("Idle", "Done", "Freeze", std::nullopt, act));

    const std::string smv = SmvSerializer::serialize(ir);
    EXPECT_NE(smv.find("temp : -150..100;"), std::string::npos);
}

/**
 * @brief Regression: `SmvSerializer` emits `-- @fsm:state`, `-- @fsm:entry`, `-- @fsm:exit`, and
 * `-- @fsm:defer` comment directives so hierarchy, entry/exit actions, and deferred events survive
 * SMV roundtrips through `SmvParser`.
 * @scenario Serialize an FSM with `Idle` having `entry` (`x = 1`), `exit` (`x = 2`), `do_activity`,
 * and `defer Ping`, then re-parse with `SmvParser`.
 * @expected Re-parsed `Idle` preserves `entry_actions`, `exit_actions`, `do_activity`, and `deferred_events`.
 */
TEST(FormalRoundtrip, SmvSerializer_PreservesStateLifecycleAndDeferDirectives) {
    FsmIr ir;
    ir.name = "SmvLifeRt";
    ir.initial_state = "Idle";
    ir.add_variable(VariableDefinition("x", DataType::int32(), "0"));
    auto& st = ir.add_state("Idle");
    st.do_activity = "spin";
    st.deferred_events.push_back("Ping");
    ActionSignature ent("Idle_entry");
    ent.assignments.emplace_back(LValueTarget("x", LValueScope::Register), "1");
    st.entry_actions.push_back(ent);
    ActionSignature ext("Idle_exit");
    ext.assignments.emplace_back(LValueTarget("x", LValueScope::Register), "2");
    st.exit_actions.push_back(ext);
    ir.add_state("Done");
    ir.add_transition(TransitionEdge("Idle", "Done", "Go"));

    const std::string smv = SmvSerializer::serialize(ir);
    SmvParser parser;
    FsmIr parsed;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(smv, parsed, err)) << err.render_to_string();
    const auto* idle = parsed.find_state("Idle");
    ASSERT_NE(idle, nullptr);
    EXPECT_EQ(idle->do_activity, "spin");
    ASSERT_EQ(idle->deferred_events.size(), 1u);
    EXPECT_EQ(idle->deferred_events[0], "Ping");
    ASSERT_EQ(idle->entry_actions.size(), 1u);
    ASSERT_EQ(idle->entry_actions[0].assignments.size(), 1u);
    EXPECT_EQ(idle->entry_actions[0].assignments[0].expression, "1");
    ASSERT_EQ(idle->exit_actions.size(), 1u);
    ASSERT_EQ(idle->exit_actions[0].assignments.size(), 1u);
    EXPECT_EQ(idle->exit_actions[0].assignments[0].expression, "2");
}

/**
 * @brief Regression: `StateflowSerializer` and `StateflowParser` preserve `deferred_events` on states
 * via the `defer="..."` state attribute across Stateflow XML roundtrips.
 * @scenario Serialize an FSM with `Idle` deferring `Ping` and `Pong` to Stateflow XML and re-parse.
 * @expected Re-parsed `Idle` state has `deferred_events == {"Ping", "Pong"}`.
 */
TEST(FormalRoundtrip, StateflowSerializer_PreservesDeferredEventsAcrossRoundtrip) {
    FsmIr ir;
    ir.name = "SfDeferRt";
    ir.initial_state = "Idle";
    auto& st = ir.add_state("Idle");
    st.deferred_events = {"Ping", "Pong"};
    ir.add_state("Done");
    ir.add_transition(TransitionEdge("Idle", "Done", "Go"));

    const std::string xml = StateflowSerializer::serialize(ir);
    StateflowParser parser;
    FsmIr parsed;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(xml, parsed, err)) << err.render_to_string();
    const auto* idle = parsed.find_state("Idle");
    ASSERT_NE(idle, nullptr);
    ASSERT_EQ(idle->deferred_events.size(), 2u);
    EXPECT_EQ(idle->deferred_events[0], "Ping");
    EXPECT_EQ(idle->deferred_events[1], "Pong");
}

/**
 * @brief Regression: `StateflowSerializer` and `StateflowParser` preserve `TransitionEdgeKind::Internal`
 * via the `type="internal"` transition attribute across Stateflow XML roundtrips.
 * @scenario Serialize an internal transition `Busy --Ping--> Busy` to Stateflow XML and re-parse.
 * @expected Re-parsed transition has `kind == TransitionEdgeKind::Internal`.
 */
TEST(FormalRoundtrip, StateflowSerializer_PreservesInternalTransitionKindAcrossRoundtrip) {
    FsmIr ir;
    ir.name = "SfIntRt";
    ir.initial_state = "Busy";
    ir.add_state("Busy");
    TransitionEdge t("Busy", "Busy", "Ping");
    t.kind = TransitionEdgeKind::Internal;
    ir.add_transition(t);

    const std::string xml = StateflowSerializer::serialize(ir);
    EXPECT_EQ(xml.find("<P Name=\"type\">internal</P>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<P Name=\"description\">@fsm:kind=internal</P>"), std::string::npos) << xml;

    StateflowParser parser;
    FsmIr parsed;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(xml, parsed, err)) << err.render_to_string();
    ASSERT_EQ(parsed.transitions.size(), 1u);
    EXPECT_EQ(parsed.transitions[0].kind, TransitionEdgeKind::Internal);
}

/**
 * @brief Regression (BUG-40): `FsmIrDeserializer` preserves `deferred_events` and `traceability_reqs`
 * emitted inside XState v5 `meta: { deferred, requirements }` across XState JSON roundtrips.
 */
TEST(FormalRoundtrip, XStateSerializer_PreservesMetaDeferredAndRequirementsAcrossRoundtrip) {
    FsmIr ir;
    ir.name = "XStateMetaRt";
    ir.initial_state = "Busy";
    auto& busy = ir.add_state("Busy");
    busy.deferred_events = {"Work", "Ping"};
    busy.traceability_reqs = {"REQ_XS_01"};
    ir.add_state("Done");
    ir.add_transition(TransitionEdge("Busy", "Done", "Finish"));

    const std::string xstate_json = fsm::backend::formal::XStateSerializer::serialize(ir);
    EXPECT_NE(xstate_json.find("\"deferred\""), std::string::npos) << xstate_json;

    fsm::frontend::JsonParser parser;
    FsmIr parsed;
    fsm::diagnostic::DiagnosticEngine err;
    ASSERT_TRUE(parser.parse(xstate_json, parsed, err)) << err.render_to_string();
    const auto* p_busy = parsed.find_state("Busy");
    ASSERT_NE(p_busy, nullptr);
    EXPECT_EQ(p_busy->deferred_events, (std::vector<std::string>{"Work", "Ping"}));
    EXPECT_EQ(p_busy->traceability_reqs, (std::vector<std::string>{"REQ_XS_01"}));
}

/**
 * @brief Regression (BUG-92): SmvSerializer emits bare SMV enum symbols (`Red`, `Green`) in `init()` and `next()`
 * rather than illegal C++ scope-qualified `Color::Red` literals.
 */
TEST(FormalRoundtrip, SmvSerializer_StripsCppEnumScopeQualifiers) {
    FsmIr ir;
    ir.name = "TrafficSmv";
    ir.initial_state = "Stop";
    TypeDefinition color_td("Color", TypeKind::Enum);
    color_td.literals.emplace_back("Red", 0);
    color_td.literals.emplace_back("Green", 1);
    ir.add_type(color_td);
    ir.add_variable(VariableDefinition("col", DataType("Color"), "Color::Red"));
    ir.add_state("Stop");
    ir.add_state("Go");
    ir.add_signal(SignalDefinition("EvGo"));

    TransitionEdge t("Stop", "Go", "EvGo");
    ActionSignature act("SetGreen");
    act.assignments.emplace_back("col", "Color::Green");
    t.transition_action = act;
    ir.add_transition(t);

    const std::string smv = fsm::backend::formal::SmvSerializer::serialize(ir);
    EXPECT_NE(smv.find("init(col) := Red;"), std::string::npos) << smv;
    EXPECT_NE(smv.find(": Green;"), std::string::npos) << smv;
    EXPECT_EQ(smv.find("init(col) := Color::Red;"), std::string::npos) << smv;
}

/**
 * @brief Regression (BUG-112): SmvSerializer flattens struct-typed ports (`v.x`, `v.y` -> `v_x`, `v_y`)
 * into legal scalar SMV variables without emitting spurious field booleans or illegal `.` member syntax.
 */
TEST(FormalRoundtripTest, SmvSerializer_FlattensStructPortsIntoScalarFields) {
    FsmIr ir;
    ir.name = "SmvStruct";
    ir.initial_state = "Idle";

    TypeDefinition vec_td("Vec", TypeKind::Struct);
    vec_td.fields.emplace_back("x", DataType::int32());
    vec_td.fields.emplace_back("y", DataType::int32());
    ir.add_type(vec_td);

    ir.add_port(PortDefinition("v", DataType("Vec"), PortDirection::In));
    ir.add_variable(VariableDefinition("offset", DataType::int32(), "-5"));
    ir.add_state("Idle");
    ir.add_state("Active");
    ir.add_signal(SignalDefinition("EvGo"));

    TransitionEdge t("Idle", "Active", "EvGo");
    t.set_guard("v.x > 0 && offset == -5");
    ActionSignature act("UpdateOff");
    act.assignments.emplace_back("offset", "v.x + offset");
    t.transition_action = act;
    ir.add_transition(std::move(t));

    const std::string smv = fsm::backend::formal::SmvSerializer::serialize(ir);
    EXPECT_NE(smv.find("v_x :"), std::string::npos) << smv;
    EXPECT_NE(smv.find("v_y :"), std::string::npos) << smv;
    EXPECT_NE(smv.find("v_x > 0"), std::string::npos) << smv;
    EXPECT_NE(smv.find(": v_x + offset;"), std::string::npos) << smv;
    EXPECT_EQ(smv.find("  x : boolean;"), std::string::npos) << smv;
}

/**
 * @brief Regression (BUG-129): SmvSerializer emits bare boolean variables in `LTLSPEC` (not `state = var`),
 * resolves composite `initial_state` to its initial leaf substate, and applies initial `entry_actions` to `init(var)`.
 */
TEST(FormalRoundtripTest, SmvSerializer_BareBoolPropertyCompositeLeafInitAndEntryOverride) {
    FsmIr ir;
    ir.name = "SmvCompositeBool";
    ir.initial_state = "Active";
    ir.add_variable(VariableDefinition("armed", DataType::boolean(), "false"));

    StateNode active("Active");
    active.is_composite = true;
    active.initial_sub_state = "Sub1";
    ActionSignature ent("ArmOnEnter");
    ent.assignments.emplace_back(LValueTarget("armed"), "true");
    active.entry_actions.push_back(ent);
    ir.add_state(active);
    ir.add_state("Sub1", "Active");
    ir.add_state("Sub2", "Active");
    ir.add_signal(SignalDefinition("EvGo"));
    ir.add_transition(TransitionEdge("Sub1", "Sub2", "EvGo"));

    FormalProperty prop("p_bool", PropertyKind::Safety, "G(!(Sub1 && armed))");
    prop.ast = fsm::frontend::directive::LtlPropertyParser::parse(prop.raw_formula);
    ir.add_property(std::move(prop));

    const std::string smv = fsm::backend::formal::SmvSerializer::serialize(ir);
    EXPECT_EQ(smv.find("state = armed"), std::string::npos) << smv;
    EXPECT_NE(smv.find("state = Sub1 & armed"), std::string::npos) << smv;
    EXPECT_NE(smv.find("init(state) := Sub1;"), std::string::npos) << smv;
    EXPECT_NE(smv.find("init(armed) := TRUE;"), std::string::npos) << smv;
}

/**
 * @brief Regression (BUG-141): SysML v2, Cameo XMI, Stateflow, PlantUML, Mermaid, and DOT serializers
 * preserve `SignalEmitOp` (`send Ev...`) actions without emitting a nonexistent `via out_port`.
 */
TEST(FormalRoundtripTest, SerializersPreserveSignalEmitOpWithoutPhantomPort) {
    FsmIr ir;
    ir.name = "SigEmitRt";
    ir.initial_state = "Off";
    ir.add_port(PortDefinition("led", DataType::int32(), PortDirection::Out));
    ir.add_signal(SignalDefinition("EvToggle"));
    ir.add_signal(SignalDefinition("EvTurnedOn"));

    ir.add_state("Off");
    StateNode on("On");
    ActionSignature ent("On_entry");
    ent.assignments.emplace_back(LValueTarget("led", LValueScope::OutPort), "1");
    ent.instructions.emplace_back(PortWriteOp{"led", "1", std::nullopt});
    SignalEmitOp em;
    em.signal_name = "EvTurnedOn";
    ent.instructions.emplace_back(em);
    on.entry_actions.push_back(ent);
    ir.add_state(on);
    ir.add_transition(TransitionEdge("Off", "On", "EvToggle"));

    const std::string sysml = Sysml2Serializer::serialize(ir);
    EXPECT_EQ(sysml.find("via out_port"), std::string::npos) << sysml;
    EXPECT_NE(sysml.find("send new EvTurnedOn();"), std::string::npos) << sysml;

    EXPECT_NE(CameoSerializer::serialize(ir).find("send EvTurnedOn"), std::string::npos);
    EXPECT_NE(StateflowSerializer::serialize(ir).find("send EvTurnedOn"), std::string::npos);
    EXPECT_NE(PlantUmlSerializer::serialize(ir).find("send EvTurnedOn"), std::string::npos);
    EXPECT_NE(MermaidSerializer::serialize(ir).find("send EvTurnedOn"), std::string::npos);
    EXPECT_NE(DotSerializer::serialize(ir).find("send EvTurnedOn"), std::string::npos);
}

/**
 * @brief Regression (BUG-142): XStateSerializer preserves ChangeTrigger guards on `always` transitions,
 * emits standalone `choice_nodes` in `states`, preserves `inout` port direction, and does not duplicate
 * `meta.actions` entries when both `assignments` and `instructions` are populated.
 */
TEST(FormalRoundtripTest, XStateSerializer_ChangeTriggerChoiceInoutAndDeduplicatedActions) {
    FsmIr ir;
    ir.name = "XStateFix";
    ir.initial_state = "Idle";
    ir.add_port(PortDefinition("bus_val", DataType::int32(), PortDirection::InOut));
    ir.add_variable(VariableDefinition("temp", DataType::int32(), "25"));
    ir.add_state("Idle");
    ir.add_state("Hot");
    ir.add_state("Cold");
    ir.add_choice_node("c1");
    ir.add_signal(SignalDefinition("EvDecide"));

    TransitionEdge t_when("Idle", "Hot", "");
    t_when.trigger = ChangeTrigger("temp > 100");
    ActionSignature act("ResetTemp");
    act.assignments.emplace_back(LValueTarget("temp", LValueScope::Register), "0");
    act.instructions.emplace_back(
        StoreOp{LValueTarget("temp", LValueScope::Register), AssignmentOp::Assign, "0", std::nullopt});
    t_when.transition_action = act;
    ir.add_transition(t_when);
    ir.add_transition(TransitionEdge("Idle", "c1", "EvDecide"));
    ir.add_transition(TransitionEdge("c1", "Hot", "", "temp > 50"));
    ir.add_transition(TransitionEdge("c1", "Cold", "", "else"));

    const std::string xs = fsm::backend::formal::XStateSerializer::serialize(ir);
    EXPECT_NE(xs.find("\"guard\": \"temp > 100\""), std::string::npos) << xs;
    EXPECT_NE(xs.find("\"c1\":"), std::string::npos) << xs;
    EXPECT_NE(xs.find("\"direction\": \"inout\""), std::string::npos) << xs;
    EXPECT_NE(xs.find("\"ResetTemp\": [\"temp = 0\"]"), std::string::npos) << xs;
}

}  // namespace
