/**
 * @file test_formal_safety_passes.cpp
 * @brief Unit tests for Category D Formal Safety & Analysis Passes:
 *        LivelockAnalysisPass, PriorityConflictPass, TimedInvariantsVerifierPass, EventQueueBoundPass.
 */

#include <gtest/gtest.h>

#include "fsm/diagnostic/diagnostic_engine.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/middleend/analysis/counterexample_exporter.hpp"
#include "fsm/middleend/analysis/event_queue_bound_pass.hpp"
#include "fsm/middleend/analysis/livelock_analysis_pass.hpp"
#include "fsm/middleend/analysis/model_checker.hpp"
#include "fsm/middleend/analysis/priority_conflict_pass.hpp"
#include "fsm/middleend/analysis/semantic_analyzer.hpp"
#include "fsm/middleend/analysis/timed_invariants_verifier_pass.hpp"
#include "fsm/middleend/pass_manager.hpp"

using namespace fsm;
using namespace fsm::ir;
using namespace fsm::middleend::analysis;
using namespace fsm::diagnostic;

// ============================================================================
// LivelockAnalysisPass Tests
// ============================================================================

/**
 * @brief Verify LivelockAnalysisPass validates systems without zero-time instantaneous cycles.
 * @scenario Cycle s1 -> s2 -> s1 where every transition is triggered by external discrete events ('EV1', 'EV2').
 * @expected Pass succeeds and no livelock errors are emitted.
 */
TEST(LivelockAnalysis, NonZeroTimeTransitions_PassesWithoutErrors) {
    FsmIr ir;
    ir.name = "HealthyModel";
    ir.initial_state_id = "s1";

    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    // Transitions with external event triggers are not zero-time
    TransitionEdge t1;
    t1.source_id = "s1";
    t1.target_id = "s2";
    t1.trigger = SignalTrigger("EV1");
    ir.add_transition(t1);

    TransitionEdge t2;
    t2.source_id = "s2";
    t2.target_id = "s1";
    t2.trigger = SignalTrigger("EV2");
    ir.add_transition(t2);

    DiagnosticEngine diag;
    LivelockAnalysisPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_FALSE(diag.has_errors());
}

/**
 * @brief Verify LivelockAnalysisPass detects infinite zero-time autonomous cycles.
 * @scenario Instantaneous loop s1 -> s2 -> s1 composed exclusively of anonymous trigger transitions.
 * @expected Pass returns false and logs diagnostic error E0401 indicating zero-time livelock.
 */
TEST(LivelockAnalysis, ZeroTimeAutonomousCycles_EmitsLivelockDiagnostic) {
    FsmIr ir;
    ir.name = "LivelockModel";
    ir.initial_state_id = "s1";

    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    // Instantaneous loop s1 -> s2 -> s1 with AnonymousTrigger
    TransitionEdge t1;
    t1.source_id = "s1";
    t1.target_id = "s2";
    t1.trigger = AnonymousTrigger{};
    ir.add_transition(t1);

    TransitionEdge t2;
    t2.source_id = "s2";
    t2.target_id = "s1";
    t2.trigger = AnonymousTrigger{};
    ir.add_transition(t2);

    DiagnosticEngine diag;
    LivelockAnalysisPass pass;
    EXPECT_FALSE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_errors());

    bool found_e0401 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "E0401")
            found_e0401 = true;
    }
    EXPECT_TRUE(found_e0401);
}

/**
 * @brief Verify LivelockAnalysisPass and FsmValidator catch cycles with explicit "anonymous_event" /
 * "completion_event".
 * @scenario Cycle s1 -> s2 -> s1 where edges use string names "anonymous_event" and "completion_event".
 * @expected Both LivelockAnalysisPass and FsmValidator report livelock diagnostics.
 */
TEST(LivelockAnalysis, ExplicitAnonymousEventStringTransitions_DetectedAsLivelock) {
    FsmIr ir;
    ir.name = "ExplicitAnonLivelock";
    ir.initial_state = "s1";
    ir.initial_state_id = "s1";

    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    TransitionEdge t1;
    t1.source = "s1";
    t1.source_id = "s1";
    t1.target = "s2";
    t1.target_id = "s2";
    t1.event = "anonymous_event";
    ir.add_transition(t1);

    TransitionEdge t2;
    t2.source = "s2";
    t2.source_id = "s2";
    t2.target = "s1";
    t2.target_id = "s1";
    t2.event = "completion_event";
    ir.add_transition(t2);

    DiagnosticEngine diag;
    LivelockAnalysisPass pass;
    EXPECT_FALSE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_errors());

    bool found_e0401 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "E0401")
            found_e0401 = true;
    }
    EXPECT_TRUE(found_e0401);

    DiagnosticEngine pipe_diag;
    EXPECT_FALSE(fsm::middleend::PassManager::create_validation_pipeline().run(ir, pipe_diag));
    bool found_pipe_livelock = false;
    for (const auto& d : pipe_diag.get_diagnostics()) {
        if (d.code == "E0401") {
            found_pipe_livelock = true;
            break;
        }
    }
    EXPECT_TRUE(found_pipe_livelock);
}

/**
 * @brief Verify LivelockAnalysisPass detects cycles confined to Choice pseudostates in choice_nodes.
 */
TEST(LivelockAnalysis, ChoicePseudostatesZeroTimeLoop_DetectedAsLivelock) {
    FsmIr ir;
    ir.name = "ChoiceLivelockModel";
    ir.initial_state = "Idle";

    ir.add_state("Idle");
    ir.add_choice_node("ChoiceA");
    ir.add_choice_node("ChoiceB");

    // External event enters ChoiceA
    TransitionEdge t_enter;
    t_enter.source = "Idle";
    t_enter.target = "ChoiceA";
    t_enter.event = "EvTrigger";
    ir.add_transition(t_enter);

    // Zero-time instantaneous loop between ChoiceA and ChoiceB
    TransitionEdge t1;
    t1.source = "ChoiceA";
    t1.target = "ChoiceB";
    t1.trigger = AnonymousTrigger{};
    ir.add_transition(t1);

    TransitionEdge t2;
    t2.source = "ChoiceB";
    t2.target = "ChoiceA";
    t2.trigger = AnonymousTrigger{};
    ir.add_transition(t2);

    DiagnosticEngine diag;
    LivelockAnalysisPass pass;
    EXPECT_FALSE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_errors());

    bool found_e0401 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "E0401")
            found_e0401 = true;
    }
    EXPECT_TRUE(found_e0401);
}

/**
 * @brief Regression: `LivelockAnalysisPass` traverses `target_ids` / `multi_target_ids`
 * so zero-time cycles passing through lowered Fork/Join multi-endpoint transitions are detected.
 */
TEST(LivelockAnalysis, ForkMultiTargetZeroTimeCycle_DetectedAsE0401) {
    FsmIr ir;
    ir.name = "ForkZenoModel";
    ir.add_state("A");
    ir.add_state("B");
    ir.add_state("C");

    TransitionEdge t1;
    t1.source = "A";
    t1.target = "B";
    t1.target_ids = {"B", "C"};
    t1.trigger = AnonymousTrigger{};
    ir.add_transition(t1);

    TransitionEdge t2;
    t2.source = "C";
    t2.target = "A";
    t2.trigger = AnonymousTrigger{};
    ir.add_transition(t2);

    DiagnosticEngine diag;
    LivelockAnalysisPass pass;
    EXPECT_FALSE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_errors());
}

// ============================================================================
// PriorityConflictPass Tests
// ============================================================================

/**
 * @brief Verify PriorityConflictPass detects hierarchical policy preemption violations.
 * @scenario Composite parent with priority 2 and child with priority 1 competing on 'RESET' under OuterFirst policy.
 * @expected Pass detects preemption inversion and reports diagnostic error E0402.
 */
TEST(PriorityConflict, InvertedChildPrecedenceUnderOuterFirst_EmitsPriorityConflictDiagnostic) {
    FsmIr ir;
    ir.name = "PriorityConflictModel";
    ir.initial_state_id = "parent";
    ir.execution_semantics.preemption_priority = HierarchicalPriority::OuterFirst;

    StateNode parent("parent", "parent");
    parent.id = "parent_id";

    StateNode child("child", "child");
    child.id = "child_id";
    child.parent_id = "parent_id";

    StateNode dest("dest", "dest");
    dest.id = "dest_id";

    ir.states.push_back(parent);
    ir.states.push_back(child);
    ir.states.push_back(dest);

    // Parent transition with priority 2
    TransitionEdge tp;
    tp.source_id = "parent_id";
    tp.target_id = "dest_id";
    tp.trigger = SignalTrigger("RESET");
    tp.priority = 2;
    ir.add_transition(tp);

    // Child transition with priority 1 (higher precedence than parent, violating OuterFirst!)
    TransitionEdge tc;
    tc.source_id = "child_id";
    tc.target_id = "dest_id";
    tc.trigger = SignalTrigger("RESET");
    tc.priority = 1;
    ir.add_transition(tc);

    DiagnosticEngine diag;
    PriorityConflictPass pass;
    EXPECT_FALSE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_errors());

    bool found_e0402 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "E0402")
            found_e0402 = true;
    }
    EXPECT_TRUE(found_e0402);
}

/**
 * @brief Verify PriorityConflictPass detects hierarchical preemption violations when hierarchy is defined via
 * parent_state name.
 */
TEST(PriorityConflict, ParentStateHierarchyStringName_DetectsHierarchicalPreemptionConflict) {
    FsmIr ir;
    ir.name = "ParentStateNameConflictModel";
    ir.initial_state = "parent";
    ir.execution_semantics.preemption_priority = HierarchicalPriority::OuterFirst;

    StateNode parent("parent", "parent");
    StateNode child("child", "child", "parent");  // sets parent_state = "parent", parent_id is empty
    StateNode dest("dest", "dest");

    ir.states.push_back(parent);
    ir.states.push_back(child);
    ir.states.push_back(dest);

    // Parent transition with priority 2
    TransitionEdge tp;
    tp.source = "parent";
    tp.target = "dest";
    tp.trigger = SignalTrigger("RESET");
    tp.priority = 2;
    ir.add_transition(tp);

    // Child transition with priority 1 (higher precedence than parent, violating OuterFirst!)
    TransitionEdge tc;
    tc.source = "child";
    tc.target = "dest";
    tc.trigger = SignalTrigger("RESET");
    tc.priority = 1;
    ir.add_transition(tc);

    DiagnosticEngine diag;
    PriorityConflictPass pass;
    EXPECT_FALSE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_errors());

    bool found_e0402 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "E0402")
            found_e0402 = true;
    }
    EXPECT_TRUE(found_e0402);
}

/**
 * @brief Regression: `PriorityConflictPass` resolves symbolic guard names via `FsmIr::guards`
 * so peer transitions with distinct guard names backed by identical expressions emit `W0402`.
 */
TEST(PriorityConflict, EquivalentSymbolicGuardMetadata_EmitsW0402) {
    FsmIr ir;
    ir.name = "SymbolicPriorityConflictModel";
    ir.add_state("Idle");
    ir.add_state("A");
    ir.add_state("B");
    ir.add_guard("g_sym_1", "", std::optional<std::string>{"x > 5"}, std::optional<std::string>{"x > 5"});
    ir.add_guard("g_sym_2", "", std::optional<std::string>{"x > 5"}, std::optional<std::string>{"x > 5"});

    TransitionEdge t1("Idle", "A", "Go", "g_sym_1");
    t1.priority = 1;
    TransitionEdge t2("Idle", "B", "Go", "g_sym_2");
    t2.priority = 1;
    ir.add_transition(t1);
    ir.add_transition(t2);

    DiagnosticEngine diag;
    PriorityConflictPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_warnings());

    bool found_w0402 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "W0402") {
            found_w0402 = true;
            break;
        }
    }
    EXPECT_TRUE(found_w0402);
}

/**
 * @brief Regression (BUG-50): PriorityConflictPass skips `StateKind::Fork` pseudostates
 * because parallel fork outflows are concurrent branches, not competing priority conflicts.
 */
TEST(PriorityConflict, ForkPseudostateMultipleOutflows_DoesNotEmitW0402) {
    FsmIr ir;
    ir.name = "ForkNoConflict";
    ir.initial_state = "Idle";
    ir.add_state("Idle");
    ir.add_state("ForkNode", "", StateKind::Fork);
    ir.add_state("BranchA");
    ir.add_state("BranchB");

    ir.add_transition(TransitionEdge("Idle", "ForkNode", "EvGo"));
    ir.add_transition(TransitionEdge("ForkNode", "BranchA", ""));
    ir.add_transition(TransitionEdge("ForkNode", "BranchB", ""));

    DiagnosticEngine diag;
    PriorityConflictPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_FALSE(diag.has_warnings());
}

/**
 * @brief Verify FsmValidator correctly accepts initial_state_id without const_cast mutation or false warnings.
 */
TEST(ValidationPipeline, InitialStateSpecifiedViaId_ValidatesCleanlyWithoutConstCastMutation) {
    FsmIr ir;
    ir.name = "IdBasedInitModel";

    StateNode s1("Idle", "Idle state");
    s1.id = "idle_unique_id";

    StateNode s2("Running", "Running state");
    s2.id = "running_unique_id";

    ir.states.push_back(s1);
    ir.states.push_back(s2);

    // Initial state specified ONLY via ID (initial_state is empty)
    ir.initial_state = "";
    ir.initial_state_id = "running_unique_id";

    TransitionEdge t;
    t.source_id = "running_unique_id";
    t.source = "Running";
    t.target_id = "idle_unique_id";
    t.target = "Idle";
    t.event = "Stop";
    ir.add_transition(t);

    DiagnosticEngine diag;
    EXPECT_TRUE(fsm::middleend::PassManager::create_validation_pipeline().run(ir, diag));
    EXPECT_FALSE(diag.has_errors());

    // Must NOT have warning about defaulting to first state
    bool defaulted_warning = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "W0001") {
            defaulted_warning = true;
        }
    }
    EXPECT_FALSE(defaulted_warning);

    // model.initial_state must NOT have been mutated by const_cast
    EXPECT_EQ(ir.initial_state, "");
}

// ============================================================================
// TimedInvariantsVerifierPass Tests
// ============================================================================

/**
 * @brief Verify TimedInvariantsVerifierPass validates states whose outgoing transitions respect stay permanence.
 * @scenario State invariant stays <= 500ms; outgoing timer transition fires after 200ms.
 * @expected Pass validates timing consistency with zero errors.
 */
TEST(TimedInvariantsVerifier, TransitionDelayWithinStatePermanence_PassesVerification) {
    FsmIr ir;
    ir.name = "ConsistentTimedModel";
    ir.initial_state_id = "s1";

    StateNode s1("s1", "s1");
    s1.time_invariant = StateTimeInvariant("stay_duration <= 500ms");
    StateNode s2("s2", "s2");
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    // Outgoing transition after 200ms (200 <= 500ms, healthy!)
    TransitionEdge t;
    t.source_id = "s1";
    t.target_id = "s2";
    t.trigger = TimeTrigger(200, false);
    ir.add_transition(t);

    DiagnosticEngine diag;
    TimedInvariantsVerifierPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_FALSE(diag.has_errors());
}

/**
 * @brief Verify TimedInvariantsVerifierPass detects timelock where outgoing transition exceeds stay invariant.
 * @scenario State invariant stays <= 100ms; outgoing timer transition requires 300ms.
 * @expected Pass reports diagnostic error E0403 indicating timelock contradiction.
 */
TEST(TimedInvariantsVerifier, TransitionDelayExceedingPermanence_EmitsTimelockDiagnostic) {
    FsmIr ir;
    ir.name = "TimelockModel";
    ir.initial_state_id = "s1";

    StateNode s1("s1", "s1");
    // Stay at most 100ms
    s1.time_invariant = StateTimeInvariant("stay_duration <= 100ms");
    StateNode s2("s2", "s2");
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    // Outgoing transition requires at least 300ms (300 > 100ms, impossible!)
    TransitionEdge t;
    t.source_id = "s1";
    t.target_id = "s2";
    t.trigger = TimeTrigger(300, false);
    ir.add_transition(t);

    DiagnosticEngine diag;
    TimedInvariantsVerifierPass pass;
    EXPECT_FALSE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_errors());

    bool found_e0403 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "E0403")
            found_e0403 = true;
    }
    EXPECT_TRUE(found_e0403);
}

// ============================================================================
// EventQueueBoundPass Tests
// ============================================================================

/**
 * @brief Verify EventQueueBoundPass computes safe static queue capacity rounded up to a power of two.
 * @scenario Model with 3 deferred events and transitions emitting 2 concurrent signals.
 * @expected Safe queue bound calculated and stored in IR attributes as 8.
 */
TEST(EventQueueBound, DeferredEventsAndSignalEmits_CalculatesSafeCapacityPowerOfTwo) {
    FsmIr ir;
    ir.name = "QueueBoundModel";
    ir.initial_state_id = "s1";

    StateNode s1("s1", "s1");
    s1.deferred_events = {"EV_A", "EV_B", "EV_C"};  // 3 deferred events
    ir.states.push_back(s1);

    TransitionEdge t;
    t.source_id = "s1";
    t.target_id = "s1";
    t.trigger = SignalTrigger("TICK");

    ActionSignature act;
    SignalEmitOp emit1;
    emit1.signal_name = "ALERT_1";
    act.instructions.emplace_back(emit1);
    SignalEmitOp emit2;
    emit2.signal_name = "ALERT_2";
    act.instructions.emplace_back(emit2);
    t.transition_action = act;
    ir.add_transition(t);

    DiagnosticEngine diag;
    EventQueueBoundPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // max_deferred = 3, max_emits = 2 -> bound = 3 + 2 + 2 = 7 -> rounded up to power of two: 8
    ASSERT_TRUE(ir.attributes.count("static_event_queue_capacity"));
    EXPECT_EQ(ir.attributes["static_event_queue_capacity"], "8");
}

/**
 * @brief Regression (BUG-68): EFSMIntervalAnalyzer and ModelChecker resolve Enum literal values and prune
 * provably unsatisfiable enum-guarded transitions instead of reporting false-positive LTL violations.
 */
TEST(FormalModelChecker, ConstantEnumGuardUnsatisfiable_NoFalsePositiveViolation) {
    FsmIr ir;
    ir.name = "VerifyEnum";
    ir.initial_state = "Safe";

    TypeDefinition mode_td("Mode", TypeKind::Enum);
    mode_td.literals.emplace_back("Off", 0);
    mode_td.literals.emplace_back("Armed", 1);
    mode_td.literals.emplace_back("Active", 2);
    ir.add_type(mode_td);

    ir.add_variable(VariableDefinition("mode", DataType("Mode"), "Mode::Off"));
    ir.add_state("Safe");
    ir.add_state("PrematureFire");
    ir.add_signal(SignalDefinition("EvTryFire"));

    TransitionEdge t("Safe", "PrematureFire", "EvTryFire");
    t.set_guard("mode == Mode::Armed");
    ir.add_transition(t);

    FormalProperty prop;
    prop.name = "NeverPremature";
    prop.raw_formula = "G (state != PrematureFire)";
    prop.ast = PropertyAstNode::parse(prop.raw_formula);

    ModelChecker mc(ir);
    const auto res = mc.verify_property(prop);
    EXPECT_TRUE(res.passed);
}

/**
 * @brief Regression (BUG-80): CounterexampleGTestExporter populates Enum InPort witness assignments
 * (e.g. `in.mode = Mode::Armed;`) when the violating transition guard compares an Enum literal.
 */
TEST(FormalModelChecker, CounterexampleExporter_PopulatesEnumInPortWitness) {
    FsmIr ir;
    ir.name = "EnumCex";
    ir.initial_state = "Safe";

    TypeDefinition mode_td("Mode", TypeKind::Enum);
    mode_td.literals.emplace_back("Off", 0);
    mode_td.literals.emplace_back("Armed", 1);
    ir.add_type(mode_td);

    ir.add_port(PortDefinition("mode", DataType("Mode"), PortDirection::In));
    ir.add_state("Safe");
    ir.add_state("Boom");
    ir.add_signal(SignalDefinition("EvFire"));
    ir.add_guard("mode_eq_armed", "", "mode == Mode::Armed", "mode == Mode::Armed");

    TransitionEdge t("Safe", "Boom", "EvFire");
    t.set_guard("mode_eq_armed");
    ir.add_transition(t);

    FormalProperty prop;
    prop.name = "NeverBoom";
    prop.raw_formula = "G (state != Boom)";
    prop.ast = PropertyAstNode::parse(prop.raw_formula);

    ModelChecker mc(ir);
    const auto res = mc.verify_property(prop);
    ASSERT_FALSE(res.passed);

    const std::string gtest_src = CounterexampleGTestExporter::export_gtest(ir, res, "enum_cex.hpp", "fsm_generated");
    EXPECT_NE(gtest_src.find("in.mode = Mode::Armed;"), std::string::npos) << gtest_src;
}

/**
 * @brief Regression (BUG-83): EFSMIntervalAnalysis and ModelChecker account for periodic
 * `StateNode::do_activity_action` mutations so reachable states guarded by `do`-incremented registers are not falsely
 * certified unreachable.
 */
TEST(FormalModelChecker, DoActivityMutation_ReachableStateNotFalselyCertifiedSafe) {
    FsmIr ir;
    ir.name = "McDoSoundness";
    ir.initial_state = "Active";
    ir.add_variable(VariableDefinition("ticks", DataType::int32(), "0"));

    auto& active = ir.add_state("Active");
    ActionSignature do_act("Active_do");
    do_act.assignments.emplace_back("ticks", "ticks + 1");
    active.do_activity = "Active_do";
    active.do_activity_action = do_act;

    ir.add_state("Reached");
    ir.add_signal(SignalDefinition("EvCheck"));
    ir.add_signal(SignalDefinition("EvLoop"));

    TransitionEdge t("Active", "Reached", "EvCheck");
    t.set_guard("ticks >= 2");
    ir.add_transition(t);
    ir.add_transition(TransitionEdge("Reached", "Reached", "EvLoop"));

    FormalProperty prop;
    prop.name = "NeverReached";
    prop.raw_formula = "G (state != Reached)";
    prop.ast = PropertyAstNode::parse(prop.raw_formula);

    ModelChecker mc(ir);
    const auto res = mc.verify_property(prop);
    EXPECT_FALSE(res.passed);
}

/**
 * @brief Regression (BUG-84): Negated sibling guard on an inlined ChoiceNode `else` branch prevents
 * ModelChecker from falsely visiting the unreachable `else` target when the guarded branch is tautological.
 */
TEST(FormalModelChecker, ChoiceElseNegatedGuard_UnreachableFallbackCertifiedSafe) {
    FsmIr ir;
    ir.name = "ChoiceNegatedElse";
    ir.initial_state = "S0";
    ir.add_variable(VariableDefinition("x", DataType::int32(), "10"));
    ir.add_state("S0");
    ir.add_state("AbortFallback");
    ir.add_state("ZTargetOk");
    ir.add_signal(SignalDefinition("EvGo"));
    ir.add_guard("x_eq_10", "", "x == 10", "x == 10");

    TransitionEdge t_ok("S0", "ZTargetOk", "EvGo");
    t_ok.set_guard("x_eq_10");
    ir.add_transition(t_ok);

    TransitionEdge t_else("S0", "AbortFallback", "EvGo");
    t_else.set_guard("!x_eq_10");
    ir.add_transition(t_else);

    FormalProperty prop;
    prop.name = "NeverFallback";
    prop.raw_formula = "G (state != AbortFallback)";
    prop.ast = PropertyAstNode::parse(prop.raw_formula);

    ModelChecker mc(ir);
    const auto res = mc.verify_property(prop);
    EXPECT_TRUE(res.passed);
}

/**
 * @brief Regression (BUG-99): ModelChecker evaluates state predicates (`state == Parent` / `state != Parent`)
 * with composite ancestry awareness so substates of `Active` satisfy `state == Active` and substates of
 * `HazardZone` violate `state != HazardZone`.
 */
TEST(FormalModelChecker, HierarchicalStatePredicates_RespectCompositeAncestry) {
    {
        FsmIr ir;
        ir.name = "HierActive";
        ir.initial_state = "Active";

        StateNode active("Active");
        active.is_composite = true;
        active.initial_sub_state = "S1";
        ir.add_state(std::move(active));

        StateNode s1("S1");
        s1.parent_state = "Active";
        ir.add_state(std::move(s1));

        StateNode s2("S2");
        s2.parent_state = "Active";
        ir.add_state(std::move(s2));

        ir.add_signal(SignalDefinition("EvSwap"));
        ir.add_transition(TransitionEdge("S1", "S2", "EvSwap"));
        ir.add_transition(TransitionEdge("S2", "S1", "EvSwap"));

        FormalProperty prop;
        prop.name = "AlwaysInActive";
        prop.raw_formula = "G (state == Active)";
        prop.ast = PropertyAstNode::parse(prop.raw_formula);

        ModelChecker mc(ir);
        const auto res = mc.verify_property(prop);
        EXPECT_TRUE(res.passed);
    }

    {
        FsmIr ir;
        ir.name = "HierHazard";
        ir.initial_state = "Safe";
        ir.add_state("Safe");

        StateNode hazard("HazardZone");
        hazard.is_composite = true;
        hazard.initial_sub_state = "SubHazard";
        ir.add_state(std::move(hazard));

        StateNode sub("SubHazard");
        sub.parent_state = "HazardZone";
        ir.add_state(std::move(sub));

        ir.add_signal(SignalDefinition("EvFail"));
        ir.add_transition(TransitionEdge("Safe", "HazardZone", "EvFail"));

        FormalProperty prop;
        prop.name = "NeverInHazardZone";
        prop.raw_formula = "G (state != HazardZone)";
        prop.ast = PropertyAstNode::parse(prop.raw_formula);

        ModelChecker mc(ir);
        const auto res = mc.verify_property(prop);
        EXPECT_FALSE(res.passed);
    }
}

/**
 * @brief Regression (BUG-100): CounterexampleExporter emits witness assignments for bare boolean `in` ports
 * (`if armed` -> `in.armed = true;`, `if !disarmed` -> `in.disarmed = false;`).
 */
TEST(FormalModelChecker, CounterexampleExporter_EmitsBareBooleanInPortWitness) {
    FsmIr ir;
    ir.name = "BoolWitness";
    ir.initial_state = "Safe";
    ir.add_port(PortDefinition("armed", DataType::boolean(), PortDirection::In));
    ir.add_port(PortDefinition("disarmed", DataType::boolean(), PortDirection::In));
    ir.add_state("Safe");
    ir.add_state("Boom");

    SignalDefinition sig("EvFire");
    sig.attributes.emplace_back("code", DataType::int32());
    ir.add_signal(sig);

    TransitionEdge t("Safe", "Boom", "EvFire");
    t.trigger = SignalTrigger("EvFire", "s");
    t.set_guard("armed && !disarmed && s.code == 42");
    ir.add_transition(std::move(t));

    FormalProperty prop;
    prop.name = "NeverBoom";
    prop.raw_formula = "G (state != Boom)";
    prop.ast = PropertyAstNode::parse(prop.raw_formula);

    ModelChecker mc(ir);
    const auto res = mc.verify_property(prop);
    ASSERT_FALSE(res.passed);

    const std::string gtest_src =
        CounterexampleGTestExporter::export_gtest(ir, res, "bool_witness.hpp", "fsm_generated");
    EXPECT_NE(gtest_src.find("in.armed = true;"), std::string::npos) << gtest_src;
    EXPECT_NE(gtest_src.find("in.disarmed = false;"), std::string::npos) << gtest_src;
    EXPECT_NE(gtest_src.find("ev.code = 42;"), std::string::npos) << gtest_src;
}

/**
 * @brief Regression (BUG-104): ModelChecker recognizes orthogonal regional component states stored in
 * `StateNode::orthogonal_components` so `G !(state == R1B and state == R2B)` detects reachable joint hazards.
 */
TEST(FormalModelChecker, OrthogonalProductComponents_DetectsJointRegionalHazard) {
    FsmIr ir;
    ir.name = "OrthoMc";
    ir.initial_state = "Working_R1A_R2A";

    StateNode working("Working");
    working.is_composite = true;
    working.initial_sub_state = "Working_R1A_R2A";
    ir.add_state(std::move(working));

    auto add_prod = [&](const std::string& name, const std::string& c1, const std::string& c2) {
        StateNode st(name, "", "Working");
        st.orthogonal_components = {c1, "R1", c2, "R2"};
        ir.add_state(std::move(st));
    };
    add_prod("Working_R1A_R2A", "R1A", "R2A");
    add_prod("Working_R1B_R2A", "R1B", "R2A");
    add_prod("Working_R1A_R2B", "R1A", "R2B");
    add_prod("Working_R1B_R2B", "R1B", "R2B");

    ir.add_signal(SignalDefinition("Ev1"));
    ir.add_signal(SignalDefinition("Ev2"));
    ir.add_transition(TransitionEdge("Working_R1A_R2A", "Working_R1B_R2A", "Ev1"));
    ir.add_transition(TransitionEdge("Working_R1B_R2A", "Working_R1B_R2B", "Ev2"));

    FormalProperty prop;
    prop.name = "NeverJointHazard";
    prop.raw_formula = "G !(state == R1B and state == R2B)";
    prop.ast = PropertyAstNode::parse(prop.raw_formula);

    ModelChecker mc(ir);
    const auto res = mc.verify_property(prop);
    EXPECT_FALSE(res.passed);
}

/**
 * @brief Regression (BUG-110): CounterexampleGTestExporter emits witness assignments for struct `in` port fields
 * (e.g. `if sens.temp > 100` -> `in.sens.temp = 100 + 1;`).
 */
TEST(FormalModelChecker, CounterexampleExporter_EmitsStructInPortFieldWitness) {
    FsmIr ir;
    ir.name = "StructCex";
    ir.initial_state = "Safe";

    TypeDefinition sens_td("Sensor", TypeKind::Struct);
    sens_td.fields.emplace_back("temp", DataType::int32());
    ir.add_type(sens_td);

    ir.add_port(PortDefinition("sens", DataType("Sensor"), PortDirection::In));
    ir.add_state("Safe");
    ir.add_state("Overheat");
    ir.add_signal(SignalDefinition("EvCheck"));

    TransitionEdge t("Safe", "Overheat", "EvCheck");
    t.set_guard("sens.temp > 100");
    ir.add_transition(std::move(t));

    FormalProperty prop;
    prop.name = "NeverOverheat";
    prop.raw_formula = "G (state != Overheat)";
    prop.ast = PropertyAstNode::parse(prop.raw_formula);

    ModelChecker mc(ir);
    const auto res = mc.verify_property(prop);
    ASSERT_FALSE(res.passed);

    const std::string gtest_src = CounterexampleGTestExporter::export_gtest(ir, res, "struct_cex.hpp", "fsm_generated");
    EXPECT_NE(gtest_src.find("in.sens.temp = 100 + 1;"), std::string::npos) << gtest_src;
}

/**
 * @brief Regression (BUG-135): SemanticAnalyzer validates `StateNode::do_activity_action` so
 * illegal writes to read-only `in` ports and undeclared variables inside `do action { ... }` are rejected.
 */
TEST(FormalModelChecker, SemanticAnalyzer_RejectsReadOnlyInPortAndUndeclaredVarInDoActivity) {
    FsmIr ir;
    ir.name = "DoSemCheck";
    ir.initial_state = "S0";
    ir.add_port(PortDefinition("sensor", DataType::int32(), PortDirection::In));
    auto& s0 = ir.add_state("S0");
    ActionSignature do_act("S0_do");
    do_act.assignments.emplace_back(LValueTarget("sensor"), "99");
    do_act.assignments.emplace_back(LValueTarget("undeclared_xyz", LValueScope::Register), "42");
    s0.do_activity_action = std::move(do_act);

    DiagnosticEngine diag;
    EXPECT_FALSE(SemanticAnalyzer::validate(ir, diag));
    EXPECT_TRUE(diag.has_errors());
}

/**
 * @brief Regression (BUG-140): CounterexampleGTestExporter sanitizes hyphenated model names into valid
 * C++ identifiers, emits snake_case `_fsm.hpp` default include headers, and appends `Fsm` when the model
 * name collides with a state name.
 */
TEST(FormalModelChecker, CounterexampleExporter_SanitizesHyphenAndStateNameCollision) {
    FsmIr ir;
    ir.name = "Idle";
    ir.initial_state = "Idle";
    ir.add_state("Idle");
    ir.add_state("Boom");
    ir.add_signal(SignalDefinition("EvGo"));
    ir.add_transition(TransitionEdge("Idle", "Boom", "EvGo"));

    FormalProperty prop;
    prop.name = "NeverBoom";
    prop.raw_formula = "G (state != Boom)";
    prop.ast = PropertyAstNode::parse(prop.raw_formula);

    ModelChecker mc(ir);
    const auto res = mc.verify_property(prop);
    ASSERT_FALSE(res.passed);

    const std::string gtest_src = CounterexampleGTestExporter::export_gtest(ir, res);
    EXPECT_NE(gtest_src.find("#include \"idle_fsm.hpp\""), std::string::npos) << gtest_src;
    EXPECT_NE(gtest_src.find("IdleFsm sm;"), std::string::npos) << gtest_src;

    FsmIr ir_h;
    ir_h.name = "my-hyphen-model";
    ir_h.initial_state = "S0";
    ir_h.add_state("S0");
    ir_h.add_state("Err");
    ir_h.add_signal(SignalDefinition("EvFail"));
    ir_h.add_transition(TransitionEdge("S0", "Err", "EvFail"));
    FormalProperty prop_h("NeverErr", PropertyKind::Safety, "G (state != Err)");
    prop_h.ast = PropertyAstNode::parse(prop_h.raw_formula);
    ModelChecker mc_h(ir_h);
    const auto res_h = mc_h.verify_property(prop_h);
    ASSERT_FALSE(res_h.passed);

    const std::string gtest_h = CounterexampleGTestExporter::export_gtest(ir_h, res_h);
    EXPECT_NE(gtest_h.find("#include \"my_hyphen_model_fsm.hpp\""), std::string::npos) << gtest_h;
    EXPECT_NE(gtest_h.find("TEST(my_hyphen_modelCounterexampleTest,"), std::string::npos) << gtest_h;
    EXPECT_NE(gtest_h.find("my_hyphen_model sm;"), std::string::npos) << gtest_h;
}
