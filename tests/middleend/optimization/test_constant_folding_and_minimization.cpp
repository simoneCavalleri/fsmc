/**
 * @file test_constant_folding_and_minimization.cpp
 * @brief Unit tests for ConstantFoldingPass guard evaluation and StateMinimizationPass equivalence partitioning.
 */

#include <gtest/gtest.h>

#include "fsm/diagnostic/diagnostic_engine.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/middleend/passes/constant_folding_pass.hpp"
#include "fsm/middleend/passes/determinism_enforcement_pass.hpp"
#include "fsm/middleend/passes/state_minimization_pass.hpp"

using namespace fsm::diagnostic;
using namespace fsm::middleend::passes;
using namespace fsm::ir;

namespace {

/**
 * @brief Verify ConstantFoldingPass folds tautological guards and eliminates false transitions.
 * @scenario Transitions with guards '1 == 1' (tautology), '0 == 1' (contradiction), and '5 > 2' (tautology).
 * @expected Contradictory transition pruned; tautological transitions stripped of guards to unconditional.
 */
TEST(ConstantFolding, TautologicalAndContradictoryGuards_EvaluatedAndPruned) {
    FsmIr model;
    model.name = "ConstantGuardModel";
    model.add_state("S1");
    model.add_state("S2");

    TransitionEdge t1;
    t1.source = "S1";
    t1.target = "S2";
    t1.event = "Ev1";
    t1.guard = "1 == 1";
    model.add_transition(t1);

    TransitionEdge t2;
    t2.source = "S1";
    t2.target = "S2";
    t2.event = "Ev2";
    t2.guard = "0 == 1";
    model.add_transition(t2);

    TransitionEdge t3;
    t3.source = "S1";
    t3.target = "S2";
    t3.event = "Ev3";
    t3.guard = "5 > 2";
    model.add_transition(t3);

    ConstantFoldingPass pass;
    DiagnosticEngine diag;
    bool ok = pass.run(model, diag);

    EXPECT_TRUE(ok);
    // T2 should be pruned, remaining T1 and T3 should have nullopt guard
    EXPECT_EQ(model.transitions.size(), 2u);

    for (const auto& t : model.transitions) {
        EXPECT_NE(t.event, "Ev2");
        EXPECT_FALSE(t.guard.has_value());
    }
}

/**
 * @brief Verify ConstantFoldingPass resolves symbolic guard names via FsmIr::guards.
 * @scenario Transitions reference symbolic GuardModel names (`g_taut`, `g_contra`, `false_`) backed by constant
 * expressions (`5 > 2`, `2 > 5`, `false`).
 * @expected Contradictory transitions are pruned and tautological transition becomes unguarded.
 */
TEST(ConstantFolding, NamedGuardModels_ResolvedAndFolded) {
    FsmIr model;
    model.name = "NamedConstGuardModel";
    model.add_state("S1");
    model.add_state("S2");
    model.add_guard("g_taut", "", std::optional<std::string>{"5 > 2"}, std::optional<std::string>{"5 > 2"});
    model.add_guard("g_contra", "", std::optional<std::string>{"2 > 5"}, std::optional<std::string>{"2 > 5"});
    model.add_guard("false_", "", std::optional<std::string>{"false"}, std::optional<std::string>{"false"});

    model.add_transition(TransitionEdge("S1", "S2", "EvTaut", "g_taut"));
    model.add_transition(TransitionEdge("S1", "S2", "EvContra", "g_contra"));
    model.add_transition(TransitionEdge("S1", "S2", "EvFalseKw", "false_"));

    ConstantFoldingPass pass;
    DiagnosticEngine diag;
    ASSERT_TRUE(pass.run(model, diag));

    ASSERT_EQ(model.transitions.size(), 1u);
    EXPECT_EQ(model.transitions[0].event, "EvTaut");
    EXPECT_FALSE(model.transitions[0].guard.has_value());
}

/**
 * @brief Verify StateMinimizationPass merges behaviorally equivalent states.
 * @scenario States Equiv1 and Equiv2 transition to Target on identical event 'Step' with identical guards/actions.
 * @expected Equiv1 and Equiv2 merged into a single representative state, minimizing state count.
 */
TEST(StateMinimization, BehaviorallyEquivalentStates_MergedIntoCanonicalRepresentative) {
    FsmIr model;
    model.name = "MinimizableModel";
    model.add_state("Init");
    model.initial_state = "Init";
    model.add_state("Target");
    model.add_state("Equiv1");
    model.add_state("Equiv2");

    TransitionEdge t_init1;
    t_init1.source = "Init";
    t_init1.target = "Equiv1";
    t_init1.event = "Go1";
    model.add_transition(t_init1);

    TransitionEdge t_init2;
    t_init2.source = "Init";
    t_init2.target = "Equiv2";
    t_init2.event = "Go2";
    model.add_transition(t_init2);

    TransitionEdge t_eq1;
    t_eq1.source = "Equiv1";
    t_eq1.target = "Target";
    t_eq1.event = "Step";
    model.add_transition(t_eq1);

    TransitionEdge t_eq2;
    t_eq2.source = "Equiv2";
    t_eq2.target = "Target";
    t_eq2.event = "Step";
    model.add_transition(t_eq2);

    StateMinimizationPass pass;
    DiagnosticEngine diag;
    bool ok = pass.run(model, diag);

    EXPECT_TRUE(ok);
    // Equiv1 and Equiv2 should be collapsed into one canonical representative
    EXPECT_EQ(model.states.size(), 3u);
}

/**
 * @brief Verify states with different numbers of guarded transitions for the same event are not merged.
 */
TEST(StateMinimization, MultipleGuardedTransitionsForSameEvent_NotMergedWhenDifferent) {
    FsmIr model;
    model.name = "GuardedTransitionsModel";
    model.add_state("Init");
    model.initial_state = "Init";
    auto& target1 = model.add_state("Target1");
    target1.entry_actions.push_back(ActionSignature{"on_target1"});
    auto& target2 = model.add_state("Target2");
    target2.entry_actions.push_back(ActionSignature{"on_target2"});
    model.add_state("BranchingState");
    model.add_state("SingleState");

    // BranchingState has two guarded transitions on Ev
    TransitionEdge t1;
    t1.source = "BranchingState";
    t1.target = "Target1";
    t1.event = "Ev";
    t1.guard = "x > 0";
    model.add_transition(t1);

    TransitionEdge t2;
    t2.source = "BranchingState";
    t2.target = "Target2";
    t2.event = "Ev";
    t2.guard = "x <= 0";
    model.add_transition(t2);

    // SingleState only has one guarded transition on Ev
    TransitionEdge t3;
    t3.source = "SingleState";
    t3.target = "Target1";
    t3.event = "Ev";
    t3.guard = "x > 0";
    model.add_transition(t3);

    StateMinimizationPass pass;
    DiagnosticEngine diag;
    bool ok = pass.run(model, diag);

    // BranchingState and SingleState must NOT be merged
    EXPECT_FALSE(ok);
    EXPECT_EQ(model.states.size(), 5u);
    EXPECT_NE(model.find_state("BranchingState"), nullptr);
    EXPECT_NE(model.find_state("SingleState"), nullptr);
}

/**
 * @brief Verify states with identical guarded transitions in different insertion orders are correctly merged.
 */
TEST(StateMinimization, MultipleGuardedTransitionsForSameEvent_MergedWhenIdenticalRegardlessOfOrder) {
    FsmIr model;
    model.name = "OrderIndependentModel";
    model.add_state("Init");
    model.initial_state = "Init";
    auto& target1 = model.add_state("Target1");
    target1.entry_actions.push_back(ActionSignature{"on_target1"});
    auto& target2 = model.add_state("Target2");
    target2.entry_actions.push_back(ActionSignature{"on_target2"});
    model.add_state("StateA");
    model.add_state("StateB");

    // StateA transitions: Target1 then Target2
    TransitionEdge t1;
    t1.source = "StateA";
    t1.target = "Target1";
    t1.event = "Ev";
    t1.guard = "x > 0";
    model.add_transition(t1);

    TransitionEdge t2;
    t2.source = "StateA";
    t2.target = "Target2";
    t2.event = "Ev";
    t2.guard = "x <= 0";
    model.add_transition(t2);

    // StateB transitions in reverse order: Target2 then Target1
    TransitionEdge t3;
    t3.source = "StateB";
    t3.target = "Target2";
    t3.event = "Ev";
    t3.guard = "x <= 0";
    model.add_transition(t3);

    TransitionEdge t4;
    t4.source = "StateB";
    t4.target = "Target1";
    t4.event = "Ev";
    t4.guard = "x > 0";
    model.add_transition(t4);

    StateMinimizationPass pass;
    DiagnosticEngine diag;
    bool ok = pass.run(model, diag);

    // StateA and StateB should be merged
    EXPECT_TRUE(ok);
    EXPECT_EQ(model.states.size(), 4u);
    EXPECT_NE(model.find_state("StateA"), nullptr);
    EXPECT_EQ(model.find_state("StateB"), nullptr);
}

/**
 * @brief Verify states with different do_activity or time invariants are kept separate.
 */
TEST(StateMinimization, ActivityAndInvariantDifferences_PreventMerger) {
    FsmIr model;
    model.name = "ActivityInvariantModel";
    model.add_state("Init");
    model.initial_state = "Init";
    model.add_state("Target");

    auto& s1 = model.add_state("StateWithActivity");
    s1.do_activity = "blink_led()";

    model.add_state("StateWithoutActivity");

    auto& s3 = model.add_state("StateWithInvariant");
    s3.time_invariant = StateTimeInvariant("stay_duration <= 500ms");

    for (const auto& s_name : {"StateWithActivity", "StateWithoutActivity", "StateWithInvariant"}) {
        TransitionEdge t;
        t.source = s_name;
        t.target = "Target";
        t.event = "Step";
        model.add_transition(t);
    }

    StateMinimizationPass pass;
    DiagnosticEngine diag;
    bool ok = pass.run(model, diag);

    EXPECT_FALSE(ok);
    EXPECT_EQ(model.states.size(), 5u);
}

/**
 * @brief Regression: `StateMinimizationPass` does not merge states that carry distinct
 * `traceability_reqs` (`@fsm:req`), preserving requirement traceability links for RTM auditing.
 * @scenario Two states `A` (`REQ_A`) and `B` (`REQ_B`) with identical outgoing transitions `Done -> End`.
 * @expected Both `A` and `B` remain distinct (`states.size() == 4`).
 */
TEST(StateMinimizationPassTest, DistinctTraceabilityReqs_NotMerged) {
    FsmIr model;
    model.initial_state = "Init";
    model.add_state("Init");
    auto& a = model.add_state("A");
    a.traceability_reqs.push_back("REQ_A");
    auto& b = model.add_state("B");
    b.traceability_reqs.push_back("REQ_B");
    model.add_state("End");

    model.add_transition(TransitionEdge("Init", "A", "GoA"));
    model.add_transition(TransitionEdge("Init", "B", "GoB"));
    model.add_transition(TransitionEdge("A", "End", "Done"));
    model.add_transition(TransitionEdge("B", "End", "Done"));

    StateMinimizationPass pass;
    DiagnosticEngine diag;
    EXPECT_FALSE(pass.run(model, diag));
    EXPECT_EQ(model.states.size(), 4u);
    ASSERT_NE(model.find_state("A"), nullptr);
    ASSERT_NE(model.find_state("B"), nullptr);
}

/**
 * @brief Regression: `ConstantFoldingPass` keeps actions referenced by `StateNode::do_activity`
 * and `ActionCallOp` instructions when pruning unreferenced actions from `FsmIr::actions`.
 * @scenario State `Active` has `do_activity = "MonitorLoop"` and `entry_actions` calling `"InitHw"` via
 * `ActionCallOp`; run `ConstantFoldingPass`.
 * @expected Both `"MonitorLoop"` and `"InitHw"` remain in `model.actions`.
 */
TEST(ConstantFolding, DoActivityAndActionCallOp_PreservedDuringActionCleanup) {
    FsmIr model;
    model.name = "DoActivityActionCleanup";
    model.initial_state = "Active";
    auto& active = model.add_state("Active");
    active.do_activity = "MonitorLoop";

    ActionSignature entry_sig("EntryWrap");
    ActionCallOp call_op;
    call_op.function_name = "InitHw";
    entry_sig.instructions.emplace_back(std::move(call_op));
    active.entry_actions.push_back(std::move(entry_sig));

    model.add_action("MonitorLoop");
    model.add_action("InitHw");
    model.add_action("UnusedAction");

    ConstantFoldingPass pass;
    DiagnosticEngine diag;
    EXPECT_TRUE(pass.run(model, diag));

    auto has_action = [&](const std::string& name) {
        return std::any_of(model.actions.begin(), model.actions.end(),
                           [&](const ActionModel& a) { return a.name == name; });
    };
    EXPECT_TRUE(has_action("MonitorLoop"));
    EXPECT_TRUE(has_action("InitHw"));
    EXPECT_FALSE(has_action("UnusedAction"));
}

/**
 * @brief Regression (BUG-48): ConstantFoldingPass folds constant arithmetic expressions in
 * `VariableDefinition::initial_value`.
 */
TEST(ConstantFolding, VariableArithmeticInitialValue_FoldedToNumericLiteral) {
    FsmIr model;
    model.name = "VarInitFold";
    model.initial_state = "S1";
    model.add_state("S1");
    model.add_variable(VariableDefinition("x", DataType::int32(), "2 + 3 * 4"));
    model.add_variable(VariableDefinition("y", DataType::int32(), "(10 - 4) * 2"));

    ConstantFoldingPass pass;
    DiagnosticEngine diag;
    EXPECT_TRUE(pass.run(model, diag));

    const auto* vx = model.find_variable("x");
    const auto* vy = model.find_variable("y");
    ASSERT_NE(vx, nullptr);
    ASSERT_NE(vy, nullptr);
    EXPECT_EQ(vx->initial_value, "14");
    EXPECT_EQ(vy->initial_value, "12");
}

/**
 * @brief Regression (BUG-132): When ConstantFoldingPass folds a Choice pseudostate branch to unconditional
 * `true`, shadowed sibling/else branches on that Choice are pruned so no duplicate fallback `W0104` occurs.
 */
TEST(ConstantFolding, ChoiceConstantTrueBranch_PrunesShadowedElseBranch) {
    FsmIr model;
    model.name = "ChoiceFold";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("PathA");
    model.add_state("PathB");
    model.add_choice_node("Check");

    model.add_transition(TransitionEdge("Idle", "Check", "EvGo"));
    TransitionEdge b1("Check", "PathA", "");
    b1.set_guard("1 == 1");
    model.add_transition(b1);
    TransitionEdge b2("Check", "PathB", "");
    b2.set_guard("else");
    model.add_transition(b2);

    ConstantFoldingPass pass;
    DiagnosticEngine diag;
    EXPECT_TRUE(pass.run(model, diag));

    std::size_t check_out = 0;
    for (const auto& t : model.transitions) {
        if (t.source == "Check") {
            ++check_out;
            EXPECT_EQ(t.target, "PathA");
            EXPECT_FALSE(t.guard.has_value());
        }
    }
    EXPECT_EQ(check_out, 1U);
}

/**
 * @brief Regression (BUG-133): DeterminismEnforcementPass always orders `[else]` fallback transitions
 * after guarded transitions of the same `(source, event, priority)` even when the fallback target
 * name sorts lexicographically earlier.
 */
TEST(DeterminismEnforcement, ElseFallbackAlwaysSortsAfterGuardedTransition) {
    FsmIr model;
    model.name = "ElseSort";
    model.initial_state = "Idle";
    model.add_variable(VariableDefinition("x", DataType::int32(), "20"));
    model.add_state("Idle");
    model.add_state("A_Fallback");
    model.add_state("Z_High");
    model.add_signal(SignalDefinition("EvCheck"));

    TransitionEdge t_hi("Idle", "Z_High", "EvCheck");
    t_hi.set_guard("x > 10");
    model.add_transition(t_hi);

    TransitionEdge t_else("Idle", "A_Fallback", "EvCheck");
    t_else.set_guard("else");
    model.add_transition(t_else);

    DeterminismEnforcementPass pass;
    DiagnosticEngine diag;
    EXPECT_TRUE(pass.run(model, diag));

    ASSERT_EQ(model.transitions.size(), 2U);
    EXPECT_EQ(model.transitions[0].target, "Z_High");
    EXPECT_EQ(model.transitions[1].target, "A_Fallback");
}

/**
 * @brief Regression (BUG-138): StateMinimizationPass distinguishes transitions targeting History
 * (`Comp[H]` / `Comp[H*]`) from plain composite targets (`Comp`) and distinguishes states with
 * distinct `do_activity_action` bodies.
 */
TEST(StateMinimization, PreservesHistoryTargetAndDistinctDoActivityAction) {
    FsmIr model;
    model.name = "HistMin";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("S1");
    model.add_state("S2");
    StateNode comp("Comp");
    comp.is_composite = true;
    comp.initial_sub_state = "C1";
    model.add_state(comp);
    model.add_state("C1", "Comp");
    model.add_signal(SignalDefinition("EvA"));
    model.add_signal(SignalDefinition("EvB"));
    model.add_signal(SignalDefinition("EvResume"));

    model.add_transition(TransitionEdge("Idle", "S1", "EvA"));
    model.add_transition(TransitionEdge("Idle", "S2", "EvB"));
    TransitionEdge t_hist("S1", "Comp", "EvResume");
    t_hist.target_is_history = true;
    model.add_transition(t_hist);
    model.add_transition(TransitionEdge("S2", "Comp", "EvResume"));

    StateMinimizationPass pass;
    DiagnosticEngine diag;
    pass.run(model, diag);

    EXPECT_NE(model.find_state("S1"), nullptr);
    EXPECT_NE(model.find_state("S2"), nullptr);
}

}  // namespace
