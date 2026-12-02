/**
 * @file test_structural_lowering.cpp
 * @brief Unit tests for Category A Structural Lowering Suite:
 *        HistoryLoweringPass, DeferredEventLoweringPass, BoundaryActionFusionPass, ForkJoinLoweringPass.
 */

#include <gtest/gtest.h>

#include "fsm/diagnostic/diagnostic_engine.hpp"
#include "fsm/ir/fsm_graph_ops.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/middleend/passes/boundary_action_fusion_pass.hpp"
#include "fsm/middleend/passes/choice_inlining_pass.hpp"
#include "fsm/middleend/passes/connective_junction_chaining_pass.hpp"
#include "fsm/middleend/passes/deferred_event_lowering_pass.hpp"
#include "fsm/middleend/passes/fork_join_lowering_pass.hpp"
#include "fsm/middleend/passes/history_lowering_pass.hpp"
#include "fsm/middleend/passes/sampled_change_trigger_pass.hpp"

using namespace fsm::ir;
using namespace fsm::diagnostic;
using namespace fsm::middleend::passes;

// ============================================================================
// 1. HistoryLoweringPass Tests
// ============================================================================

/**
 * @brief Verify shallow history pseudostate lowering into shadow variables and dynamic dispatch.
 * @scenario Composite state 'Operating' containing shallow history pseudostate '[H]' and sub-states 'ModeA' and
 * 'ModeB'.
 * @expected History pseudostate is removed, shadow state variable is synthesized, and restore choice node is wired.
 */
TEST(HistoryLowering, ShallowHistoryTarget_LowersToShadowRegisterAndDispatchGuards) {
    FsmIr ir;
    DiagnosticEngine diag;

    StateNode comp("Operating", "Composite parent");
    comp.is_composite = true;
    comp.has_history = true;
    comp.initial_sub_state = "ModeA";

    StateNode subA("ModeA", "Substate A", "Operating");
    StateNode subB("ModeB", "Substate B", "Operating");
    StateNode hist("[H]", "Shallow history", "Operating");
    hist.kind = StateKind::ShallowHistory;

    ir.states.push_back(comp);
    ir.states.push_back(subA);
    ir.states.push_back(subB);
    ir.states.push_back(hist);

    // Incoming transition to history
    TransitionEdge t_enter("Idle", "Operating", "EvResume");
    t_enter.target_is_history = true;
    ir.transitions.push_back(t_enter);

    bool res = HistoryLoweringPass{}.run(ir, diag);
    EXPECT_TRUE(res);

    // 1. History pseudostate pruned
    EXPECT_EQ(ir.find_state("[H]"), nullptr);

    // 2. Shadow history register synthesized (zero-alloc int32 index)
    const auto* hvar = ir.find_variable("__history_state_Operating");
    ASSERT_NE(hvar, nullptr);
    EXPECT_EQ(hvar->type, "int32");

    // 3. Substates have exit actions recording history
    const auto* subA_after = ir.find_state("ModeA");
    ASSERT_NE(subA_after, nullptr);
    EXPECT_FALSE(subA_after->exit_actions.empty());

    // 4. Restore choice pseudostate created
    const auto* choice_node = ir.find_state("Operating_HistoryRestore");
    ASSERT_NE(choice_node, nullptr);
    EXPECT_EQ(choice_node->kind, StateKind::Choice);

    // 5. Incoming transition retargeted to choice node
    EXPECT_EQ(ir.transitions[0].target, "Operating_HistoryRestore");
    EXPECT_FALSE(ir.transitions[0].target_is_history);
}

// ============================================================================
// 2. DeferredEventLoweringPass Tests
// ============================================================================

/**
 * @brief Verify deferred events lowering into bounded queue buffers and recall transitions.
 * @scenario State 'Busy' defers 'EvSensorData' and 'EvTelemetry' before transitioning to 'Idle' on 'EvFinish'.
 * @expected Deferred event list is cleared from state, queue variables synthesized, and self-buffering transitions
 * added.
 */
TEST(DeferredEventLowering, DeferredEventsDeclared_LowersToBufferVariablesAndRecallTransitions) {
    FsmIr ir;
    DiagnosticEngine diag;

    StateNode busy("Busy", "State deferring events");
    busy.deferred_events.push_back("EvSensorData");
    busy.deferred_events.push_back("EvTelemetry");

    StateNode idle("Idle", "Normal state");

    ir.states.push_back(busy);
    ir.states.push_back(idle);

    TransitionEdge t_exit("Busy", "Idle", "EvFinish");
    ir.transitions.push_back(t_exit);

    bool res = DeferredEventLoweringPass{}.run(ir, diag);
    EXPECT_TRUE(res);

    // 1. Deferred events cleared from state node
    const auto* busy_after = ir.find_state("Busy");
    ASSERT_NE(busy_after, nullptr);
    EXPECT_TRUE(busy_after->deferred_events.empty());

    // 2. Bounded buffer variable synthesized
    EXPECT_NE(ir.find_variable("__deferred_count"), nullptr);
    EXPECT_NE(ir.find_variable("__deferred_buffer"), nullptr);

    // 3. Internal self-transitions buffering events synthesized
    bool found_sensor_trans = false;
    bool found_telemetry_trans = false;
    for (const auto& t : ir.transitions) {
        if (t.source == "Busy" && t.target == "Busy") {
            if (t.event == "EvSensorData")
                found_sensor_trans = true;
            if (t.event == "EvTelemetry")
                found_telemetry_trans = true;
        }
    }
    EXPECT_TRUE(found_sensor_trans);
    EXPECT_TRUE(found_telemetry_trans);

    // 4. Exit transition has recall action attached
    bool exit_has_recall = false;
    for (const auto& t : ir.transitions) {
        if (t.source == "Busy" && t.target == "Idle") {
            if (t.transition_action.has_value())
                exit_has_recall = true;
        }
    }
    EXPECT_TRUE(exit_has_recall);
}

/**
 * @brief Regression: `DeferredEventLoweringPass` does not attach `__recall_deferred` to
 * `TransitionEdgeKind::Local` transitions originating on a composite state (local transitions
 * stay inside the composite state and must not drain its deferred queue).
 */
TEST(DeferredEventLowering, LocalTransitionOnComposite_DoesNotAttachRecall) {
    FsmIr ir;
    DiagnosticEngine diag;

    StateNode active("Active", "Composite state deferring EvMsg");
    active.is_composite = true;
    active.initial_sub_state = "SubA";
    active.deferred_events.push_back("EvMsg");
    ir.add_state(active);
    ir.add_state(StateNode("SubA", "", "Active"));
    ir.add_state(StateNode("SubB", "", "Active"));
    ir.add_state("Idle");

    TransitionEdge loc("Active", "SubB", "EvLocal");
    loc.kind = TransitionEdgeKind::Local;
    ir.add_transition(loc);

    TransitionEdge ext("Active", "Idle", "EvExit");
    ext.kind = TransitionEdgeKind::External;
    ir.add_transition(ext);

    EXPECT_TRUE(DeferredEventLoweringPass{}.run(ir, diag));

    for (const auto& t : ir.transitions) {
        if (t.event == "EvLocal") {
            EXPECT_FALSE(t.transition_action.has_value());
        } else if (t.event == "EvExit") {
            ASSERT_TRUE(t.transition_action.has_value());
            EXPECT_EQ(t.transition_action->name, "__recall_deferred");
        }
    }
}

// ============================================================================
// 3. BoundaryActionFusionPass Tests
// ============================================================================

/**
 * @brief Verify boundary action fusion concatenates exit and entry actions in Lowest Common Ancestor (LCA) order.
 * @scenario Cross-hierarchy transition from 'Root::CompositeA::SubA' to 'Root::CompositeB::SubB' with transition
 * action.
 * @expected Action instructions fused in strict order: exit(SubA), exit(CompositeA), transition_action,
 * entry(CompositeB), entry(SubB).
 */
TEST(BoundaryActionFusion, CrossBoundaryTransition_FusesExitAndEntryActionsInLcaOrder) {
    FsmIr ir;
    DiagnosticEngine diag;

    // Hierarchy:
    // Root -> CompositeA -> SubA
    // Root -> CompositeB -> SubB
    StateNode root("Root");
    root.is_composite = true;

    StateNode compA("CompositeA", "", "Root");
    compA.is_composite = true;
    ActionSignature compA_exit("exit_CompositeA");
    StoreOp op_a;
    op_a.expression = "exit_A";
    compA_exit.instructions.emplace_back(op_a);
    compA.exit_actions.push_back(compA_exit);

    StateNode subA("SubA", "", "CompositeA");
    ActionSignature subA_exit("exit_SubA");
    StoreOp op_suba;
    op_suba.expression = "exit_SubA";
    subA_exit.instructions.emplace_back(op_suba);
    subA.exit_actions.push_back(subA_exit);

    StateNode compB("CompositeB", "", "Root");
    compB.is_composite = true;
    ActionSignature compB_entry("entry_CompositeB");
    StoreOp op_b;
    op_b.expression = "entry_B";
    compB_entry.instructions.emplace_back(op_b);
    compB.entry_actions.push_back(compB_entry);

    StateNode subB("SubB", "", "CompositeB");
    ActionSignature subB_entry("entry_SubB");
    StoreOp op_subb;
    op_subb.expression = "entry_SubB";
    subB_entry.instructions.emplace_back(op_subb);
    subB.entry_actions.push_back(subB_entry);

    ir.states.push_back(root);
    ir.states.push_back(compA);
    ir.states.push_back(subA);
    ir.states.push_back(compB);
    ir.states.push_back(subB);

    // Transition from SubA to SubB with transition action
    ActionSignature trans_act("mid_trans");
    StoreOp op_mid;
    op_mid.expression = "mid_action";
    trans_act.instructions.emplace_back(op_mid);

    TransitionEdge cross_edge("SubA", "SubB", "EvJump", std::nullopt, trans_act);
    ir.transitions.push_back(cross_edge);

    bool res = BoundaryActionFusionPass{}.run(ir, diag);
    EXPECT_TRUE(res);

    // Assert that the transition action has exactly 5 fused instructions in order:
    // [exit(SubA), exit(CompositeA), mid_action, entry(CompositeB), entry(SubB)]
    const auto& t = ir.transitions[0];
    ASSERT_TRUE(t.transition_action.has_value());
    const auto& insts = t.transition_action->instructions;
    ASSERT_EQ(insts.size(), 5U);

    EXPECT_EQ(std::get<StoreOp>(insts[0].op).expression, "exit_SubA");
    EXPECT_EQ(std::get<StoreOp>(insts[1].op).expression, "exit_A");
    EXPECT_EQ(std::get<StoreOp>(insts[2].op).expression, "mid_action");
    EXPECT_EQ(std::get<StoreOp>(insts[3].op).expression, "entry_B");
    EXPECT_EQ(std::get<StoreOp>(insts[4].op).expression, "entry_SubB");
}

/**
 * @brief Verify that BoundaryActionFusionPass clears entry/exit hooks on traversed StateNodes.
 * @scenario Same cross-hierarchy model as the fusion order test.
 * @expected After the pass runs, exit_actions on SubA and CompositeA are empty, and
 *           entry_actions on CompositeB and SubB are empty — preventing double execution
 *           in the generated C++ runtime lifecycle callbacks.
 */
TEST(BoundaryActionFusion, CrossBoundaryTransition_ClearsHooksOnFusedNodes) {
    FsmIr ir;
    DiagnosticEngine diag;

    StateNode root("Root");
    root.is_composite = true;

    StateNode compA("CompositeA", "", "Root");
    compA.is_composite = true;
    ActionSignature compA_exit("exit_CompositeA");
    StoreOp op_a;
    op_a.expression = "exit_A";
    compA_exit.instructions.emplace_back(op_a);
    compA.exit_actions.push_back(compA_exit);

    StateNode subA("SubA", "", "CompositeA");
    ActionSignature subA_exit("exit_SubA");
    StoreOp op_suba;
    op_suba.expression = "exit_SubA";
    subA_exit.instructions.emplace_back(op_suba);
    subA.exit_actions.push_back(subA_exit);

    StateNode compB("CompositeB", "", "Root");
    compB.is_composite = true;
    ActionSignature compB_entry("entry_CompositeB");
    StoreOp op_b;
    op_b.expression = "entry_B";
    compB_entry.instructions.emplace_back(op_b);
    compB.entry_actions.push_back(compB_entry);

    StateNode subB("SubB", "", "CompositeB");
    ActionSignature subB_entry("entry_SubB");
    StoreOp op_subb;
    op_subb.expression = "entry_SubB";
    subB_entry.instructions.emplace_back(op_subb);
    subB.entry_actions.push_back(subB_entry);

    ir.states.push_back(root);
    ir.states.push_back(compA);
    ir.states.push_back(subA);
    ir.states.push_back(compB);
    ir.states.push_back(subB);

    TransitionEdge cross_edge("SubA", "SubB", "EvJump");
    ir.transitions.push_back(cross_edge);

    bool res = BoundaryActionFusionPass{}.run(ir, diag);
    ASSERT_TRUE(res);

    // After fusion the hooks on traversed nodes must be cleared.
    const auto* subA_after = ir.find_state("SubA");
    const auto* compA_after = ir.find_state("CompositeA");
    const auto* compB_after = ir.find_state("CompositeB");
    const auto* subB_after = ir.find_state("SubB");
    ASSERT_NE(subA_after, nullptr);
    ASSERT_NE(compA_after, nullptr);
    ASSERT_NE(compB_after, nullptr);
    ASSERT_NE(subB_after, nullptr);

    EXPECT_TRUE(subA_after->exit_actions.empty())
        << "SubA exit_actions must be cleared after fusion (double-execution prevention)";
    EXPECT_TRUE(compA_after->exit_actions.empty())
        << "CompositeA exit_actions must be cleared after fusion (double-execution prevention)";
    EXPECT_TRUE(compB_after->entry_actions.empty())
        << "CompositeB entry_actions must be cleared after fusion (double-execution prevention)";
    EXPECT_TRUE(subB_after->entry_actions.empty())
        << "SubB entry_actions must be cleared after fusion (double-execution prevention)";

    // Root node is the LCA and must NOT be touched.
    const auto* root_after = ir.find_state("Root");
    ASSERT_NE(root_after, nullptr);
    EXPECT_TRUE(root_after->entry_actions.empty()) << "Root (LCA) must not be modified";
    EXPECT_TRUE(root_after->exit_actions.empty()) << "Root (LCA) must not be modified";
}

/**
 * @brief Verify that BoundaryActionFusionPass does not duplicate entry actions kept on initial states.
 * @scenario Run BoundaryActionFusionPass on a machine whose initial state has an entry assignment and an incoming
 * transition from another state.
 * @expected The initial state keeps its entry_actions for runtime startup, and the incoming transition does not fuse a
 * duplicate copy of that entry action.
 */
TEST(StructuralLowering, BoundaryActionFusion_DoesNotDuplicateInitialStateEntryHook) {
    FsmIr ir;
    ir.name = "InitEntryNoDup";
    ir.initial_state = "Step1";
    ir.add_variable(VariableDefinition("count", DataType{PrimitiveTypeKind::Int32}, "0"));

    StateNode s1("Step1");
    ActionSignature s1_entry("Step1_entry");
    s1_entry.assignments.emplace_back(LValueTarget("count"), "count + 1");
    s1.entry_actions.push_back(std::move(s1_entry));

    StateNode s2("Step2");
    ir.states.push_back(std::move(s1));
    ir.states.push_back(std::move(s2));

    ir.transitions.emplace_back("Step1", "Step2", "NEXT");
    ir.transitions.emplace_back("Step2", "Step1", "BACK");

    DiagnosticEngine diag;
    const bool modified = BoundaryActionFusionPass{}.run(ir, diag);
    EXPECT_FALSE(modified);

    const StateNode* s1_after = ir.find_state("Step1");
    ASSERT_NE(s1_after, nullptr);
    ASSERT_EQ(s1_after->entry_actions.size(), 1u);
    EXPECT_FALSE(ir.transitions[1].transition_action.has_value());
}

/**
 * @brief Verify BoundaryActionFusionPass preserves descendant exit_actions when an ancestor has an external exit.
 * @scenario Composite 'Outer' has child 'Leaf1' and 'Leaf2' (with exit_actions) and an outgoing transition
 * `Outer -> Paused`.
 * @expected `Leaf2::exit_actions` is preserved on the StateNode so `Outer -> Paused` executes it via runtime `on_exit`.
 */
TEST(StructuralLowering, BoundaryActionFusion_PreservesDescendantExitActionsWhenAncestorHasExternalExit) {
    FsmIr ir;
    ir.name = "AncestorExit";
    ir.initial_state = "Outer";

    StateNode outer("Outer");
    outer.is_composite = true;
    outer.initial_sub_state = "Leaf1";

    StateNode leaf1("Leaf1", "", "Outer");
    StateNode leaf2("Leaf2", "", "Outer");
    leaf2.exit_actions.emplace_back("__record_history_Leaf2");

    StateNode paused("Paused");

    ir.states.push_back(std::move(outer));
    ir.states.push_back(std::move(leaf1));
    ir.states.push_back(std::move(leaf2));
    ir.states.push_back(std::move(paused));

    ir.transitions.emplace_back("Leaf1", "Leaf2", "NEXT");
    ir.transitions.emplace_back("Leaf2", "Leaf1", "NEXT");
    ir.transitions.emplace_back("Outer", "Paused", "PAUSE");

    DiagnosticEngine diag;
    BoundaryActionFusionPass{}.run(ir, diag);

    const StateNode* leaf2_after = ir.find_state("Leaf2");
    ASSERT_NE(leaf2_after, nullptr);
    ASSERT_EQ(leaf2_after->exit_actions.size(), 1u);
    EXPECT_EQ(leaf2_after->exit_actions[0].name, "__record_history_Leaf2");
    EXPECT_FALSE(ir.transitions[1].transition_action.has_value());
}

/**
 * @brief Verify that BoundaryActionFusionPass does not modify internal transitions.
 * @scenario State 'A' has both an internal self-transition (on EvInternal) and an exit action.
 * @expected The internal transition is left unchanged; no fusion is attempted on it.
 */
TEST(BoundaryActionFusion, InternalTransition_NotModifiedByPass) {
    FsmIr ir;
    DiagnosticEngine diag;

    StateNode state_a("A");
    ActionSignature exit_act("exit_A");
    StoreOp exit_op;
    exit_op.expression = "side_effect";
    exit_act.instructions.emplace_back(exit_op);
    state_a.exit_actions.push_back(exit_act);

    StateNode state_b("B");

    ir.states.push_back(state_a);
    ir.states.push_back(state_b);

    // Internal self-transition on A: must NOT be fused.
    TransitionEdge internal_t("A", "A", "EvInternal");
    internal_t.kind = TransitionEdgeKind::Internal;
    ir.transitions.push_back(internal_t);

    bool res = BoundaryActionFusionPass{}.run(ir, diag);

    // The pass returns false: no external transition with boundary actions was found.
    EXPECT_FALSE(res) << "No external cross-boundary transition exists; pass must be a no-op";

    // Internal transition must be unchanged.
    ASSERT_EQ(ir.transitions.size(), 1U);
    EXPECT_EQ(ir.transitions[0].kind, TransitionEdgeKind::Internal);
    EXPECT_FALSE(ir.transitions[0].transition_action.has_value()) << "Internal transition must not gain a fused action";

    // Exit action on A must NOT have been cleared.
    const auto* a_after = ir.find_state("A");
    ASSERT_NE(a_after, nullptr);
    EXPECT_FALSE(a_after->exit_actions.empty())
        << "State A exit_actions must not be cleared when only an internal transition exists";
}

/**
 * @brief Verify that multiple outgoing transitions from the same state both fuse boundary actions.
 * @scenario Composite state CompositeA has exit actions and substate SubA has exit actions.
 *           Two distinct outgoing transitions leave SubA to SubB1 and SubB2.
 * @expected Both transitions fuse the exit actions without premature clearing on the first transition.
 */
TEST(BoundaryActionFusion, MultipleOutgoingTransitions_BothFuseBoundaryActionsWithoutPrematureClearing) {
    FsmIr ir;
    DiagnosticEngine diag;

    StateNode root("Root");
    root.is_composite = true;

    StateNode compA("CompositeA", "", "Root");
    compA.is_composite = true;
    ActionSignature compA_exit("exit_CompositeA");
    StoreOp op_a;
    op_a.expression = "exit_A";
    compA_exit.instructions.emplace_back(op_a);
    compA.exit_actions.push_back(compA_exit);

    StateNode subA("SubA", "", "CompositeA");
    ActionSignature subA_exit("exit_SubA");
    StoreOp op_suba;
    op_suba.expression = "exit_SubA";
    subA_exit.instructions.emplace_back(op_suba);
    subA.exit_actions.push_back(subA_exit);

    StateNode compB("CompositeB", "", "Root");
    compB.is_composite = true;

    StateNode subB1("SubB1", "", "CompositeB");
    StateNode subB2("SubB2", "", "CompositeB");

    ir.states.push_back(root);
    ir.states.push_back(compA);
    ir.states.push_back(subA);
    ir.states.push_back(compB);
    ir.states.push_back(subB1);
    ir.states.push_back(subB2);

    TransitionEdge t1("SubA", "SubB1", "EvJump1");
    TransitionEdge t2("SubA", "SubB2", "EvJump2");
    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);

    bool res = BoundaryActionFusionPass{}.run(ir, diag);
    EXPECT_TRUE(res);

    ASSERT_EQ(ir.transitions.size(), 2U);
    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    ASSERT_TRUE(ir.transitions[1].transition_action.has_value());

    EXPECT_EQ(ir.transitions[0].transition_action->instructions.size(), 2U);
    EXPECT_EQ(ir.transitions[1].transition_action->instructions.size(), 2U);

    EXPECT_EQ(std::get<StoreOp>(ir.transitions[0].transition_action->instructions[0].op).expression, "exit_SubA");
    EXPECT_EQ(std::get<StoreOp>(ir.transitions[0].transition_action->instructions[1].op).expression, "exit_A");

    EXPECT_EQ(std::get<StoreOp>(ir.transitions[1].transition_action->instructions[0].op).expression, "exit_SubA");
    EXPECT_EQ(std::get<StoreOp>(ir.transitions[1].transition_action->instructions[1].op).expression, "exit_A");
}

/**
 * @brief Regression: `BoundaryActionFusionPass` preserves composite exit/entry semantics on
 * `TransitionEdgeKind::Local` transitions by setting LCA to the composite source (so composite
 * `exit_actions` and `entry_actions` are NOT fused/executed, only descendant `entry_actions`).
 */
TEST(BoundaryActionFusion, LocalTransitionOnComposite_DoesNotFuseCompositeExitOrEntry) {
    FsmIr ir;
    DiagnosticEngine diag;

    StateNode active("Active");
    active.is_composite = true;
    active.initial_sub_state = "SubA";
    ActionSignature act_exit("exit_Active");
    StoreOp op_exit;
    op_exit.expression = "exit_Active";
    act_exit.instructions.emplace_back(op_exit);
    active.exit_actions.push_back(act_exit);

    ActionSignature act_entry("entry_Active");
    StoreOp op_entry;
    op_entry.expression = "entry_Active";
    act_entry.instructions.emplace_back(op_entry);
    active.entry_actions.push_back(act_entry);

    StateNode sub_a("SubA", "", "Active");
    StateNode sub_b("SubB", "", "Active");
    ActionSignature subb_entry("entry_SubB");
    StoreOp op_subb;
    op_subb.expression = "entry_SubB";
    subb_entry.instructions.emplace_back(op_subb);
    sub_b.entry_actions.push_back(subb_entry);

    ir.add_state(active);
    ir.add_state(sub_a);
    ir.add_state(sub_b);

    TransitionEdge loc("Active", "SubB", "EvReset");
    loc.kind = TransitionEdgeKind::Local;
    ir.add_transition(loc);

    EXPECT_TRUE(BoundaryActionFusionPass{}.run(ir, diag));

    ASSERT_EQ(ir.transitions.size(), 1u);
    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    const auto& insts = ir.transitions[0].transition_action->instructions;
    ASSERT_EQ(insts.size(), 1u);
    EXPECT_EQ(std::get<StoreOp>(insts[0].op).expression, "entry_SubB");

    const auto* p_active = ir.find_state("Active");
    ASSERT_NE(p_active, nullptr);
    EXPECT_FALSE(p_active->exit_actions.empty());
    EXPECT_FALSE(p_active->entry_actions.empty());
}

// ============================================================================
// 4. ForkJoinLoweringPass Tests
// ============================================================================

/**
 * @brief Verify fork and join pseudostates lowering into multi-target and multi-source transition edges.
 * @scenario State 'Init' transitions through Fork1 to parallel regions RegionA and RegionB; regions join at Join1 to
 * 'Done'.
 * @expected Fork and Join nodes are pruned; single multi-target and multi-source transition edges are synthesized.
 */
TEST(ForkJoinLowering, ForkAndJoinPseudostates_LowersToMultiSourceMultiTargetTransitions) {
    FsmIr ir;
    DiagnosticEngine diag;

    StateNode init("Init");
    StateNode fork_node("Fork1");
    fork_node.kind = StateKind::Fork;
    StateNode regA("RegionA");
    StateNode regB("RegionB");
    StateNode join_node("Join1");
    join_node.kind = StateKind::Join;
    StateNode done("Done");

    ir.states.push_back(init);
    ir.states.push_back(fork_node);
    ir.states.push_back(regA);
    ir.states.push_back(regB);
    ir.states.push_back(join_node);
    ir.states.push_back(done);

    // Fork edges: Init -> Fork1, Fork1 -> RegionA, Fork1 -> RegionB
    ir.transitions.emplace_back("Init", "Fork1", "EvFork");
    ir.transitions.emplace_back("Fork1", "RegionA", "");
    ir.transitions.emplace_back("Fork1", "RegionB", "");

    // Join edges: RegionA -> Join1, RegionB -> Join1, Join1 -> Done
    ir.transitions.emplace_back("RegionA", "Join1", "EvA");
    ir.transitions.emplace_back("RegionB", "Join1", "EvB");
    ir.transitions.emplace_back("Join1", "Done", "");

    bool res = ForkJoinLoweringPass{}.run(ir, diag);
    EXPECT_TRUE(res);

    // 1. Fork and Join state nodes pruned
    EXPECT_EQ(ir.find_state("Fork1"), nullptr);
    EXPECT_EQ(ir.find_state("Join1"), nullptr);

    // 2. Incoming transition to fork now has 2 targets
    const TransitionEdge* fork_in = nullptr;
    for (const auto& t : ir.transitions) {
        if (t.source == "Init")
            fork_in = &t;
    }
    ASSERT_NE(fork_in, nullptr);
    EXPECT_EQ(fork_in->target_ids.size(), 2U);
    EXPECT_EQ(fork_in->multi_target_ids.size(), 2U);

    // 3. Outgoing transition from join now has 2 sources
    const TransitionEdge* join_out = nullptr;
    for (const auto& t : ir.transitions) {
        if (t.target == "Done")
            join_out = &t;
    }
    ASSERT_NE(join_out, nullptr);
    EXPECT_EQ(join_out->source_ids.size(), 2U);
    EXPECT_EQ(join_out->multi_source_ids.size(), 2U);
}

// ============================================================================
// 5. SampledChangeTriggerPass Tests
// ============================================================================

/**
 * @brief Verify continuous ChangeTrigger lowering into sampled edge detector.
 * @scenario State 'Monitoring' with transition 'Monitoring -> Alarm' on 'when(temp > 100)'.
 * @expected Shadow register '__change_Monitoring_0_prev' allocated, entry action added to Monitoring,
 *           guard synthesized to '(!__change_Monitoring_0_prev && (temp > 100))', update action added,
 *           trigger lowered to AnonymousTrigger.
 */
TEST(SampledChangeTrigger, RisingEdgeTrigger_LowersToShadowRegisterAndEdgeGuard) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("Monitoring");
    ir.add_state("Alarm");

    TransitionEdge t("Monitoring", "Alarm", "");
    t.trigger = ChangeTrigger("temp > 100", true);
    ir.transitions.push_back(t);

    SampledChangeTriggerPass pass;
    bool res = pass.run(ir, diag);
    EXPECT_TRUE(res);

    // 1. Trigger lowered to AnonymousTrigger + internal shadow-reset edge (BUG-124)
    ASSERT_EQ(ir.transitions.size(), 2U);
    EXPECT_TRUE(std::holds_alternative<AnonymousTrigger>(ir.transitions[0].trigger));
    EXPECT_EQ(ir.transitions[1].kind, TransitionEdgeKind::Internal);
    EXPECT_EQ(ir.transitions[1].source, "Monitoring");
    EXPECT_EQ(ir.transitions[1].target, "Monitoring");

    // 2. Guard references registered edge-detection GuardModel
    ASSERT_TRUE(ir.transitions[0].guard.has_value());
    EXPECT_EQ(*ir.transitions[0].guard, "__change_Monitoring_0_prev_edge");
    bool found_edge_guard = false;
    for (const auto& gm : ir.guards) {
        if (gm.name == "__change_Monitoring_0_prev_edge" && gm.raw_expression.has_value() &&
            gm.raw_expression->find("(!__change_Monitoring_0_prev && (temp > 100))") != std::string::npos) {
            found_edge_guard = true;
        }
    }
    EXPECT_TRUE(found_edge_guard);

    // 3. Shadow register allocated in variables
    const auto* shadow = ir.find_variable("__change_Monitoring_0_prev");
    ASSERT_NE(shadow, nullptr);
    EXPECT_EQ(shadow->initial_value, "false");

    // 4. Source state entry actions capture predicate state
    const auto* src = ir.find_state("Monitoring");
    ASSERT_NE(src, nullptr);
    ASSERT_FALSE(src->entry_actions.empty());
    EXPECT_EQ(src->entry_actions[0].assignments[0].target.full_path(), "__change_Monitoring_0_prev");
    EXPECT_EQ(src->entry_actions[0].assignments[0].expression, "temp > 100");

    // 5. Transition action updates shadow register
    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    EXPECT_EQ(ir.transitions[0].transition_action->assignments[0].target.full_path(), "__change_Monitoring_0_prev");
}

TEST(SampledChangeTrigger, FallingEdgeTrigger_SynthesizesHighToLowDetector) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("Running");
    ir.add_state("Stopped");

    TransitionEdge t("Running", "Stopped", "");
    t.trigger = ChangeTrigger("is_active", false);  // active_on_true = false
    ir.transitions.push_back(t);

    SampledChangeTriggerPass pass;
    bool res = pass.run(ir, diag);
    EXPECT_TRUE(res);

    ASSERT_TRUE(ir.transitions[0].guard.has_value());
    EXPECT_EQ(*ir.transitions[0].guard, "__change_Running_0_prev_edge");
    bool found_falling_guard = false;
    for (const auto& gm : ir.guards) {
        if (gm.name == "__change_Running_0_prev_edge" && gm.raw_expression.has_value() &&
            gm.raw_expression->find("(__change_Running_0_prev && !(is_active))") != std::string::npos) {
            found_falling_guard = true;
        }
    }
    EXPECT_TRUE(found_falling_guard);
}

TEST(SampledChangeTrigger, NoChangeTriggers_ReturnsFalse) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("S1");
    ir.add_state("S2");
    ir.transitions.push_back(TransitionEdge("S1", "S2", "EvStep"));

    SampledChangeTriggerPass pass;
    bool res = pass.run(ir, diag);
    EXPECT_FALSE(res);
}

// ============================================================================
// 6. ConnectiveJunctionChainingPass Tests
// ============================================================================

TEST(ConnectiveJunctionChaining, MultiHopChain_FusesIntoCompoundTransition) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("StateA");
    ir.add_state("J1", "", StateKind::Junction);
    ir.add_state("J2", "", StateKind::Junction);
    ir.add_state("StateB");

    // Segment 1: StateA -> J1 on EvTick
    TransitionEdge t1("StateA", "J1", "EvTick");
    t1.condition_action = ActionSignature("ca1");
    ir.transitions.push_back(t1);

    // Segment 2: J1 -> J2 [x > 0]
    TransitionEdge t2("J1", "J2", "", "x > 0");
    t2.condition_action = ActionSignature("ca2");
    ir.transitions.push_back(t2);

    // Segment 3: J2 -> StateB [y > 0] / { ta1 }
    TransitionEdge t3("J2", "StateB", "", "y > 0", ActionSignature("ta1"));
    ir.transitions.push_back(t3);

    bool res = ConnectiveJunctionChainingPass{}.run(ir, diag);
    EXPECT_TRUE(res);
    EXPECT_FALSE(diag.has_errors());

    // Junctions J1 and J2 removed
    EXPECT_EQ(ir.find_state("J1"), nullptr);
    EXPECT_EQ(ir.find_state("J2"), nullptr);
    EXPECT_EQ(ir.states.size(), 2u);

    // Intermediate transitions removed, single compound transition created
    ASSERT_EQ(ir.transitions.size(), 1u);
    const auto& comp = ir.transitions[0];
    EXPECT_EQ(comp.source, "StateA");
    EXPECT_EQ(comp.target, "StateB");
    EXPECT_EQ(comp.event, "EvTick");
    ASSERT_TRUE(comp.guard.has_value());
    EXPECT_EQ(*comp.guard, "x > 0 && y > 0");
    ASSERT_TRUE(comp.guard_ast.has_value());
    EXPECT_EQ(comp.guard_ast->op, GuardOp::And);
    EXPECT_EQ(comp.guard_ast->children.size(), 2u);
    ASSERT_TRUE(comp.condition_action.has_value());
    EXPECT_EQ(comp.condition_action->name, "ca1_ca2");
    ASSERT_TRUE(comp.transition_action.has_value());
    EXPECT_EQ(comp.transition_action->name, "ta1");
}

TEST(ConnectiveJunctionChaining, BranchingJunctions_CreatesMultipleCompositeTransitions) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("Start");
    ir.add_state("JuncBranch", "", StateKind::Junction);
    ir.add_state("BranchSuccess");
    ir.add_state("BranchFail");

    TransitionEdge t_in("Start", "JuncBranch", "EvCheck");
    TransitionEdge t_ok("JuncBranch", "BranchSuccess", "", "status == 0");
    TransitionEdge t_err("JuncBranch", "BranchFail", "", "status != 0");

    ir.transitions.push_back(t_in);
    ir.transitions.push_back(t_ok);
    ir.transitions.push_back(t_err);

    bool res = ConnectiveJunctionChainingPass{}.run(ir, diag);
    EXPECT_TRUE(res);
    EXPECT_FALSE(diag.has_errors());

    EXPECT_EQ(ir.find_state("JuncBranch"), nullptr);
    ASSERT_EQ(ir.transitions.size(), 2u);

    bool found_ok = false;
    bool found_err = false;
    for (const auto& t : ir.transitions) {
        EXPECT_EQ(t.source, "Start");
        EXPECT_EQ(t.event, "EvCheck");
        if (t.target == "BranchSuccess") {
            found_ok = true;
            EXPECT_EQ(t.guard.value_or(""), "status == 0");
        } else if (t.target == "BranchFail") {
            found_err = true;
            EXPECT_EQ(t.guard.value_or(""), "status != 0");
        }
    }
    EXPECT_TRUE(found_ok);
    EXPECT_TRUE(found_err);
}

TEST(ConnectiveJunctionChaining, CyclicJunctions_ReportsDiagnosticError) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("StateA");
    ir.add_state("J1", "", StateKind::Junction);
    ir.add_state("J2", "", StateKind::Junction);
    ir.add_state("StateB");

    ir.transitions.push_back(TransitionEdge("StateA", "J1", "Ev"));
    ir.transitions.push_back(TransitionEdge("J1", "J2", ""));
    ir.transitions.push_back(TransitionEdge("J2", "J1", ""));  // Cycle!
    ir.transitions.push_back(TransitionEdge("J2", "StateB", ""));

    bool res = ConnectiveJunctionChainingPass{}.run(ir, diag);
    EXPECT_FALSE(res);
    EXPECT_TRUE(diag.has_errors());
    EXPECT_EQ(diag.get_diagnostics()[0].code, "EJUNC001");
}

/**
 * @brief Verify that a self-transition chained through a junction preserves External kind.
 * @scenario StateA transitions to Junc, which transitions back to StateA on [flag == true].
 * @expected Chained transition StateA -> StateA has TransitionEdgeKind::External so lifecycle hooks fire.
 */
TEST(ConnectiveJunctionChaining, SelfTransitionThroughJunction_PreservesExternalKind) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("StateA");
    ir.add_state("JuncSelf", "", StateKind::Junction);

    TransitionEdge t_in("StateA", "JuncSelf", "EvLoop");
    TransitionEdge t_out("JuncSelf", "StateA", "", "flag == true");
    ir.transitions.push_back(t_in);
    ir.transitions.push_back(t_out);

    bool res = ConnectiveJunctionChainingPass{}.run(ir, diag);
    EXPECT_TRUE(res);
    EXPECT_FALSE(diag.has_errors());

    ASSERT_EQ(ir.transitions.size(), 1u);
    const auto& comp = ir.transitions[0];
    EXPECT_EQ(comp.source, "StateA");
    EXPECT_EQ(comp.target, "StateA");
    EXPECT_EQ(comp.event, "EvLoop");
    EXPECT_EQ(comp.guard.value_or(""), "flag == true");
    EXPECT_EQ(comp.kind, TransitionEdgeKind::External);
}

/**
 * @brief Verify that ConnectiveJunctionChainingPass preserves ActionAstNode instructions, accepts_event, and
 * invocations.
 */
TEST(ConnectiveJunctionChaining, ActionInstructionsAndInvocations_PreservedAcrossChainedPath) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("Start");
    ir.add_state("J1", "", StateKind::Junction);
    ir.add_state("End");

    ActionSignature ca("cond_act", "srv.Check()");
    StoreOp op1;
    op1.expression = "x = 42";
    ca.instructions.emplace_back(op1);

    ActionSignature ta("trans_act", "srv.Fire()");
    ta.accepts_event = true;
    StoreOp op2;
    op2.expression = "y = 99";
    ta.instructions.emplace_back(op2);

    TransitionEdge t1("Start", "J1", "EvTrigger");
    t1.condition_action = ca;

    TransitionEdge t2("J1", "End", "");
    t2.transition_action = ta;

    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);

    bool res = ConnectiveJunctionChainingPass{}.run(ir, diag);
    EXPECT_TRUE(res);
    EXPECT_FALSE(diag.has_errors());

    ASSERT_EQ(ir.transitions.size(), 1u);
    const auto& comp = ir.transitions[0];
    EXPECT_EQ(comp.source, "Start");
    EXPECT_EQ(comp.target, "End");

    ASSERT_TRUE(comp.condition_action.has_value());
    EXPECT_EQ(comp.condition_action->instructions.size(), 1u);
    EXPECT_EQ(std::get<StoreOp>(comp.condition_action->instructions[0].op).expression, "x = 42");
    EXPECT_EQ(comp.condition_action->invocation, "srv.Check()");

    ASSERT_TRUE(comp.transition_action.has_value());
    EXPECT_EQ(comp.transition_action->instructions.size(), 1u);
    EXPECT_EQ(std::get<StoreOp>(comp.transition_action->instructions[0].op).expression, "y = 99");
    EXPECT_TRUE(comp.transition_action->accepts_event);
    EXPECT_EQ(comp.transition_action->invocation, "srv.Fire()");
}

/**
 * @brief Verify that ForkJoinLoweringPass preserves branch actions and clock resets when lowering Fork and Join.
 */
TEST(ForkJoinLowering, BranchActionsAndClockResets_PreservedInLoweredTransitions) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("Init");
    StateNode fork_node("Fork1");
    fork_node.kind = StateKind::Fork;
    ir.states.push_back(fork_node);
    ir.add_state("RegionA");
    ir.add_state("RegionB");

    TransitionEdge t_in("Init", "Fork1", "EvFork");

    ActionSignature act_a("act_branch_a");
    StoreOp op_a;
    op_a.expression = "init_a = 1";
    act_a.instructions.emplace_back(op_a);
    TransitionEdge t_branch_a("Fork1", "RegionA", "", std::nullopt, act_a);
    t_branch_a.clock_resets.push_back("clk_a");

    ActionSignature act_b("act_branch_b");
    StoreOp op_b;
    op_b.expression = "init_b = 2";
    act_b.instructions.emplace_back(op_b);
    TransitionEdge t_branch_b("Fork1", "RegionB", "", std::nullopt, act_b);
    t_branch_b.clock_resets.push_back("clk_b");

    ir.transitions.push_back(t_in);
    ir.transitions.push_back(t_branch_a);
    ir.transitions.push_back(t_branch_b);

    bool res = ForkJoinLoweringPass{}.run(ir, diag);
    EXPECT_TRUE(res);

    EXPECT_EQ(ir.find_state("Fork1"), nullptr);
    ASSERT_EQ(ir.transitions.size(), 1u);

    const auto& lowered = ir.transitions[0];
    EXPECT_EQ(lowered.source, "Init");
    EXPECT_EQ(lowered.target_ids.size(), 2u);

    ASSERT_TRUE(lowered.transition_action.has_value());
    EXPECT_EQ(lowered.transition_action->instructions.size(), 2u);
    EXPECT_EQ(std::get<StoreOp>(lowered.transition_action->instructions[0].op).expression, "init_a = 1");
    EXPECT_EQ(std::get<StoreOp>(lowered.transition_action->instructions[1].op).expression, "init_b = 2");

    ASSERT_EQ(lowered.clock_resets.size(), 2u);
    EXPECT_EQ(lowered.clock_resets[0], "clk_a");
    EXPECT_EQ(lowered.clock_resets[1], "clk_b");
}

/**
 * @brief Verify HistoryLoweringPass pins _HistoryRestore parent_state across normalize_hierarchy().
 * @scenario Run HistoryLoweringPass on a composite state with history, then invoke normalize_hierarchy().
 * @expected Synthesized _HistoryRestore choice node retains parent_state and pinned_parent == true.
 */
TEST(StructuralLowering, HistoryLowering_PinsParentAcrossNormalizeHierarchy) {
    FsmIr ir;
    ir.name = "HistoryPinModel";
    ir.initial_state = "Outer";

    StateNode outer("Outer");
    outer.is_composite = true;
    outer.initial_sub_state = "SubA";
    outer.has_history = true;
    ir.states.push_back(outer);

    ir.add_state("SubA", "Outer");
    ir.add_state("SubB", "Outer");
    ir.add_state("Outside");
    ir.add_transition(TransitionEdge("SubA", "SubB", "EvStep"));
    ir.add_transition(TransitionEdge("Outer", "Outside", "EvExit"));
    TransitionEdge restore_t("Outside", "Outer", "EvResume");
    restore_t.target_is_history = true;
    ir.add_transition(restore_t);

    DiagnosticEngine diag;
    EXPECT_TRUE(HistoryLoweringPass{}.run(ir, diag));
    ir.normalize_hierarchy();

    const StateNode* restore_node = ir.find_state("Outer_HistoryRestore");
    ASSERT_NE(restore_node, nullptr);
    EXPECT_TRUE(restore_node->pinned_parent);
    EXPECT_EQ(restore_node->parent_state, "Outer");
}

/**
 * @brief Verify ForkJoinLoweringPass preserves incoming Join branch guards and events.
 * @scenario Join pseudo-state Join1 with incoming edges from A1 (guard g_a, event EvSync) and B1 (guard g_b),
 *           and outgoing edge Join1 -> Done (no event, guard g_out).
 * @expected Lowered transition preserves event EvSync, source_ids {A1, B1}, and combined guard (g_out && g_a && g_b).
 */
TEST(ForkJoinLowering, JoinBranchGuardsAndEvent_PreservedInLoweredTransitions) {
    FsmIr ir;
    DiagnosticEngine diag;

    ir.add_state("A1");
    ir.add_state("B1");
    StateNode join_node("Join1");
    join_node.kind = StateKind::Join;
    ir.states.push_back(join_node);
    ir.add_state("Done");

    TransitionEdge in_a("A1", "Join1", "EvSync", "g_a");
    TransitionEdge in_b("B1", "Join1", "", "g_b");
    TransitionEdge out_j("Join1", "Done", "", "g_out");

    ir.transitions.push_back(in_a);
    ir.transitions.push_back(in_b);
    ir.transitions.push_back(out_j);

    ASSERT_TRUE(ForkJoinLoweringPass{}.run(ir, diag));
    EXPECT_EQ(ir.find_state("Join1"), nullptr);
    ASSERT_EQ(ir.transitions.size(), 1u);

    const auto& lowered = ir.transitions[0];
    EXPECT_EQ(lowered.target, "Done");
    EXPECT_EQ(lowered.source_ids.size(), 2u);
    EXPECT_EQ(lowered.event, "EvSync");
    ASSERT_TRUE(lowered.guard.has_value());
    EXPECT_NE(lowered.guard->find("g_out"), std::string::npos);
    EXPECT_NE(lowered.guard->find("g_a"), std::string::npos);
    EXPECT_NE(lowered.guard->find("g_b"), std::string::npos);
}

/**
 * @brief Verify FsmIr::operator== compares clocks, guards, actions, choice_nodes, bindings, and execution_semantics.
 * @scenario Two identical FsmIr instances modified one field at a time.
 * @expected Inequality detected for each of the newly compared fields.
 */
TEST(StructuralLoweringTest, FsmIrEqualityComparesAllFields) {
    FsmIr a;
    a.name = "EqModel";
    a.initial_state = "Idle";
    FsmIr b = a;
    EXPECT_EQ(a, b);

    b.execution_semantics.preemption_priority = HierarchicalPriority::InnerFirst;
    EXPECT_NE(a, b);
    b = a;

    b.clocks.push_back(ClockDefinition("clk"));
    EXPECT_NE(a, b);
    b = a;

    GuardModel gm;
    gm.name = "g1";
    gm.raw_expression = "x > 0";
    b.guards.push_back(gm);
    EXPECT_NE(a, b);
    b = a;

    ActionModel am;
    am.name = "act1";
    b.actions.push_back(am);
    EXPECT_NE(a, b);
    b = a;

    ChoiceNodeModel cm;
    cm.name = "c1";
    b.choice_nodes.push_back(cm);
    EXPECT_NE(a, b);
    b = a;

    b.bindings.push_back(BindingConnector("dst_port", "src_port"));
    EXPECT_NE(a, b);
}

/**
 * @brief Verify HistoryLoweringPass emits valid C++ guard identifiers and prioritized fallback branches.
 * @scenario Composite state Active with substates Step1/Step2 and history target Active[H].
 * @expected History branches use identifier guard names (__hist_Active_is_Step1) with priority 1 and fallback has
 * priority 2.
 */
TEST(HistoryLowering, EmitsValidGuardIdentifiersAndPrioritizedFallback) {
    FsmIr ir;
    ir.name = "HistGuardTest";
    ir.initial_state = "Paused";

    StateNode paused("Paused");
    StateNode active("Active");
    active.is_composite = true;
    active.has_history = true;
    active.initial_sub_state = "Step1";
    StateNode step1("Step1", "", "Active");
    StateNode step2("Step2", "", "Active");
    ir.states = {paused, active, step1, step2};

    TransitionEdge t("Paused", "Active", "EvResume");
    t.target_is_history = true;
    ir.transitions.push_back(t);

    DiagnosticEngine diag;
    ASSERT_TRUE(HistoryLoweringPass{}.run(ir, diag));

    bool found_step1_branch = false;
    bool found_fallback = false;
    for (const auto& tr : ir.transitions) {
        if (tr.source == "Active_HistoryRestore" && tr.target == "Step1" && tr.guard == "__hist_Active_is_Step1") {
            found_step1_branch = true;
            EXPECT_EQ(tr.priority, 1u);
        }
        if (tr.source == "Active_HistoryRestore" && tr.guard == "else") {
            found_fallback = true;
            EXPECT_EQ(tr.priority, 2u);
        }
    }
    EXPECT_TRUE(found_step1_branch);
    EXPECT_TRUE(found_fallback);
    for (const auto& g : ir.guards) {
        EXPECT_NE(g.name, "Step1");
    }
}

/**
 * @brief Verify Deep History lowering only attaches exit history recording to leaf states, not intermediate composites.
 * @scenario 3-level hierarchy Outer -> Inner -> {LeafA, LeafB} with transition Off -> Outer[H*].
 * @expected Inner does NOT get __record_history_Inner; LeafA and LeafB do, and default fallback targets LeafA.
 */
TEST(HistoryLowering, DeepHistoryOnlyRecordsLeafSubstates) {
    FsmIr ir;
    ir.name = "DeepHistLeafTest";
    ir.initial_state = "Off";

    StateNode off("Off");
    StateNode outer("Outer");
    outer.is_composite = true;
    outer.has_history = true;
    outer.has_deep_history = true;
    outer.initial_sub_state = "Inner";

    StateNode inner("Inner", "", "Outer");
    inner.is_composite = true;
    inner.initial_sub_state = "LeafA";

    StateNode leaf_a("LeafA", "", "Inner");
    StateNode leaf_b("LeafB", "", "Inner");
    ir.states = {off, outer, inner, leaf_a, leaf_b};

    TransitionEdge t("Off", "Outer", "EvResume");
    t.target_is_history = true;
    t.target_is_deep_history = true;
    ir.transitions.push_back(t);

    DiagnosticEngine diag;
    ASSERT_TRUE(HistoryLoweringPass{}.run(ir, diag));

    const StateNode* inner_after = ir.find_state("Inner");
    ASSERT_NE(inner_after, nullptr);
    EXPECT_TRUE(inner_after->exit_actions.empty());

    const StateNode* leaf_b_after = ir.find_state("LeafB");
    ASSERT_NE(leaf_b_after, nullptr);
    EXPECT_FALSE(leaf_b_after->exit_actions.empty());

    bool found_fallback_to_leaf_a = false;
    for (const auto& tr : ir.transitions) {
        if (tr.source == "Outer_HistoryRestore" && tr.guard == "else" && tr.target == "LeafA") {
            found_fallback_to_leaf_a = true;
        }
    }
    EXPECT_TRUE(found_fallback_to_leaf_a);
}

/**
 * @brief Verify ChoiceInliningPass inlines StateKind::EntryPoint and StateKind::ExitPoint pseudostates.
 * @scenario Composite 'Active' has EntryPoint 'Ingress' (`Idle -> Ingress -> Sub2`) and ExitPoint 'Egress'
 *           (`Sub2 -> Egress -> Done`).
 * @expected `Ingress` and `Egress` are inlined and removed, producing direct transitions `Idle -> Sub2` and
 *           `Sub2 -> Done`.
 */
TEST(StructuralLowering, ChoiceInlining_InlinesEntryPointAndExitPointPseudostates) {
    FsmIr ir;
    ir.name = "EntryExitInline";
    ir.initial_state = "Idle";

    StateNode idle("Idle");
    StateNode done("Done");
    StateNode active("Active");
    active.is_composite = true;
    active.initial_sub_state = "Sub1";
    StateNode sub1("Sub1", "", "Active");
    StateNode sub2("Sub2", "", "Active");
    StateNode ingress("Ingress", "", "Active");
    ingress.kind = StateKind::EntryPoint;
    StateNode egress("Egress", "", "Active");
    egress.kind = StateKind::ExitPoint;

    ir.states = {idle, done, active, sub1, sub2, ingress, egress};
    ir.transitions.emplace_back("Idle", "Ingress", "EvEnter");
    ir.transitions.emplace_back("Ingress", "Sub2", "");
    ir.transitions.emplace_back("Sub2", "Egress", "EvFinish");
    ir.transitions.emplace_back("Egress", "Done", "");

    DiagnosticEngine diag;
    ASSERT_TRUE(ChoiceInliningPass{}.run(ir, diag));

    EXPECT_EQ(ir.find_state("Ingress"), nullptr);
    EXPECT_EQ(ir.find_state("Egress"), nullptr);

    ASSERT_EQ(ir.transitions.size(), 2u);
    EXPECT_EQ(ir.transitions[0].source, "Idle");
    EXPECT_EQ(ir.transitions[0].target, "Sub2");
    EXPECT_EQ(ir.transitions[0].event, "EvEnter");
    EXPECT_EQ(ir.transitions[1].source, "Sub2");
    EXPECT_EQ(ir.transitions[1].target, "Done");
    EXPECT_EQ(ir.transitions[1].event, "EvFinish");
}

/**
 * @brief Verify HistoryLoweringPass does not synthesize an orphan _HistoryRestore Choice node when no transition
 *        targets history.
 * @scenario Composite 'Work' has `has_history = true` and substates `S1`/`S2`, but `Paused -> Work` has
 *           `target_is_history = false`.
 * @expected No `Work_HistoryRestore` choice state is created, avoiding ECPP004 un-inlined choice errors.
 */
TEST(StructuralLowering, HistoryLowering_SkipsOrphanRestoreChoiceWhenNoTransitionTargetsHistory) {
    FsmIr ir;
    ir.name = "NoHistTarget";
    ir.initial_state = "Paused";

    StateNode paused("Paused");
    StateNode work("Work");
    work.is_composite = true;
    work.has_history = true;
    work.initial_sub_state = "S1";
    StateNode s1("S1", "", "Work");
    StateNode s2("S2", "", "Work");
    ir.states = {paused, work, s1, s2};

    ir.transitions.emplace_back("Paused", "Work", "EvStart");
    ir.transitions.emplace_back("S1", "S2", "EvNext");

    DiagnosticEngine diag;
    HistoryLoweringPass{}.run(ir, diag);

    EXPECT_EQ(ir.find_state("Work_HistoryRestore"), nullptr);
    EXPECT_TRUE(ir.choice_nodes.empty());
}

/**
 * @brief Regression (BUG-43): HistoryLoweringPass supports both shallow [H] and deep [H*] transitions
 * targeting the same 3-level composite state independently.
 * @scenario Composite 'Outer' contains 'Mid1' ('Leaf1', 'Leaf2') and 'Mid2' ('Leaf3', 'Leaf4');
 *           'Paused -> Outer' via shallow [H] and 'Paused -> Outer' via deep [H*].
 * @expected Both '__history_state_Outer' (shallow) and '__deep_history_state_Outer' (deep) are synthesized
 *           with distinct restore choices ('Outer_HistoryRestore' targeting 'Leaf3' for Mid2,
 *           'Outer_DeepHistoryRestore' targeting 'Leaf4').
 */
TEST(StructuralLowering, HistoryLowering_MixedShallowAndDeepHistoryOnSameComposite_LowersIndependently) {
    FsmIr ir;
    ir.name = "MixedHist";
    ir.initial_state = "Outer";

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
    ir.states = {outer, mid1, leaf1, leaf2, mid2, leaf3, leaf4, paused};

    ir.transitions.emplace_back("Outer", "Paused", "EvPause");
    TransitionEdge t_shallow("Paused", "Outer", "EvResumeShallow");
    t_shallow.target_is_history = true;
    ir.transitions.push_back(t_shallow);

    TransitionEdge t_deep("Paused", "Outer", "EvResumeDeep");
    t_deep.target_is_history = true;
    t_deep.target_is_deep_history = true;
    ir.transitions.push_back(t_deep);

    DiagnosticEngine diag;
    ASSERT_TRUE(HistoryLoweringPass{}.run(ir, diag));

    EXPECT_NE(ir.find_variable("__history_state_Outer"), nullptr);
    EXPECT_NE(ir.find_variable("__deep_history_state_Outer"), nullptr);
    EXPECT_NE(ir.find_state("Outer_HistoryRestore"), nullptr);
    EXPECT_NE(ir.find_state("Outer_DeepHistoryRestore"), nullptr);

    bool shallow_retargeted = false;
    bool deep_retargeted = false;
    bool shallow_targets_mid2 = false;
    bool deep_targets_leaf4 = false;
    for (const auto& tr : ir.transitions) {
        if (tr.event == "EvResumeShallow" && tr.target == "Outer_HistoryRestore") {
            shallow_retargeted = true;
        }
        if (tr.event == "EvResumeDeep" && tr.target == "Outer_DeepHistoryRestore") {
            deep_retargeted = true;
        }
        if (tr.source == "Outer_HistoryRestore" && tr.target == "Mid2") {
            shallow_targets_mid2 = true;
        }
        if (tr.source == "Outer_DeepHistoryRestore" && tr.target == "Leaf4") {
            deep_targets_leaf4 = true;
        }
    }
    EXPECT_TRUE(shallow_retargeted);
    EXPECT_TRUE(deep_retargeted);
    EXPECT_TRUE(shallow_targets_mid2);
    EXPECT_TRUE(deep_targets_leaf4);
}

/**
 * @brief Regression (BUG-69): FsmGraphOps::is_well_formed accepts transitions whose source or target
 * is a ChoiceNode in ir.choice_nodes (prior to ChoiceInliningPass).
 */
TEST(StructuralLowering, IsWellFormed_AcceptsChoiceNodeTransitionEndpoints) {
    FsmIr ir;
    ir.name = "ChoiceVerifyModel";
    ir.initial_state = "Init";
    ir.add_state("Init");
    ir.add_state("High");
    ir.add_state("Low");
    ir.choice_nodes.emplace_back("RouteChoice");
    ir.add_transition(TransitionEdge("Init", "RouteChoice", "EvEval"));
    ir.add_transition(TransitionEdge("RouteChoice", "High", "", "x > 0"));
    ir.add_transition(TransitionEdge("RouteChoice", "Low", "", "else"));

    std::string err;
    EXPECT_TRUE(FsmGraphOps::is_well_formed(ir, err)) << err;
}

/**
 * @brief Regression (BUG-97): DeferredEventLoweringPass synthesizes per-event pending flags and direct
 * completion replay transitions on destination states so deferred events actually fire upon exit.
 */
TEST(StructuralLowering, DeferredEventLowering_SynthesizesReplayCompletionTransitions) {
    FsmIr ir;
    ir.name = "DeferReplay";
    ir.initial_state = "Busy";

    StateNode busy("Busy");
    busy.deferred_events.push_back("EvWork");
    ir.add_state(std::move(busy));
    ir.add_state("Idle");
    ir.add_state("Done");
    ir.add_event("EvWork");
    ir.add_event("EvDoneBusy");

    ir.add_transition(TransitionEdge("Busy", "Idle", "EvDoneBusy"));
    ir.add_transition(TransitionEdge("Idle", "Done", "EvWork"));

    DeferredEventLoweringPass pass;
    DiagnosticEngine diag;
    ASSERT_TRUE(pass.run(ir, diag));

    ASSERT_NE(ir.find_variable("__deferred_pending_EvWork"), nullptr);
    bool found_replay = false;
    for (const auto& t : ir.transitions) {
        if (t.source == "Idle" && t.target == "Done" && std::holds_alternative<AnonymousTrigger>(t.trigger)) {
            found_replay = true;
            ASSERT_TRUE(t.guard.has_value());
            EXPECT_NE(t.guard->find("__deferred_pending_EvWork == true"), std::string::npos);
        }
    }
    EXPECT_TRUE(found_replay);
}

/**
 * @brief Regression (BUG-130): DeferredEventLoweringPass synthesizes recall transitions when exiting a
 * composite deferring state via a substate transition and uses a zero-alloc uint32_t `__deferred_buffer`.
 */
TEST(StructuralLowering, DeferredEventLowering_CompositeSubstateExitSynthesizesRecallAndZeroAllocBuffer) {
    FsmIr ir;
    ir.name = "DeferCompositeExit";
    ir.initial_state = "Busy";

    StateNode busy("Busy");
    busy.is_composite = true;
    busy.initial_sub_state = "Step1";
    busy.deferred_events.push_back("EvWork");
    ir.add_state(std::move(busy));
    ir.add_state("Step1", "Busy");
    ir.add_state("Idle");
    ir.add_state("Working");
    ir.add_event("EvWork");
    ir.add_event("EvFinish");

    ir.add_transition(TransitionEdge("Step1", "Idle", "EvFinish"));
    ir.add_transition(TransitionEdge("Idle", "Working", "EvWork"));

    DeferredEventLoweringPass pass;
    DiagnosticEngine diag;
    ASSERT_TRUE(pass.run(ir, diag));

    const auto* buf_var = ir.find_variable("__deferred_buffer");
    ASSERT_NE(buf_var, nullptr);
    EXPECT_FALSE(buf_var->type.is_string());

    bool found_recall = false;
    for (const auto& t : ir.transitions) {
        if (t.source == "Idle" && t.target == "Working" && std::holds_alternative<AnonymousTrigger>(t.trigger) &&
            t.guard.has_value() && t.guard->find("__deferred_pending_EvWork == true") != std::string::npos) {
            found_recall = true;
        }
    }
    EXPECT_TRUE(found_recall);
}

/**
 * @brief Regression (BUG-124): SampledChangeTriggerPass resolves symbolic guard names against `ir.guards`
 * and synthesizes an internal shadow-reset edge so `true -> false -> true` re-arms rising-edge detection.
 */
TEST(SampledChangeTrigger, RisingEdgeWithSymbolicGuard_ResolvesGuardAndSynthesizesResetEdge) {
    FsmIr ir;
    DiagnosticEngine diag;
    ir.add_state("Armed");
    ir.add_state("Alarm");
    ir.add_guard("Guard_0", "", std::optional<std::string>{"enabled == true"},
                 std::optional<std::string>{"enabled == true"});

    TransitionEdge t("Armed", "Alarm", "");
    t.trigger = ChangeTrigger("temp > 100", true);
    t.set_guard("Guard_0");
    ir.transitions.push_back(t);

    SampledChangeTriggerPass pass;
    ASSERT_TRUE(pass.run(ir, diag));
    ASSERT_EQ(ir.transitions.size(), 2U);

    // Guard expression must contain resolved `enabled == true`, not raw `Guard_0`
    const auto* edge_gm = ir.find_guard("__change_Armed_0_prev_edge");
    ASSERT_NE(edge_gm, nullptr);
    ASSERT_TRUE(edge_gm->raw_expression.has_value());
    EXPECT_NE(edge_gm->raw_expression->find("enabled == true"), std::string::npos);
    EXPECT_EQ(edge_gm->raw_expression->find("Guard_0"), std::string::npos);

    // Internal shadow-reset edge must exist on Armed
    EXPECT_EQ(ir.transitions[1].kind, TransitionEdgeKind::Internal);
    const auto* reset_gm = ir.find_guard("__change_Armed_0_prev_reset");
    ASSERT_NE(reset_gm, nullptr);
    ASSERT_TRUE(reset_gm->raw_expression.has_value());
    EXPECT_NE(reset_gm->raw_expression->find("(__change_Armed_0_prev && !(temp > 100))"), std::string::npos);
}
