/**
 * @file test_cpp_model_emitter.cpp
 * @brief Unit verification suite for C++ model emitter syntax generation.
 *
 * Test Intent:
 * Verify that CppModelEmitter correctly serializes partitioned domain structures
 * (InPorts, OutPorts, Registers, Services), typed signals with payload validators,
 * state lifecycle hooks, requirement traceability annotations, priority-ordered
 * transition tables, and EFSM guard expressions.
 */

#include <gtest/gtest.h>

#include <sstream>
#include <string>

#include "fsm/backend/cpp/cpp_backend_validator.hpp"
#include "fsm/backend/cpp/cpp_generator.hpp"
#include "fsm/backend/cpp/cpp_model_emitter.hpp"
#include "fsm/backend/cpp/cpp_options.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/middleend/passes/choice_inlining_pass.hpp"
#include "fsm/middleend/passes/orthogonal_product_pass.hpp"

using namespace fsm::backend::cpp;
using namespace fsm::backend;
using namespace fsm::ir;

namespace {

FsmIr create_sample_ir() {
    FsmIr model;
    model.name = "DeviceController";
    model.package = "test_ns";

    model.initial_state = "Idle";

    // InPorts
    PortDefinition in_p("sensor_val", "float", PortDirection::In);
    in_p.min_value = 0.0;
    in_p.max_value = 100.0;
    in_p.constraint = "self >= 0.0 and self <= 100.0";
    model.ports.push_back(in_p);

    // OutPorts
    PortDefinition out_p("actuator_cmd", "float", PortDirection::Out);
    model.ports.push_back(out_p);

    // Registers
    model.variables.emplace_back("retry_count", "uint32_t", "0");

    // Events
    model.add_event("StartCmd");
    model.add_event("StopCmd");

    // States
    StateNode st_idle{"Idle"};
    model.states.push_back(st_idle);

    StateNode st_running{"Running"};
    st_running.deferred_events.emplace_back("StartCmd");
    model.states.push_back(st_running);

    // Guards
    GuardModel gd_safe{"IsSafeToStart", "IsSafeToStart", "in.sensor_val > 10.0f", "in.sensor_val > 10.0f"};
    model.guards.push_back(gd_safe);

    // Actions
    ActionModel ac_init{"InitializeHardware"};
    model.actions.push_back(ac_init);

    // Transitions
    TransitionEdge t1;
    t1.source = "Idle";
    t1.target = "Running";
    t1.event = "StartCmd";
    t1.guard = "IsSafeToStart";
    t1.set_action("InitializeHardware");
    t1.priority = 1;
    model.transitions.push_back(t1);

    TransitionEdge t2;
    t2.source = "Running";
    t2.target = "Idle";
    t2.event = "StopCmd";
    t2.priority = 2;
    model.transitions.push_back(t2);

    return model;
}

}  // namespace

/**
 * @brief Verify C++ emission of partitioned domain structures (ports, signals, states, transitions).
 * @scenario Emit complete FsmIr model containing ports, signals, and states to modern C++ header.
 * @expected Generated header contains segregated namespace declarations for ports, signals, and states.
 */
TEST(CppModelEmitter, PartitionedDomainStructures_EmittedCorrectly) {
    auto model = create_sample_ir();

    std::ostringstream out;
    CppModelEmitter::emit_domain_structures(out, model);
    std::string str = out.str();

    // Verify InPorts struct & constraint comments and validate_contracts()
    EXPECT_NE(str.find("struct DeviceControllerInPorts {"), std::string::npos);
    EXPECT_NE(str.find("float sensor_val{0.0}; // assert: self >= 0.0 and self <= 100.0"), std::string::npos);
    EXPECT_NE(str.find("[[nodiscard]] constexpr bool validate_contracts() const noexcept"), std::string::npos);
    EXPECT_NE(str.find("(sensor_val >= 0 && sensor_val <= 100)"), std::string::npos);

    // Verify OutPorts struct
    EXPECT_NE(str.find("struct DeviceControllerOutPorts {"), std::string::npos);
    EXPECT_NE(str.find("float actuator_cmd{0.0};"), std::string::npos);

    // Verify Registers struct
    EXPECT_NE(str.find("struct DeviceControllerRegisters {"), std::string::npos);
    EXPECT_NE(str.find("uint32_t retry_count{0};"), std::string::npos);

    // Verify Services struct (abstract RPC interface)
    EXPECT_NE(str.find("struct DeviceControllerServices {"), std::string::npos);
    EXPECT_NE(str.find("virtual void InitializeHardware()"), std::string::npos);
}

/**
 * @brief Verify C++ emission of strongly-typed signal structs with inline validator predicates.
 * @scenario Emit signals with attributes having range and assert constraints.
 * @expected Generated signal structs include validate() methods enforcing constraints.
 */
TEST(CppModelEmitter, TypedSignalPayloads_EmittedWithValidators) {
    FsmIr model;
    model.name = "TelemetryFSM";

    SignalDefinition sig("EvTelemetry");
    sig.attributes.emplace_back("len", "uint32_t", "0");
    sig.attributes.emplace_back("ptr", "const uint8_t*", "nullptr");
    sig.validators.emplace_back("len > 0");
    sig.validators.emplace_back("ptr != nullptr");
    model.add_signal(sig);

    std::ostringstream out;
    CppModelEmitter::emit_events(out, model);
    std::string str = out.str();

    EXPECT_NE(str.find("struct EvTelemetry {"), std::string::npos);
    EXPECT_NE(str.find("uint32_t len{0};"), std::string::npos);
    EXPECT_NE(str.find("const uint8_t* ptr{nullptr};"), std::string::npos);
    EXPECT_NE(str.find("constexpr explicit EvTelemetry(uint32_t len_, const uint8_t* ptr_)"), std::string::npos);
    EXPECT_NE(str.find("[[nodiscard]] constexpr bool is_valid() const noexcept"), std::string::npos);
    EXPECT_NE(str.find("(len > 0) && (ptr != nullptr)"), std::string::npos);
}

/**
 * @brief Verify C++ emission of state lifecycle hooks (on_enter, on_exit) and requirement annotations.
 * @scenario Emit states declaring entry/exit actions and traceability tags.
 * @expected State struct definitions include typed on_enter and on_exit member function templates.
 */
TEST(CppModelEmitter, StatesLifecycleHooks_EmittedWithRequirements) {
    FsmIr model;
    model.name = "AerospaceFSM";
    model.initial_state = "Operating";

    StateNode st("Operating", "Operating");
    st.traceability_reqs.emplace_back("REQ-SAFE-01");
    st.traceability_reqs.emplace_back("REQ-REALTIME-02");
    st.entry_actions.emplace_back("ArmSensors", "ArmSensors");
    st.exit_actions.emplace_back("DisarmSensors", "DisarmSensors");
    st.time_invariant = "stay <= 100ms";
    model.add_state(st);

    std::ostringstream out;
    CppModelEmitter::emit_states(out, model);
    std::string str = out.str();

    // Check Traceability Doxygen Comments
    EXPECT_NE(str.find("/// @satisfies REQ-SAFE-01, REQ-REALTIME-02"), std::string::npos);

    // Check on_enter and on_exit lifecycle hooks
    EXPECT_NE(str.find("void on_enter(const InPorts& in, OutPorts& out, Registers& reg, Services& srv) const"),
              std::string::npos);
    EXPECT_NE(str.find("auto entry_action_0 = ArmSensors{};"), std::string::npos);
    EXPECT_NE(str.find("::fsm::call_action(entry_action_0, in, out, reg, srv);"), std::string::npos);
    EXPECT_NE(str.find("void on_exit(const InPorts& in, OutPorts& out, Registers& reg, Services& srv) const"),
              std::string::npos);
    EXPECT_NE(str.find("auto exit_action_0 = DisarmSensors{};"), std::string::npos);
    EXPECT_NE(str.find("::fsm::call_action(exit_action_0, in, out, reg, srv);"), std::string::npos);

    // Check Time Invariant
    EXPECT_NE(str.find("/// @invariant stay <= 100ms"), std::string::npos);
    EXPECT_NE(str.find("static constexpr std::string_view time_invariant = \"stay <= 100ms\";"), std::string::npos);
}

/**
 * @brief Verify the C++ backend rejects structural IR that has not been lowered.
 * @scenario Validate a parallel state with an unsupported do_activity declaration.
 * @expected Validation reports stable backend diagnostics for every unsupported feature.
 */
TEST(CppBackendValidator, UnloweredStructuralFeatures_AreRejectedBeforeEmission) {
    FsmIr model;
    model.name = "UnsupportedStructure";
    model.initial_state = "ParallelRoot";
    model.add_state("ParallelRoot", "", StateKind::Parallel);
    model.add_state(StateNode{"Worker", "", "ParallelRoot", StateKind::Atomic});
    model.add_state("TermState", "", StateKind::Terminate);

    fsm::diagnostic::DiagnosticEngine diagnostics;
    EXPECT_FALSE(CppBackendValidator::validate_model(model, diagnostics));
    ASSERT_EQ(diagnostics.get_diagnostics().size(), 2u);
    EXPECT_EQ(diagnostics.get_diagnostics()[0].code, "ECPP001");
    EXPECT_EQ(diagnostics.get_diagnostics()[1].code, "ECPP005");
}

TEST(CppBackendValidator, DoActivity_IsAcceptedByCxxBackend) {
    FsmIr model;
    model.name = "ActivityModel";
    model.initial_state = "Active";
    model.add_state("Active");
    model.find_state_mut("Active")->do_activity = "background_worker";

    fsm::diagnostic::DiagnosticEngine diagnostics;
    EXPECT_TRUE(CppBackendValidator::validate_model(model, diagnostics));
    EXPECT_TRUE(diagnostics.get_diagnostics().empty());
}

/**
 * @brief Verify the C++ backend accepts an already lowered atomic model.
 * @scenario Validate a single-state model without unsupported structural features.
 * @expected Validation succeeds without producing diagnostics.
 */
TEST(CppBackendValidator, AtomicModel_IsAcceptedByCxxBackend) {
    FsmIr model;
    model.name = "AtomicModel";
    model.initial_state = "Idle";
    model.add_state("Idle");

    fsm::diagnostic::DiagnosticEngine diagnostics;
    EXPECT_TRUE(CppBackendValidator::validate_model(model, diagnostics));
    EXPECT_TRUE(diagnostics.get_diagnostics().empty());
}

/**
 * @brief Verify the C++ backend rejects IR time triggers without supported lowering.
 * @scenario Validate an absolute-time transition that has no generated clock scheduling path.
 * @expected The transition produces the ECPP008 backend contract diagnostic.
 */
TEST(CppBackendValidator, AbsoluteTimeTrigger_IsRejectedUntilClockLoweringExists) {
    FsmIr model;
    model.name = "TimedModel";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Running");

    TransitionEdge at_transition("at", "Idle", "Running", SignalTrigger{});
    at_transition.trigger = TimeTrigger{TimeTriggerKind::At, 30};
    model.add_transition(at_transition);

    fsm::diagnostic::DiagnosticEngine diagnostics;
    EXPECT_FALSE(CppBackendValidator::validate_model(model, diagnostics));
    ASSERT_EQ(diagnostics.get_diagnostics().size(), 1u);
    EXPECT_EQ(diagnostics.get_diagnostics().front().code, "ECPP008");
}

/**
 * @brief Verify the C++ backend rejects unlowered Fork and Join pseudostates.
 * @scenario Model contains Fork and Join StateNodes without prior lowering.
 * @expected Validation reports ECPP002 and ECPP003 diagnostics.
 */
TEST(CppBackendValidator, ForkAndJoinPseudostates_AreRejectedByCxxBackend) {
    FsmIr model;
    model.name = "UnloweredForkJoinModel";
    model.initial_state = "Idle";
    model.add_state("Idle");

    StateNode fork_s("ForkNode");
    fork_s.kind = StateKind::Fork;
    model.add_state(fork_s);

    StateNode join_s("JoinNode");
    join_s.kind = StateKind::Join;
    model.add_state(join_s);

    fsm::diagnostic::DiagnosticEngine diagnostics;
    EXPECT_FALSE(CppBackendValidator::validate_model(model, diagnostics));
    ASSERT_EQ(diagnostics.get_diagnostics().size(), 2u);
    EXPECT_EQ(diagnostics.get_diagnostics()[0].code, "ECPP002");
    EXPECT_EQ(diagnostics.get_diagnostics()[1].code, "ECPP003");
}

/**
 * @brief Verify the C++ backend rejects unlowered multi-target and multi-source transitions.
 * @scenario Model contains transitions with multi-target or multi-source endpoints that
 *           were not lowered into product-state transitions.
 * @expected Validation reports ECPP009 and ECPP010 diagnostics.
 */
TEST(CppBackendValidator, MultiTargetAndMultiSourceTransitions_AreRejectedByCxxBackend) {
    FsmIr model;
    model.name = "MultiEndpointModel";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("S1");
    model.add_state("S2");
    model.add_state("S3");

    TransitionEdge t_multi_tgt("t_fork", "Idle", "S1", SignalTrigger("Ev1"));
    t_multi_tgt.target_ids = {"S1", "S2"};
    model.add_transition(t_multi_tgt);

    TransitionEdge t_multi_src("t_join", "S1", "S3", SignalTrigger("Ev2"));
    t_multi_src.source_ids = {"S1", "S2"};
    model.add_transition(t_multi_src);

    fsm::diagnostic::DiagnosticEngine diagnostics;
    EXPECT_FALSE(CppBackendValidator::validate_model(model, diagnostics));
    ASSERT_EQ(diagnostics.get_diagnostics().size(), 2u);
    EXPECT_EQ(diagnostics.get_diagnostics()[0].code, "ECPP009");
    EXPECT_EQ(diagnostics.get_diagnostics()[1].code, "ECPP010");
}

/**
 * @brief Verify that CppGenerator inlines Choice states declared directly in model.states.
 * @scenario Model has Choice in model.states (choice_nodes list is empty).
 * @expected CppGenerator::generate_header runs ChoiceInliningPass and successfully generates C++ header without
 * throwing ECPP004.
 */
TEST(CppGenerator, ChoiceInStateList_IsInlinedAutomaticallyBeforeValidation) {
    FsmIr model;
    model.name = "AutoInlinedChoiceFsm";
    model.initial_state = "Idle";
    model.add_state("Idle");

    StateNode choice_st("DecisionPoint");
    choice_st.kind = StateKind::Choice;
    model.add_state(choice_st);

    model.add_state("TargetA");
    model.add_state("TargetB");

    model.signals.emplace_back("EvCheck");

    // Incoming transition
    model.add_transition(TransitionEdge("Idle", "DecisionPoint", "EvCheck"));

    // Outgoing transitions with guards
    TransitionEdge t_ok("DecisionPoint", "TargetA", "");
    t_ok.guard = "IsOk";
    model.add_transition(t_ok);

    TransitionEdge t_fail("DecisionPoint", "TargetB", "");
    t_fail.guard = "else";
    model.add_transition(t_fail);

    model.guards.emplace_back("IsOk");

    GeneratorOptions opts;
    opts.standalone = false;

    // Unlowered choice pseudostate is rejected by CppGenerator (strict layering: lowering belongs to middleend)
    EXPECT_THROW((void)CppGenerator::generate_header(model, opts), std::invalid_argument);

    fsm::diagnostic::DiagnosticEngine diag;
    fsm::middleend::passes::ChoiceInliningPass choice_pass;
    ASSERT_TRUE(choice_pass.run(model, diag));

    EXPECT_NO_THROW({
        std::string code = CppGenerator::generate_header(model, opts);
        EXPECT_FALSE(code.empty());
        EXPECT_NE(code.find("TargetA"), std::string::npos);
        EXPECT_NE(code.find("TargetB"), std::string::npos);
        EXPECT_EQ(code.find("struct else"), std::string::npos);
        EXPECT_EQ(code.find("struct default"), std::string::npos);
    });
}

/**
 * @brief Verify that choice branches with [else] or [default] do not emit 'struct else' or 'struct default'.
 */
TEST(CppModelEmitter, ElseAndDefaultGuards_DoNotEmitReservedKeywordGuardStructs) {
    FsmIr model;
    model.name = "ElseGuardMachine";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("BranchA");
    model.add_state("BranchB");
    model.add_state("BranchC");

    TransitionEdge t1("Idle", "BranchA", "EvBranch");
    t1.guard = "ConditionX";
    model.add_transition(t1);

    TransitionEdge t2("Idle", "BranchB", "EvBranch");
    t2.guard = "else";
    model.add_transition(t2);

    TransitionEdge t3("Idle", "BranchC", "EvBranch");
    t3.guard = "default";
    model.add_transition(t3);

    model.guards.emplace_back("ConditionX");

    GeneratorOptions opts;
    opts.standalone = false;
    std::string code = CppGenerator::generate_header(model, opts);

    EXPECT_EQ(code.find("struct else"), std::string::npos);
    EXPECT_EQ(code.find("struct default"), std::string::npos);
    EXPECT_NE(code.find("::fsm::row<Idle, EvBranch, BranchB>"), std::string::npos);
    EXPECT_NE(code.find("::fsm::row<Idle, EvBranch, BranchC>"), std::string::npos);
    EXPECT_NE(code.find("::fsm::row<Idle, EvBranch, BranchA>::when<ConditionX>"), std::string::npos);
}

/**
 * @brief Verify the C++ emitter maps constant after/every triggers to runtime timer events.
 * @scenario Emit transitions with fixed-duration after and every IR triggers.
 * @expected The transition table contains after_ms and every_ms event types.
 */
TEST(CppModelEmitter, ConstantTimeTriggers_EmitRuntimeTimerEvents) {
    FsmIr model;
    model.name = "TimedEmitter";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Running");

    TransitionEdge after_transition("after", "Idle", "Running", SignalTrigger{});
    after_transition.trigger = TimeTrigger{TimeTriggerKind::After, 10};
    TransitionEdge every_transition("every", "Idle", "Running", SignalTrigger{});
    every_transition.trigger = TimeTrigger{TimeTriggerKind::Every, 20};
    model.add_transition(after_transition);
    model.add_transition(every_transition);

    GeneratorOptions options;
    options.standalone = false;
    options.target_namespace = "timed_test";
    const auto generated = CppGenerator::generate_header(model, options);

    EXPECT_NE(generated.find("::fsm::after_ms<10>"), std::string::npos);
    EXPECT_NE(generated.find("::fsm::every_ms<20>"), std::string::npos);
}

/**
 * @brief Verify the C++ generator lowers parallel regions into product states.
 * @scenario Generate a header from two orthogonal regions with two states each.
 * @expected Generated C++ contains Cartesian product states and omits the original region leaves.
 */
TEST(CppGenerator, ParallelRegions_AreLoweredBeforeEmission) {
    FsmIr model;
    model.name = "ParallelController";
    model.initial_state = "DualChannel";

    auto& parallel = model.add_state("DualChannel", "", StateKind::Parallel);
    OrthogonalRegion first_region;
    first_region.id = "First";
    first_region.name = "First";
    first_region.initial_state_id = "FirstIdle";
    first_region.state_ids = {"FirstIdle", "FirstActive"};
    OrthogonalRegion second_region;
    second_region.id = "Second";
    second_region.name = "Second";
    second_region.initial_state_id = "SecondIdle";
    second_region.state_ids = {"SecondIdle", "SecondActive"};
    parallel.orthogonal_regions = {first_region, second_region};

    model.add_state("FirstIdle", "First");
    model.add_state("FirstActive", "First");
    model.add_state("SecondIdle", "Second");
    model.add_state("SecondActive", "Second");

    GeneratorOptions options;
    options.standalone = false;
    options.target_namespace = "parallel_test";

    // Unlowered parallel region is rejected by CppGenerator (strict layering: lowering belongs to middleend)
    EXPECT_THROW((void)CppGenerator::generate_header(model, options), std::invalid_argument);

    fsm::diagnostic::DiagnosticEngine diag;
    fsm::middleend::passes::OrthogonalProductPass product_pass;
    ASSERT_TRUE(product_pass.run(model, diag));

    const auto generated = CppGenerator::generate_header(model, options);

    EXPECT_NE(generated.find("DualChannel_FirstIdle_SecondIdle"), std::string::npos);
    EXPECT_EQ(generated.find("struct FirstIdle {"), std::string::npos);
    EXPECT_EQ(generated.find("struct SecondIdle {"), std::string::npos);
}

/**
 * @brief Verify C++ emission of transition tables sorted by descending priority.
 * @scenario Emit model with multiple transitions with varying priorities.
 * @expected Generated transition_table type list orders rows deterministically by priority.
 */
TEST(CppModelEmitter, TransitionTable_EmittedWithPriorityOrdering) {
    FsmIr model;
    model.name = "PrioFsm";
    model.initial_state = "Idle";

    StateNode idle("Idle");
    model.add_state(idle);
    StateNode running("Running");
    model.add_state(running);
    StateNode fault("Fault");
    model.add_state(fault);

    // High priority transition (precedence 1)
    TransitionEdge t_high("t2", "Idle", "Fault", SignalTrigger("EvTick"));
    t_high.priority = 1;
    model.add_transition(t_high);

    // Low priority transition (precedence 100)
    TransitionEdge t_low("t1", "Idle", "Running", SignalTrigger("EvTick"));
    t_low.priority = 100;
    model.add_transition(t_low);

    std::ostringstream out;
    GeneratorOptions opts;
    CppModelEmitter::emit_transition_table(out, model, opts);
    std::string str = out.str();

    // Check transition ordering in table (t_high to Fault must appear before t_low to Running)
    auto pos_high = str.find("fsm::row<Idle, EvTick, Fault>");
    auto pos_low = str.find("fsm::row<Idle, EvTick, Running>");
    ASSERT_NE(pos_high, std::string::npos);
    ASSERT_NE(pos_low, std::string::npos);
    EXPECT_LT(pos_high, pos_low);
}

/**
 * @brief Verify automated C++ emission of resolved EFSM guard lambda functions.
 * @scenario Emit model containing relational guard expressions on port and state variables.
 * @expected Generated guard structs contain evaluatable constexpr or inline boolean expressions.
 */
TEST(CppModelEmitter, EfsmResolvedGuards_EmittedCorrectly) {
    FsmIr model;
    model.name = "BatteryManager";
    model.initial_state = "Idle";
    model.add_state("Idle");

    GuardModel guard_item("battery_check", "Battery above threshold", "in.soc > 30.0f && !reg.is_faulty",
                          "in.soc > 30.0f && !reg.is_faulty");
    model.guards.push_back(guard_item);

    GeneratorOptions opts;
    opts.include_stubs = true;

    std::ostringstream out;
    CppModelEmitter::emit_guards(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("struct battery_check {"), std::string::npos);
    EXPECT_NE(str.find("return in.soc > 30.0f && !reg.is_faulty;"), std::string::npos);
}

/**
 * @brief Verify C++ emission of SysML v2 / formal IR Enums and Struct definitions.
 * @scenario Emit model containing custom enum definitions and composite struct definitions.
 * @expected Generated header declares scoped enum classes and C++ struct types.
 */
TEST(CppModelEmitter, EnumAndStructDefinitions_EmittedCorrectly) {
    FsmIr model;
    model.name = "NavigationComputer";
    model.initial_state = "Idle";
    model.add_state("Idle");

    // Enum
    EnumDefinition flight_mode("FlightMode", "uint16_t", "Operational flight mode");
    flight_mode.add_literal(EnumLiteral{"Standby", 0, "Idle on ground"});
    flight_mode.add_literal(EnumLiteral{"EnRoute", 10, "Cruising waypoint navigation"});
    flight_mode.add_literal(EnumLiteral{"Approach", 20, "Instrument landing approach"});
    model.add_enum(flight_mode);

    // Struct
    StructDefinition waypoint("Waypoint", false, "Navigation waypoint coordinate");
    StructField lat{"lat", "double", "0.0"};
    lat.description = "Latitude in degrees";
    waypoint.add_field(lat);

    StructField lon{"lon", "double", "0.0"};
    lon.description = "Longitude in degrees";
    waypoint.add_field(lon);

    StructField alt{"alt_m", "float", "1000.0f"};
    alt.description = "Target altitude in meters";
    waypoint.add_field(alt);

    StructField fly{"is_flyover", "bool", "false"};
    fly.description = "Flyover vs flyby";
    waypoint.add_field(fly);
    model.add_struct(waypoint);

    std::ostringstream out;
    GeneratorOptions opts;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    // Verify Enum class and to_string
    EXPECT_NE(str.find("enum class FlightMode : uint16_t {"), std::string::npos);
    EXPECT_NE(str.find("Standby = 0, // Idle on ground"), std::string::npos);
    EXPECT_NE(str.find("EnRoute = 10, // Cruising waypoint navigation"), std::string::npos);
    EXPECT_NE(str.find("Approach = 20 // Instrument landing approach"), std::string::npos);
    EXPECT_NE(str.find("constexpr std::string_view to_string(FlightMode val) noexcept"), std::string::npos);
    EXPECT_NE(str.find("case FlightMode::Standby: return \"Standby\";"), std::string::npos);

    // Verify Struct and equality operators
    EXPECT_NE(str.find("struct Waypoint {"), std::string::npos);
    EXPECT_NE(str.find("double lat{0.0}; // Latitude in degrees"), std::string::npos);
    EXPECT_NE(str.find("float alt_m{1000.0f}; // Target altitude in meters"), std::string::npos);
    EXPECT_NE(str.find("bool is_flyover{false}; // Flyover vs flyby"), std::string::npos);
    EXPECT_NE(str.find("bool operator==(const Waypoint& other) const noexcept"), std::string::npos);
    EXPECT_NE(str.find("lat == other.lat &&"), std::string::npos);
}

/**
 * @brief Verify C++ emission of modern fluent factory aliases (make_fsm, make_thread_safe_fsm).
 * @scenario Emit model with default factory options.
 * @expected Generated header provides type aliases and make_fsm convenience factory functions.
 */
TEST(CppModelEmitter, FluentFactoryAliases_EmittedCorrectly) {
    auto model = create_sample_ir();

    std::ostringstream out;
    GeneratorOptions opts;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("using DeviceController = ::fsm::make_fsm<"), std::string::npos);
    EXPECT_NE(str.find("::fsm::with_initial_state<Idle>"), std::string::npos);
    EXPECT_NE(str.find("::fsm::with_ports<DeviceControllerInPorts, DeviceControllerOutPorts>"), std::string::npos);
    EXPECT_NE(str.find("::fsm::with_registers<DeviceControllerRegisters>"), std::string::npos);
    EXPECT_NE(str.find("::fsm::with_services<DeviceControllerServices>"), std::string::npos);
    EXPECT_NE(str.find("::fsm::with_observer<::fsm::no_observer>"), std::string::npos);

    EXPECT_NE(str.find("using ThreadSafeDeviceController = ::fsm::make_thread_safe_fsm<"), std::string::npos);
    EXPECT_NE(str.find("using SpscDeviceController = ::fsm::make_spsc_fsm<"), std::string::npos);
    EXPECT_NE(str.find("::fsm::with_queue_capacity<64>"), std::string::npos);
}

/**
 * @brief Verify C++ emission of Doxygen requirement traceability annotations (@satisfies).
 * @scenario Emit model with formal traceability requirement tags on states and transitions.
 * @expected Emitted structs include standard @satisfies Doxygen comments.
 */
TEST(CppModelEmitter, DoxygenTraceabilityAnnotations_EmittedCorrectly) {
    FsmIr model;
    model.name = "MissionComputer";
    model.initial_state = "Idle";
    model.satisfies_reqs = {"REQ-SYS-001", "REQ-SYS-002"};

    StateNode idle{"Idle"};
    idle.traceability_reqs = {"REQ-STATE-IDLE"};
    model.states.push_back(idle);

    std::ostringstream out;
    GeneratorOptions opts;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    // Verify state Doxygen contains @trace and @satisfies
    EXPECT_NE(str.find("* @trace REQ-STATE-IDLE"), std::string::npos);
    EXPECT_NE(str.find("* @satisfies REQ-STATE-IDLE"), std::string::npos);

    // Verify FSM alias Doxygen contains @trace and @satisfies
    EXPECT_NE(str.find("* @trace REQ-SYS-001"), std::string::npos);
    EXPECT_NE(str.find("* @satisfies REQ-SYS-001"), std::string::npos);
    EXPECT_NE(str.find("* @trace REQ-SYS-002"), std::string::npos);
    EXPECT_NE(str.find("* @satisfies REQ-SYS-002"), std::string::npos);
}

/**
 * @brief Verify C++ emission of action assignment stubs reading from InPorts.
 * @scenario An action with assignment `out.power = in.temp * 2.0f`.
 * @expected Action operator overloads include uncommented `const InPorts& in` parameter.
 */
TEST(CppModelEmitter, ActionAssignments_ReadingFromInPorts_EmitsUncommentedInParam) {
    FsmIr model;
    model.name = "ThermostatControl";
    model.initial_state = "Idle";

    PortDefinition in_p("temp", "float", PortDirection::In);
    model.ports.push_back(in_p);
    PortDefinition out_p("power", "float", PortDirection::Out);
    model.ports.push_back(out_p);

    ActionModel act("ComputePower");
    model.actions.push_back(act);

    StateNode st_idle{"Idle"};
    StateNode st_active{"Active"};
    model.states.push_back(st_idle);
    model.states.push_back(st_active);

    TransitionEdge t;
    t.source = "Idle";
    t.target = "Active";
    t.event = "Start";
    ActionSignature act_sig("ComputePower");
    act_sig.assignments.push_back(ActionAssignment{"power", "in.temp * 2.0f"});
    t.transition_action = act_sig;
    model.transitions.push_back(t);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    // Verify operator overloads do not comment out `const InPorts& in`
    EXPECT_NE(str.find("void operator()(const InPorts& in, OutPorts& out, Registers& /*reg*/)"), std::string::npos);
    EXPECT_NE(str.find("out.power = in.temp * 2.0f;"), std::string::npos);
}

/**
 * @brief Verify emission of seq_ combinator for transitions with both condition and transition actions.
 */
TEST(CppModelEmitter, DualActionExecution_EmitsSeqCombinator) {
    FsmIr model;
    model.name = "DualActionMachine";
    model.initial_state = "Idle";

    StateNode st_idle{"Idle"};
    StateNode st_active{"Active"};
    model.states.push_back(st_idle);
    model.states.push_back(st_active);

    TransitionEdge t;
    t.source = "Idle";
    t.target = "Active";
    t.event = "Trigger";
    t.condition_action = ActionSignature("LogCondition");
    t.transition_action = ActionSignature("ExecuteTransition");
    model.transitions.push_back(t);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("::fsm::seq_<LogCondition, ExecuteTransition>"), std::string::npos);
}

/**
 * @brief Verify emission of do_activity lifecycle hook inside state struct.
 */
TEST(CppModelEmitter, DoActivityHook_EmittedInStateDefinition) {
    FsmIr model;
    model.name = "ActivityFsm";
    model.initial_state = "Running";

    StateNode running{"Running"};
    running.do_activity = "PollSensors";
    model.states.push_back(running);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("void do_activity(const InPorts& in, OutPorts& out, Registers& reg, Services& srv) const"),
              std::string::npos);
    EXPECT_NE(str.find("PollSensors"), std::string::npos);
}

/**
 * @brief Verify that relational guard expressions qualify variables with reg. and ports with in.
 */
TEST(CppModelEmitter, RelationalGuardExpressions_QualifiedWithDatapathAndPorts) {
    FsmIr model;
    model.name = "GuardFsm";
    model.initial_state = "S1";

    PortDefinition in_p("batteryLevel", "float", PortDirection::In);
    model.ports.push_back(in_p);

    model.variables.emplace_back("faultCount", "uint32_t", "0");

    StateNode s1{"S1"};
    StateNode s2{"S2"};
    model.states.push_back(s1);
    model.states.push_back(s2);

    TransitionEdge t;
    t.source = "S1";
    t.target = "S2";
    t.event = "EvTrigger";
    t.guard = "faultCount_lt_3";
    model.transitions.push_back(t);

    model.add_guard("faultCount_lt_3", "", "faultCount < 3", "faultCount < 3");
    model.add_guard("batteryCheck", "", "batteryLevel > 11.5", "batteryLevel > 11.5");

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("struct faultCount_lt_3"), std::string::npos);
    EXPECT_NE(str.find("return reg.faultCount < 3;"), std::string::npos);
    EXPECT_NE(str.find("struct batteryCheck"), std::string::npos);
    EXPECT_NE(str.find("return in.batteryLevel > 11.5;"), std::string::npos);
}

/**
 * @brief Verify that compound assignment operators (+=, -=) and OutPort scope are preserved.
 */
TEST(CppModelEmitter, CompoundAssignmentAndOutPortScope_EmittedCorrectly) {
    FsmIr model;
    model.name = "AssignFsm";
    model.initial_state = "S1";

    PortDefinition out_p("speedOut", "float", PortDirection::Out);
    model.ports.push_back(out_p);

    model.variables.emplace_back("counter", "uint32_t", "0");

    StateNode s1{"S1"};
    StateNode s2{"S2"};
    model.states.push_back(s1);
    model.states.push_back(s2);

    ActionModel act("do_increment");
    model.actions.push_back(act);

    TransitionEdge t;
    t.source = "S1";
    t.target = "S2";
    t.event = "EvStep";
    ActionSignature act_sig("do_increment");
    act_sig.assignments.push_back(
        ActionAssignment{LValueTarget{"counter", LValueScope::Register}, "5", AssignmentOp::AddAssign});
    act_sig.assignments.push_back(
        ActionAssignment{LValueTarget{"speedOut", LValueScope::OutPort}, "100", AssignmentOp::Assign});
    t.transition_action = act_sig;
    model.transitions.push_back(t);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("reg.counter += 5;"), std::string::npos);
    EXPECT_NE(str.find("out.speedOut = 100;"), std::string::npos);
}

/**
 * @brief Verify that signals with attributes emit default constructor alongside parameterized constructor.
 */
TEST(CppModelEmitter, SignalWithAttributes_EmitsDefaultAndParameterizedConstructors) {
    FsmIr model;
    model.name = "SignalModel";
    model.initial_state = "Idle";

    StateNode idle{"Idle"};
    model.states.push_back(idle);

    SignalDefinition sig("CmdThrottle");
    sig.attributes.emplace_back("level", DataType{"float"}, "0.0f");
    model.signals.push_back(sig);

    std::ostringstream out;
    GeneratorOptions opts;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("struct CmdThrottle {"), std::string::npos);
    EXPECT_NE(str.find("constexpr CmdThrottle() = default;"), std::string::npos);
    EXPECT_NE(str.find("constexpr explicit CmdThrottle(float level_) : level(std::move(level_)) {}"),
              std::string::npos);
}

/**
 * @brief Regression BUG-01: Lifecycle entry/exit actions with assignments must be emitted as
 * concrete assignment functors and not misclassified as external services.
 */
TEST(CppModelEmitter, LifecycleActionWithAssignments_EmittedAsAssignmentStructNotExternalService) {
    FsmIr model;
    model.name = "LifecycleModel";
    model.initial_state = "Active";

    VariableDefinition var;
    var.name = "counter";
    var.type = DataType{PrimitiveTypeKind::UInt32};
    var.initial_value = "0";
    model.add_variable(std::move(var));

    StateNode active_st("Active");
    ActionSignature entry_act("Active_entry");
    entry_act.assignments.push_back(ActionAssignment{"counter", "0"});
    active_st.entry_actions.push_back(std::move(entry_act));

    ActionSignature exit_act("Active_exit");
    exit_act.assignments.push_back(ActionAssignment{"counter", "counter + 1"});
    active_st.exit_actions.push_back(std::move(exit_act));

    model.add_state(active_st);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    // 1. Concrete assignment structs must be generated
    EXPECT_NE(str.find("struct Active_entry {"), std::string::npos);
    EXPECT_NE(str.find("reg.counter = 0;"), std::string::npos);

    EXPECT_NE(str.find("struct Active_exit {"), std::string::npos);
    EXPECT_NE(str.find("reg.counter = reg.counter + 1;"), std::string::npos);

    // 2. Must NOT be misclassified as external service methods
    EXPECT_EQ(str.find("virtual void Active_entry()"), std::string::npos);
    EXPECT_EQ(str.find("virtual void Active_exit()"), std::string::npos);
    EXPECT_NE(str.find("struct LifecycleModelServices {};"), std::string::npos);

    // 3. Overload taking (InPorts, OutPorts, Registers, Services) must be present
    EXPECT_NE(
        str.find("void operator()(const InPorts& /*in*/, OutPorts& /*out*/, Registers& reg, Services& /*srv*/) const"),
        std::string::npos);
}

/**
 * @brief Regression BUG-02: C++ reserved keywords used as state, event, or action names
 * must be escaped cleanly without emitting invalid syntax.
 */
TEST(CppModelEmitter, ReservedCppKeywords_EscapedInEmittedTypesAndTransitionTable) {
    FsmIr model;
    model.name = "KeywordModel";
    model.initial_state = "switch";

    StateNode st_switch("switch");
    StateNode st_template("template");
    model.add_state(st_switch);
    model.add_state(st_template);

    SignalDefinition sig_default("default");
    model.signals.push_back(sig_default);

    TransitionEdge trans;
    trans.source = "switch";
    trans.target = "template";
    trans.event = "default";
    trans.transition_action = ActionSignature("class");
    model.transitions.push_back(trans);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    // Check states forward declaration and struct definition
    EXPECT_NE(str.find("struct switch_;"), std::string::npos);
    EXPECT_NE(str.find("struct template_;"), std::string::npos);
    EXPECT_NE(str.find("struct switch_ {"), std::string::npos);
    EXPECT_NE(str.find("struct template_ {"), std::string::npos);

    // Check event definition
    EXPECT_NE(str.find("struct default_ {"), std::string::npos);

    // Check action definition
    EXPECT_NE(str.find("struct class_ {"), std::string::npos);

    // Check transition table row
    EXPECT_NE(str.find("::fsm::row<switch_, default_, template_>"), std::string::npos);
    EXPECT_NE(str.find("::then<class_>"), std::string::npos);

    // Check initial state alias
    EXPECT_NE(str.find("::fsm::with_initial_state<switch_>"), std::string::npos);
}

TEST(CppModelEmitterTest, ActionInstructionsAndCompoundGuardAstLowering) {
    FsmIr model;
    model.name = "AstLoweringModel";
    model.initial_state = "Idle";

    model.add_state("Idle");
    model.add_state("Active");
    VariableDefinition var;
    var.name = "hist_reg";
    var.type = DataType{PrimitiveTypeKind::UInt32};
    var.initial_value = "0";
    model.add_variable(std::move(var));

    PortDefinition out_port;
    out_port.name = "led_out";
    out_port.direction = PortDirection::Out;
    out_port.type = DataType{PrimitiveTypeKind::Boolean};
    model.add_port(std::move(out_port));
    model.add_event("EvGo");

    ActionSignature act("RecordAndSignal");
    StoreOp store_op;
    store_op.target = LValueTarget("hist_reg", LValueScope::Register);
    store_op.op = AssignmentOp::Assign;
    store_op.expression = "1";
    act.instructions.emplace_back(store_op, "Record shadow register");

    PortWriteOp pw_op;
    pw_op.port_name = "led_out";
    pw_op.expression = "true";
    act.instructions.emplace_back(pw_op, "Enable LED");

    TransitionEdge trans("Idle", "Active", "EvGo");
    trans.set_guard_ast(GuardAstNode(GuardOp::And, {GuardAstNode("PowerOk"), GuardAstNode("DoorClosed")}));
    trans.transition_action = act;
    model.transitions.push_back(trans);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = false;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("::fsm::and_<PowerOk, DoorClosed>"), std::string::npos);

    std::ostringstream out_stubs;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out_stubs, model, opts);
    std::string stub_str = out_stubs.str();
    EXPECT_NE(stub_str.find("reg.hist_reg = 1;"), std::string::npos);
    EXPECT_NE(stub_str.find("out.led_out = true;"), std::string::npos);
}

TEST(CppModelEmitterTest, PayloadGuard_QualifiesPayloadAndOmitsEventlessFallback) {
    FsmIr model;
    model.name = "PayloadGuardModel";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Active");

    SignalDefinition sig("Packet");
    sig.attributes.emplace_back("len", DataType{PrimitiveTypeKind::UInt32}, "0");
    model.add_signal(sig);

    GuardModel gm("ValidPacketLen", "ValidPacketLen", "payload.len > 0", "payload.len > 0");
    model.guards.push_back(gm);

    TransitionEdge trans("Idle", "Active", "Packet");
    trans.set_guard("ValidPacketLen");
    model.transitions.push_back(trans);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_NE(str.find("return cmd.len > 0;"), std::string::npos);
    // Must not emit eventless (const InPorts& in, const Registers& reg) returning true!
    EXPECT_EQ(str.find("operator()(const InPorts& in, const Registers& reg) const noexcept"), std::string::npos);
}

TEST(CppModelEmitterTest, SignalEmitOp_DoesNotEmitUnusedServicesParameter) {
    FsmIr model;
    model.name = "SignalEmitCheck";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Active");

    VariableDefinition var;
    var.name = "count";
    var.type = DataType{PrimitiveTypeKind::UInt32};
    var.initial_value = "0";
    model.add_variable(std::move(var));
    model.add_event("EvGo");

    ActionSignature act("EmitAndStore");
    StoreOp store_op;
    store_op.target = LValueTarget("count", LValueScope::Register);
    store_op.op = AssignmentOp::Assign;
    store_op.expression = "1";
    act.instructions.emplace_back(store_op, "Increment count");

    SignalEmitOp emit_op;
    emit_op.signal_name = "EvDone";
    emit_op.arguments = {"arg1"};
    act.instructions.emplace_back(emit_op, "Emit done signal");

    TransitionEdge trans("Idle", "Active", "EvGo");
    trans.transition_action = act;
    model.transitions.push_back(trans);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    EXPECT_EQ(str.find("Services& srv)"), std::string::npos);
    EXPECT_NE(str.find("Services& /*srv*/)"), std::string::npos);
    EXPECT_NE(str.find("// emit signal: EvDone"), std::string::npos);
}

/**
 * @brief Verify actions using ActionCallOp omit overloads lacking Services& srv, and unresolved guards fall back
 * cleanly.
 * @scenario Model with ActionCallOp, an undeclared-symbol guard, and a state named identically to the FSM model.
 * @expected Generated C++ omits 3/4-arg action overloads without Services&, emits compilable fallback for unresolved
 *           guard, and disambiguates the FSM type alias with 'Fsm' suffix.
 */
TEST(CppModelEmitterTest, ActionCallOpOmitsNoServiceOverloadsAndDisambiguatesModelName) {
    FsmIr model;
    model.name = "Par";
    model.initial_state = "Par";
    model.add_state("Par");
    model.add_state("Done");
    model.add_event("EvGo");

    ActionSignature act("run_seq");
    ActionCallOp call_op;
    call_op.function_name = "do_step";
    act.instructions.emplace_back(call_op);

    model.add_guard("symbolic_ready", "", "", "");
    TransitionEdge trans("Par", "Done", "EvGo", "symbolic_ready", act);
    model.transitions.push_back(trans);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    std::string str = out.str();

    // Action functor must not emit non-Services overloads when srv is referenced
    EXPECT_EQ(str.find("void operator()(const InPorts& /*in*/, OutPorts& /*out*/, Registers& /*reg*/) const"),
              std::string::npos);
    EXPECT_EQ(str.find("void operator()(const Event& /*cmd*/, const InPorts& /*in*/, OutPorts& /*out*/, Registers& "
                       "/*reg*/) const"),
              std::string::npos);
    EXPECT_NE(str.find("Services& srv) const"), std::string::npos);

    // Purely symbolic guard delegates fail-closed to Services::symbolic_ready() (never emits return true;)
    EXPECT_NE(str.find("return srv.symbolic_ready();"), std::string::npos);
    EXPECT_NE(str.find("virtual bool symbolic_ready() const { return false; }"), std::string::npos);
    EXPECT_EQ(str.find("return true;"), std::string::npos);

    // Model alias collides with state 'Par', so it is disambiguated as 'ParFsm'
    EXPECT_NE(str.find("using ParFsm = ::fsm::make_fsm<"), std::string::npos);

    // Unresolved expression guard must fail-closed with ECPP011 instead of emitting return true;
    FsmIr bad_model;
    bad_model.name = "BadGuardFsm";
    bad_model.initial_state = "Idle";
    bad_model.add_state("Idle");
    bad_model.add_state("Done");
    bad_model.add_event("EvGo");
    bad_model.add_guard("undeclared_gt_0", "", "undeclared_var > 0", "undeclared_var > 0");
    bad_model.transitions.emplace_back("Idle", "Done", "EvGo", "undeclared_gt_0");
    std::ostringstream bad_out;
    EXPECT_THROW(CppModelEmitter::emit_model(bad_out, bad_model, opts), std::invalid_argument);
}

/**
 * @brief Verify standalone C++ generation wraps the embedded runtime in FSMC_EMBEDDED_RUNTIME_INCLUDED guard.
 * @scenario Generate standalone C++17 code via CppGenerator::generate.
 * @expected Output contains #ifndef/#define/#endif FSMC_EMBEDDED_RUNTIME_INCLUDED so multiple standalone headers can
 * coexist.
 */
TEST(CppModelEmitterTest, StandaloneHeaderWrapsEmbeddedRuntimeInIncludeGuard) {
    FsmIr model;
    model.name = "GuardDemo";
    model.initial_state = "Idle";
    model.add_state("Idle");

    GeneratorOptions opts;
    opts.standalone = true;
    const std::string code = CppGenerator::generate_header(model, opts);

    EXPECT_NE(code.find("#ifndef FSMC_EMBEDDED_RUNTIME_INCLUDED"), std::string::npos);
    EXPECT_NE(code.find("#define FSMC_EMBEDDED_RUNTIME_INCLUDED"), std::string::npos);
    EXPECT_NE(code.find("#endif // FSMC_EMBEDDED_RUNTIME_INCLUDED"), std::string::npos);
}

/**
 * @brief Verify --no-stubs defers lifecycle action instantiation via dependent template parameters.
 * @scenario State with entry, exit, and do_activity emitted with include_stubs=false.
 * @expected Lifecycle hooks use dependent Act0 template parameters so incomplete forward-declared actions compile.
 */
TEST(CppModelEmitterTest, NoStubsDefersLifecycleActionInstantiationViaDependentTemplate) {
    FsmIr model;
    model.name = "NoStubsDemo";
    model.initial_state = "Idle";
    auto& idle = model.add_state("Idle");
    idle.entry_actions.emplace_back("on_idle_enter");
    idle.exit_actions.emplace_back("on_idle_exit");
    idle.do_activity = "on_idle_do";
    model.add_action("on_idle_enter");
    model.add_action("on_idle_exit");
    model.add_action("on_idle_do");

    GeneratorOptions opts;
    opts.include_stubs = false;
    std::ostringstream out;
    CppModelEmitter::emit_model(out, model, opts);
    const std::string str = out.str();

    EXPECT_NE(str.find("typename Act0 = on_idle_enter"), std::string::npos);
    EXPECT_NE(str.find("typename Act0 = on_idle_exit"), std::string::npos);
    EXPECT_NE(str.find("typename Act0 = on_idle_do"), std::string::npos);
    EXPECT_NE(str.find("auto entry_action_0 = Act0{};"), std::string::npos);
    EXPECT_NE(str.find("auto exit_action_0 = Act0{};"), std::string::npos);
    EXPECT_NE(str.find("auto activity = Act0{};"), std::string::npos);
}

/**
 * @brief Regression: bare signal payload attributes in guards and action assignments qualify to `cmd.<attr>`.
 * @scenario Emit a model with signal `SetSpeed` carrying `target_rpm`, a guard `target_rpm > 100`,
 *           and a transition action assigning `rpm = target_rpm`.
 * @expected Both guard and action qualify `target_rpm` as `cmd.target_rpm` and omit eventless overloads.
 */
TEST(CppModelEmitterTest, SignalPayloadAttribute_QualifiedInGuardsAndActions) {
    FsmIr model;
    model.name = "MotorCtrl";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Running");

    VariableDefinition rpm_var;
    rpm_var.name = "rpm";
    rpm_var.type = DataType{PrimitiveTypeKind::UInt32};
    rpm_var.initial_value = "0";
    model.add_variable(std::move(rpm_var));

    SignalDefinition sig("SetSpeed");
    sig.attributes.emplace_back("target_rpm", DataType{PrimitiveTypeKind::UInt32}, "0");
    model.add_signal(sig);

    model.guards.emplace_back("ValidSpeed", "ValidSpeed", "target_rpm > 100", "target_rpm > 100");

    ActionSignature act("SetRpm");
    act.assignments.push_back(ActionAssignment{"rpm", "target_rpm"});

    TransitionEdge trans("Idle", "Running", "SetSpeed");
    trans.set_guard("ValidSpeed");
    trans.transition_action = act;
    model.transitions.push_back(trans);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = true;
    CppModelEmitter::emit_model(out, model, opts);
    const std::string str = out.str();

    EXPECT_NE(str.find("return cmd.target_rpm > 100;"), std::string::npos);
    EXPECT_NE(str.find("reg.rpm = cmd.target_rpm;"), std::string::npos);
    EXPECT_EQ(str.find("operator()(const InPorts& in, const Registers& reg) const noexcept"), std::string::npos);
    EXPECT_EQ(str.find("operator()(const InPorts& /*in*/, OutPorts& /*out*/, Registers& reg) const"),
              std::string::npos);
}

/**
 * @brief Regression: `--no-stubs` (`include_stubs = false`) still emits synthesized guards and assignment actions
 *        while forward-declaring unresolved external guards and service-stub actions.
 * @scenario Emit a model with an inline port guard `ok == true`, an assignment action `x = 42`, and external
 *           custom symbols `ExternalGuard` / `ExternalAction` under `include_stubs = false`.
 * @expected `ok_eq_true` and `SetX` are emitted as complete structs; `ExternalGuard` and `ExternalAction` are
 *           forward-declared only.
 */
TEST(CppModelEmitterTest, NoStubsEmitsSynthesizedGuardsAndAssignmentsWhileDeferringExternalStubs) {
    FsmIr model;
    model.name = "MixedNoStubs";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Done");
    PortDefinition ok_port;
    ok_port.name = "ok";
    ok_port.type = DataType{PrimitiveTypeKind::Boolean};
    ok_port.direction = PortDirection::In;
    model.ports.push_back(std::move(ok_port));
    VariableDefinition x_var;
    x_var.name = "x";
    x_var.type = DataType{PrimitiveTypeKind::UInt32};
    x_var.initial_value = "0";
    model.add_variable(std::move(x_var));

    model.guards.emplace_back("ok_eq_true", "ok_eq_true", "ok == true", "ok == true");
    model.guards.emplace_back("ExternalGuard", "ExternalGuard");

    ActionSignature set_x("SetX");
    set_x.assignments.push_back(ActionAssignment{"x", "42"});
    model.add_action("SetX");
    model.add_action("ExternalAction");

    TransitionEdge t1("Idle", "Done", "EvGo");
    t1.set_guard("ok_eq_true");
    t1.transition_action = set_x;
    model.transitions.push_back(t1);

    TransitionEdge t2("Done", "Idle", "EvReset");
    t2.set_guard("ExternalGuard");
    t2.set_action("ExternalAction");
    model.transitions.push_back(t2);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = false;
    CppModelEmitter::emit_model(out, model, opts);
    const std::string str = out.str();

    EXPECT_NE(str.find("struct ok_eq_true {"), std::string::npos);
    EXPECT_NE(str.find("return in.ok == true;"), std::string::npos);
    EXPECT_NE(str.find("struct SetX {"), std::string::npos);
    EXPECT_NE(str.find("reg.x = 42;"), std::string::npos);
    EXPECT_NE(str.find("struct ExternalGuard;"), std::string::npos);
    EXPECT_EQ(str.find("struct ExternalGuard {"), std::string::npos);
    EXPECT_NE(str.find("struct ExternalAction;"), std::string::npos);
    EXPECT_EQ(str.find("struct ExternalAction {"), std::string::npos);
}

/**
 * @brief Verify CppModelEmitter lowers target-agnostic infix boolean guards in IR to C++ template combinators.
 * @scenario Transition has `t.guard = "!(a_ok && b_ok) || c_ok"` without `fsm::` prefix.
 * @expected Emitted transition table contains `::fsm::or_<::fsm::not_<::fsm::and_<a_ok, b_ok>>, c_ok>`.
 */
TEST(CppModelEmitter, LowersTargetAgnosticInfixBooleanGuardsToCppCombinators) {
    FsmIr model;
    model.name = "InfixGuardFsm";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Done");
    model.add_event("EvGo");
    model.add_guard("a_ok");
    model.add_guard("b_ok");
    model.add_guard("c_ok");

    TransitionEdge t("Idle", "Done", "EvGo");
    t.guard = "!(a_ok && b_ok) || c_ok";
    model.transitions.push_back(t);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = false;
    CppModelEmitter::emit_model(out, model, opts);
    const std::string str = out.str();

    EXPECT_NE(str.find("::fsm::or_<::fsm::not_<::fsm::and_<a_ok, b_ok>>, c_ok>"), std::string::npos);
}

/**
 * @brief Verify CppModelEmitter disambiguates action struct names colliding with event/state names and emits
 *        valid functors for pure SignalEmitOp actions.
 * @scenario Transition Idle -> Step1 emits internal signal 'EvNext' which is also a trigger on Step1 -> Step2.
 * @expected Action struct is emitted as 'EvNext_action' (no struct redefinition) with 'emit signal: EvNext'.
 */
TEST(CppModelEmitter, DisambiguatesActionCollidingWithEventAndEmitsSignalEmitOp) {
    FsmIr model;
    model.name = "SignalEmitCollisionFsm";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Step1");
    model.add_state("Step2");
    model.add_event("EvGo");
    model.add_event("EvNext");

    ActionSignature emit_act("EvNext");
    emit_act.instructions.emplace_back(SignalEmitOp{"EvNext", {}, std::nullopt});
    model.add_action("EvNext");

    TransitionEdge t1("Idle", "Step1", "EvGo", std::nullopt, emit_act);
    TransitionEdge t2("Step1", "Step2", "EvNext");
    model.transitions.push_back(t1);
    model.transitions.push_back(t2);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = false;
    CppModelEmitter::emit_model(out, model, opts);
    const std::string str = out.str();

    EXPECT_NE(str.find("struct EvNext {"), std::string::npos);
    EXPECT_NE(str.find("struct EvNext_action {"), std::string::npos);
    EXPECT_NE(str.find("// emit signal: EvNext"), std::string::npos);
    EXPECT_NE(str.find("::then<EvNext_action>"), std::string::npos);
}

/**
 * @brief Regression: bare enum literals in variable initializers and assignment/guard expressions are qualified
 * with `EnumName::Literal` so `enum class` C++ code compiles without undeclared-identifier errors.
 * @scenario Emit C++ for a model with `enum class Mode { IdleMode, RunMode }`, `m = IdleMode`, and `m = RunMode`.
 * @expected Emits `Mode m{Mode::IdleMode};` and `reg.m = Mode::RunMode;`.
 */
TEST(CppModelEmitterTest, UnqualifiedEnumLiterals_QualifiedInInitialValuesAndExpressions) {
    FsmIr model;
    model.name = "EnumQualFsm";
    model.initial_state = "Init";

    TypeDefinition mode_enum =
        TypeDefinition::make_enum("Mode", "uint8_t", {EnumLiteral{"IdleMode"}, EnumLiteral{"RunMode"}});
    model.custom_types.push_back(std::move(mode_enum));

    VariableDefinition var("m", DataType::from_string("Mode"), "IdleMode");
    model.add_variable(var);

    model.add_state("Init");
    model.add_state("Active");
    model.add_event("Start");

    ActionSignature act("SetRunMode");
    act.assignments.emplace_back(LValueTarget("m", LValueScope::Register), "RunMode");
    model.add_action("SetRunMode");
    model.transitions.emplace_back("Init", "Active", "Start", std::nullopt, act);

    std::ostringstream out;
    GeneratorOptions opts;
    opts.include_stubs = false;
    CppModelEmitter::emit_model(out, model, opts);
    const std::string str = out.str();

    EXPECT_NE(str.find("Mode m{Mode::IdleMode};"), std::string::npos);
    EXPECT_NE(str.find("reg.m = Mode::RunMode;"), std::string::npos);
}

/**
 * @brief Regression: A guard whose normalized expression calls a function with the same name as the
 * generated guard struct (e.g. `check_ok()`) is treated as unresolved rather than emitting `return check_ok();`
 * which invokes the struct's own constructor and fails C++ compilation.
 * @scenario Emit `GuardModel("check_ok", "check_ok", "check_ok()", "check_ok()")` with stubs and with `--no-stubs`.
 * @expected Stub mode emits `return true;` with unresolved comment (never `return check_ok();`); `--no-stubs`
 * forward-declares `struct check_ok;`.
 */
TEST(CppModelEmitterTest, GuardFunctionCallMatchingStructName_DoesNotEmitSelfConstructorCall) {
    FsmIr model;
    model.name = "GuardCallFsm";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Done");
    model.add_event("Go");

    GuardModel gm("check_ok", "check_ok", "check_ok()", "check_ok()");
    model.guards.push_back(gm);
    TransitionEdge t("Idle", "Done", "Go", "check_ok");
    model.transitions.push_back(t);

    {
        std::ostringstream out;
        GeneratorOptions opts;
        opts.include_stubs = true;
        CppModelEmitter::emit_model(out, model, opts);
        const std::string str = out.str();
        EXPECT_EQ(str.find("return check_ok();"), std::string::npos);
        EXPECT_NE(str.find("return srv.check_ok();"), std::string::npos);
        EXPECT_EQ(str.find("return true;"), std::string::npos);
    }

    {
        std::ostringstream out;
        GeneratorOptions opts;
        opts.include_stubs = false;
        CppModelEmitter::emit_model(out, model, opts);
        const std::string str = out.str();
        EXPECT_NE(str.find("struct check_ok;"), std::string::npos);
        EXPECT_EQ(str.find("return check_ok();"), std::string::npos);
    }
}

/**
 * @brief Regression: Enum definitions with negative literal values (or values > 255) widen the default
 * `uint8_t` underlying type to signed/wider integer types so C++ compilation does not fail with
 * `-Wc++11-narrowing`.
 * @scenario Emit an enum `ErrCode` with `ERR_NONE = 0` and `ERR_FAIL = -1` (default `uint8_t` underlying type).
 * @expected Emits `enum class ErrCode : int8_t {`.
 */
TEST(CppModelEmitterTest, NegativeEnumLiteralValues_WidenDefaultUnsignedUnderlyingType) {
    FsmIr model;
    model.name = "NegEnumFsm";
    model.initial_state = "Idle";
    model.add_state("Idle");

    TypeDefinition err_enum =
        TypeDefinition::make_enum("ErrCode", "uint8_t", {EnumLiteral{"ERR_NONE", 0}, EnumLiteral{"ERR_FAIL", -1}});
    model.custom_types.push_back(std::move(err_enum));

    std::ostringstream out;
    CppModelEmitter::emit_model(out, model, GeneratorOptions{});
    const std::string str = out.str();
    EXPECT_NE(str.find("enum class ErrCode : int8_t {"), std::string::npos);
    EXPECT_NE(str.find("ERR_FAIL = -1"), std::string::npos);
}

/**
 * @brief Regression: Parameterized event structs with `std::string` (or non-primitive) payload fields
 * omit `constexpr` on their constructors under `--std 17` so GCC/Clang do not warn with `-Winvalid-constexpr`.
 * @scenario Emit an event `Telemetry` with `uint32_t val` and `std::string tag` under `CppStandard::Cpp17`.
 * @expected Emits `explicit Telemetry(uint32_t val_, std::string tag_)` without `constexpr explicit`.
 */
TEST(CppModelEmitterTest, StringPayloadEvent_OmitsConstexprCtorInCpp17) {
    FsmIr model;
    model.name = "StrEventFsm";
    model.initial_state = "Idle";
    model.add_state("Idle");
    SignalDefinition tel("Telemetry");
    tel.attributes.emplace_back("val", DataType::uint32());
    tel.attributes.emplace_back("tag", DataType::string());
    model.add_signal(tel);

    GeneratorOptions opts;
    std::ostringstream out;
    CppModelEmitter::emit_model(out, model, opts);
    const std::string str = out.str();
    EXPECT_EQ(str.find("constexpr explicit Telemetry("), std::string::npos);
    EXPECT_NE(str.find("explicit Telemetry(uint32_t val_, std::string tag_)"), std::string::npos);
}

/**
 * @brief Verify C++ codegen sanitizes malicious model names, namespaces, descriptions, and preserves declared 'f'
 * variable.
 * @scenario Emit a model with comment-breaking description, unsafe namespace/model name, and a struct register named
 * 'f'.
 * @expected Emitted header neutralizes comment/namespace injection and qualifies `f.val` as `reg.f.val`.
 */
TEST(CppModelEmitterTest, CodegenSanitization_NeutralizesInjectionAndPreservesVariableF) {
    FsmIr model;
    model.name = "My-Model*/Hack";
    model.initial_state = "Idle";
    StateNode st("Idle");
    st.description = "safe */ int injected = 1; /*";
    model.states.push_back(st);
    model.add_state("Done");
    model.add_event("EvGo");

    StructDefinition f_struct("FlagBox");
    f_struct.fields.emplace_back("val", DataType::int32());
    model.add_struct(f_struct);
    model.add_variable(VariableDefinition("f", DataType::custom("FlagBox")));
    model.add_guard("check_f", "", "f.val > 0", "f.val > 0");
    model.transitions.emplace_back("Idle", "Done", "EvGo", "check_f");

    GeneratorOptions opts;
    opts.standalone = false;
    opts.target_namespace = "app::bad;ns";
    opts.include_stubs = true;
    const std::string code = CppGenerator::generate_header(model, opts);

    EXPECT_NE(code.find("namespace app::bad_ns {"), std::string::npos);
    EXPECT_NE(code.find("using My_Model__Hack = ::fsm::make_fsm<"), std::string::npos);
    EXPECT_EQ(code.find("safe */ int injected"), std::string::npos);
    EXPECT_NE(code.find("return reg.f.val > 0;"), std::string::npos);
    // Register-referencing guard must NOT emit a fake 1-arg operator()(const InPorts&) returning true
    EXPECT_EQ(code.find("return true;"), std::string::npos);
}

/**
 * @brief Verify default clean header omits <iostream> and dynamic_observer, and --freestanding omits all hosted STL.
 * @scenario Generate default and freestanding standalone C++17/C++20 headers from a sample FsmIr.
 * @expected Default header omits <iostream> and uses no_observer; freestanding header defines FSMC_FREESTANDING and
 *           omits <iostream>, <string>, <functional>, <mutex>, <thread>, dynamic_observer, and ThreadSafe alias.
 */
TEST(CppModelEmitterTest, FreestandingAndCleanDefault_OmitsHostedStlAndDynamicObserver) {
    auto model = create_sample_ir();

    // 1. Default standalone C++20 header must omit <iostream> and use no_observer on primary alias
    GeneratorOptions default_opts;
    default_opts.standalone = true;
    const std::string default_code = CppGenerator::generate_header(model, default_opts);
    EXPECT_EQ(default_code.find("#include <iostream>"), std::string::npos);
    EXPECT_NE(default_code.find("::fsm::with_observer<::fsm::no_observer>"), std::string::npos);

    // 2. Freestanding standalone header must omit all hosted STL headers and ThreadSafe wrappers
    {
        GeneratorOptions fs_opts;
        fs_opts.standalone = true;
        fs_opts.freestanding = true;
        fs_opts.thread_safe = true;  // must be overridden to false by freestanding
        const std::string fs_code = CppGenerator::generate_header(model, fs_opts);

        EXPECT_NE(fs_code.find("#define FSMC_FREESTANDING 1"), std::string::npos);
        EXPECT_EQ(fs_code.find("#include <iostream>"), std::string::npos);
        EXPECT_EQ(fs_code.find("#include <string>"), std::string::npos);
        EXPECT_EQ(fs_code.find("#include <functional>"), std::string::npos);
        EXPECT_EQ(fs_code.find("#include <mutex>"), std::string::npos);
        EXPECT_EQ(fs_code.find("#include <thread>"), std::string::npos);
        EXPECT_EQ(fs_code.find("using ThreadSafeDeviceController"), std::string::npos);
        EXPECT_NE(fs_code.find("::fsm::with_observer<::fsm::no_observer>"), std::string::npos);
    }
}

/**
 * @brief Regression (BUG-43): C++17 table emitter resolves shallow [H] history targets on 3-level composites
 * to the initial leaf substate (Leaf3) instead of the intermediate composite (Mid2), while preserving deep [H*].
 */
TEST(CppModelEmitterTest, ShallowHistoryOnThreeLevelComposite_TargetsInitialLeafNotComposite) {
    FsmIr model;
    model.name = "ThreeLevelHist";
    model.initial_state = "Outer";

    StateNode outer("Outer");
    outer.is_composite = true;
    outer.has_history = true;
    outer.has_deep_history = true;
    outer.initial_sub_state = "Mid1";

    StateNode mid1("Mid1", "", "Outer");
    mid1.is_composite = true;
    mid1.initial_sub_state = "Leaf1";
    StateNode leaf1("Leaf1", "", "Mid1");
    StateNode leaf2("Leaf2", "", "Mid1");

    StateNode mid2("Mid2", "", "Outer");
    mid2.is_composite = true;
    mid2.initial_sub_state = "Leaf3";
    StateNode leaf3("Leaf3", "", "Mid2");
    StateNode leaf4("Leaf4", "", "Mid2");

    StateNode paused("Paused");
    model.states = {outer, mid1, leaf1, leaf2, mid2, leaf3, leaf4, paused};
    model.add_event("EvPause");
    model.add_event("EvResumeShallow");
    model.add_event("EvResumeDeep");

    model.transitions.emplace_back("Outer", "Paused", "EvPause");
    TransitionEdge t_sh("Paused", "Outer", "EvResumeShallow");
    t_sh.target_is_history = true;
    model.transitions.push_back(t_sh);

    TransitionEdge t_dp("Paused", "Outer", "EvResumeDeep");
    t_dp.target_is_history = true;
    t_dp.target_is_deep_history = true;
    model.transitions.push_back(t_dp);

    std::ostringstream out;
    GeneratorOptions opts;
    CppModelEmitter::emit_transition_table(out, model, opts);
    const std::string table = out.str();

    // Shallow [H] must land on Leaf3 (initial leaf of Mid2), never on composite Mid2
    EXPECT_NE(table.find("::fsm::row<Paused, EvResumeShallow, Leaf3>"), std::string::npos);
    EXPECT_EQ(table.find("::fsm::row<Paused, EvResumeShallow, Mid2>"), std::string::npos);
    // Deep [H*] must preserve direct Leaf4 restoration
    EXPECT_NE(table.find("::fsm::row<Paused, EvResumeDeep, Leaf4>"), std::string::npos);
}

/**
 * @brief Regression (BUG-62): CppModelEmitter::emit_events omits orphan `struct after_100ms {}` /
 * `struct every_50ms {}` event structs when those names are only used as TimeTrigger transitions.
 */
TEST(CppModelEmitterTest, TimeTriggerOnlyEvents_DoNotEmitOrphanEventStructs) {
    FsmIr model;
    model.name = "TimedOnlyFsm";
    model.initial_state = "Wait";
    model.add_state("Wait");
    model.add_state("Done");
    model.add_event("after_100ms");
    model.add_event("EvManual");

    TransitionEdge t_time("Wait", "Done", "after_100ms");
    t_time.trigger = TimeTrigger{TimeTriggerKind::After, 100};
    model.add_transition(std::move(t_time));
    model.add_transition(TransitionEdge("Done", "Wait", "EvManual"));

    std::ostringstream out;
    CppModelEmitter::emit_events(out, model);
    const std::string str = out.str();
    EXPECT_EQ(str.find("struct after_100ms"), std::string::npos);
    EXPECT_NE(str.find("struct EvManual"), std::string::npos);
}

/**
 * @brief Regression (BUG-93): Internal transitions on a composite parent state must emit
 * `::fsm::internal_row<Outer, EvInt, ...>` instead of an external `::fsm::row<Outer, EvInt, Sub1, ...>`.
 */
TEST(CppModelEmitterTest, CompositeParentInternalTransition_EmitsInternalRow) {
    FsmIr model;
    model.name = "CompInternal";
    model.initial_state = "Outer";

    StateNode outer("Outer");
    outer.is_composite = true;
    outer.initial_sub_state = "Sub1";
    model.add_state(std::move(outer));

    StateNode sub1("Sub1");
    sub1.parent_state = "Outer";
    model.add_state(std::move(sub1));

    StateNode sub2("Sub2");
    sub2.parent_state = "Outer";
    model.add_state(std::move(sub2));

    model.add_event("EvTo2");
    model.add_event("EvInt");

    model.add_transition(TransitionEdge("Sub1", "Sub2", "EvTo2"));
    model.add_transition(
        TransitionEdge("Outer", "Outer", "EvInt", std::nullopt, std::nullopt, "", TransitionEdgeKind::Internal, 0));

    std::ostringstream out;
    GeneratorOptions opts;
    CppModelEmitter::emit_transition_table(out, model, opts);
    const std::string table = out.str();

    EXPECT_NE(table.find("::fsm::internal_row<Outer, EvInt>"), std::string::npos);
    EXPECT_EQ(table.find("::fsm::row<Outer, EvInt, Sub1>"), std::string::npos);
}
