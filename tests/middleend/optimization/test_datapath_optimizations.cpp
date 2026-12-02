/**
 * @file test_datapath_optimizations.cpp
 * @brief Unit tests for Category B Data-Path Optimizations:
 *        DeadActionEliminationPass, RegisterLivenessPass, TransitionFusionPass, CommonActionFactoringPass.
 */

#include <gtest/gtest.h>

#include "fsm/diagnostic/diagnostic_engine.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/middleend/passes/common_action_factoring_pass.hpp"
#include "fsm/middleend/passes/dead_action_elimination_pass.hpp"
#include "fsm/middleend/passes/register_liveness_pass.hpp"
#include "fsm/middleend/passes/transition_fusion_pass.hpp"

using namespace fsm;
using namespace fsm::ir;
using namespace fsm::middleend::passes;
using namespace fsm::diagnostic;

// ============================================================================
// DeadActionEliminationPass Tests
// ============================================================================

/**
 * @brief Verify DeadActionEliminationPass prunes unread variable assignments.
 * @scenario Transition writes both 'used_var' and 'dead_var'; only 'used_var' is read by subsequent guards.
 * @expected Store operation to 'dead_var' is removed from transition actions, preserving store to 'used_var'.
 */
TEST(DeadActionElimination, UnreadVariableStore_PrunedFromTransitionAction) {
    FsmIr ir;
    ir.name = "DeadStoreMachine";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("used_var", DataType::int32(), "0");
    ir.variables.emplace_back("dead_var", DataType::int32(), "0");

    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    // Transition s1 -> s2 writes both used_var and dead_var
    TransitionEdge edge;
    edge.source_id = "s1";
    edge.target_id = "s2";
    edge.trigger = SignalTrigger("EV");

    ActionSignature act;
    StoreOp op_dead;
    op_dead.target = LValueTarget("dead_var");
    op_dead.expression = "99";
    act.instructions.emplace_back(op_dead);

    StoreOp op_used;
    op_used.target = LValueTarget("used_var");
    op_used.expression = "42";
    act.instructions.emplace_back(op_used);

    edge.transition_action = act;
    ir.add_transition(edge);

    // Transition s2 -> s1 uses used_var in guard
    TransitionEdge edge2;
    edge2.source_id = "s2";
    edge2.target_id = "s1";
    edge2.trigger = SignalTrigger("EV2");
    edge2.guard = "used_var > 10";
    edge2.guard_ast = GuardAstNode("used_var > 10");
    ir.add_transition(edge2);

    DiagnosticEngine diag;
    DeadActionEliminationPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // dead_var store must have been pruned; used_var store preserved!
    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    ASSERT_EQ(ir.transitions[0].transition_action->instructions.size(), 1);

    const auto& remaining = ir.transitions[0].transition_action->instructions[0];
    ASSERT_TRUE(std::holds_alternative<StoreOp>(remaining.op));
    EXPECT_EQ(std::get<StoreOp>(remaining.op).target.name, "used_var");
}

/**
 * @brief Verify DeadActionEliminationPass prunes write-after-write shadows and identity assignments.
 * @scenario Action sequence performs identity store 'x = x', overwritten store 'x = 10', and final store 'x = 20'.
 * @expected Identity and dead overwritten assignments are removed; only 'x = 20' remains in the action sequence.
 */
TEST(DeadActionElimination, OverwrittenAndIdentityStores_PrunedFromActionSequence) {
    FsmIr ir;
    ir.name = "WAWMachine";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("x", DataType::int32(), "0");

    StateNode s1("s1", "s1");
    ir.states.push_back(s1);

    TransitionEdge edge;
    edge.source_id = "s1";
    edge.target_id = "s1";
    edge.trigger = SignalTrigger("EV");

    ActionSignature act;
    // 1. x = x (identity assignment)
    StoreOp op_id;
    op_id.target = LValueTarget("x");
    op_id.expression = "x";
    act.instructions.emplace_back(op_id);

    // 2. x = 10 (overwritten by 3 without any read)
    StoreOp op_w1;
    op_w1.target = LValueTarget("x");
    op_w1.expression = "10";
    act.instructions.emplace_back(op_w1);

    // 3. x = 20
    StoreOp op_w2;
    op_w2.target = LValueTarget("x");
    op_w2.expression = "20";
    act.instructions.emplace_back(op_w2);

    edge.transition_action = act;
    ir.add_transition(edge);

    // Read x on another transition so x is not globally dead
    TransitionEdge edge2;
    edge2.source_id = "s1";
    edge2.target_id = "s1";
    edge2.trigger = SignalTrigger("CHECK");
    edge2.guard = "x == 20";
    edge2.guard_ast = GuardAstNode("x == 20");
    ir.add_transition(edge2);

    DiagnosticEngine diag;
    DeadActionEliminationPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // Both identity (x = x) and dead write (x = 10) must be eliminated! Only x = 20 remains.
    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    ASSERT_EQ(ir.transitions[0].transition_action->instructions.size(), 1);

    const auto& remaining = ir.transitions[0].transition_action->instructions[0];
    ASSERT_TRUE(std::holds_alternative<StoreOp>(remaining.op));
    EXPECT_EQ(std::get<StoreOp>(remaining.op).target.name, "x");
    EXPECT_EQ(std::get<StoreOp>(remaining.op).expression, "20");
}

/**
 * @brief Verify DeadActionEliminationPass preserves writes to different struct members.
 */
TEST(DeadActionElimination, StructMemberStores_NotIncorrectlyPrunedAsOverwritten) {
    FsmIr ir;
    ir.name = "StructMachine";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("battery", DataType::int32(), "0");

    StateNode s1("s1", "s1");
    ir.states.push_back(s1);

    TransitionEdge edge;
    edge.source_id = "s1";
    edge.target_id = "s1";
    edge.trigger = SignalTrigger("EV");

    ActionSignature act;
    StoreOp op_soc;
    op_soc.target = LValueTarget("battery.soc");
    op_soc.expression = "80";
    act.instructions.emplace_back(op_soc);

    StoreOp op_temp;
    op_temp.target = LValueTarget("battery.temperature");
    op_temp.expression = "25";
    act.instructions.emplace_back(op_temp);

    edge.transition_action = act;
    ir.add_transition(edge);

    TransitionEdge edge2;
    edge2.source_id = "s1";
    edge2.target_id = "s1";
    edge2.trigger = SignalTrigger("CHECK");
    edge2.guard = "battery.soc > 50 && battery.temperature < 30";
    edge2.guard_ast = GuardAstNode("battery.soc > 50 && battery.temperature < 30");
    ir.add_transition(edge2);

    DiagnosticEngine diag;
    DeadActionEliminationPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // Both member assignments must be preserved!
    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    ASSERT_EQ(ir.transitions[0].transition_action->instructions.size(), 2);
}

/**
 * @brief Verify DeadActionEliminationPass eliminates dead stores from act.assignments.
 */
TEST(DeadActionElimination, ActionAssignments_DeadStoresEliminated) {
    FsmIr ir;
    ir.name = "AssignMachine";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("used", DataType::int32(), "0");
    ir.variables.emplace_back("dead", DataType::int32(), "0");

    StateNode s1("s1", "s1");
    ir.states.push_back(s1);

    TransitionEdge edge;
    edge.source_id = "s1";
    edge.target_id = "s1";
    edge.trigger = SignalTrigger("EV");

    ActionSignature act;
    act.assignments.emplace_back(LValueTarget("dead"), "99");
    act.assignments.emplace_back(LValueTarget("used"), "10");
    act.assignments.emplace_back(LValueTarget("used"), "20");

    edge.transition_action = act;
    ir.add_transition(edge);

    TransitionEdge edge2;
    edge2.source_id = "s1";
    edge2.target_id = "s1";
    edge2.trigger = SignalTrigger("CHECK");
    edge2.guard = "used == 20";
    edge2.guard_ast = GuardAstNode("used == 20");
    ir.add_transition(edge2);

    DiagnosticEngine diag;
    DeadActionEliminationPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // 'dead' store and 'used = 10' overwritten store must be pruned, leaving 'used = 20'
    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    ASSERT_EQ(ir.transitions[0].transition_action->assignments.size(), 1);
    EXPECT_EQ(ir.transitions[0].transition_action->assignments[0].target.name, "used");
    EXPECT_EQ(ir.transitions[0].transition_action->assignments[0].expression, "20");
}

/**
 * @brief Regression: DeadActionEliminationPass resolves symbolic guard names against `ir.guards`
 * so stores to variables read only in `GuardMetadata` expressions are not falsely pruned.
 */
TEST(DeadActionElimination, SymbolicGuardMetadata_VariablesPreservedAsLiveReads) {
    FsmIr ir;
    ir.name = "GuardMetaLiveMachine";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("armed", DataType::boolean(), "false");

    StateNode s1("s1", "s1");
    ir.states.push_back(s1);

    TransitionEdge edge;
    edge.source_id = "s1";
    edge.target_id = "s1";
    edge.trigger = SignalTrigger("ARM");

    ActionSignature act;
    act.assignments.emplace_back(LValueTarget("armed"), "true");
    edge.transition_action = act;
    ir.add_transition(edge);

    ir.add_guard("is_armed", "", std::optional<std::string>{"armed == true"},
                 std::optional<std::string>{"armed == true"});
    TransitionEdge edge2;
    edge2.source_id = "s1";
    edge2.target_id = "s1";
    edge2.trigger = SignalTrigger("FIRE");
    edge2.guard = "is_armed";
    ir.add_transition(edge2);

    DiagnosticEngine diag;
    DeadActionEliminationPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    ASSERT_EQ(ir.transitions[0].transition_action->assignments.size(), 1u);
    EXPECT_EQ(ir.transitions[0].transition_action->assignments[0].target.name, "armed");
}

// ============================================================================
// RegisterLivenessPass Tests
// ============================================================================

/**
 * @brief Verify RegisterLivenessPass shares hardware register allocations for variables with disjoint lifetimes.
 * @scenario Variable 'v1' is active only in phase 1 (s1 -> s2); variable 'v2' is active only in phase 2 (s2 -> s3).
 * @expected Both variables receive the identical hardware register index, demonstrating register reuse.
 */
TEST(RegisterLiveness, DisjointVariableLifetimes_SharesAllocatedRegisters) {
    FsmIr ir;
    ir.name = "RegAllocMachine";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("v1", DataType::int32(), "0");
    ir.variables.emplace_back("v2", DataType::int32(), "0");

    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    StateNode s3("s3", "s3");
    ir.states.push_back(s1);
    ir.states.push_back(s2);
    ir.states.push_back(s3);

    // Phase 1: s1 -> s2 writes v1
    TransitionEdge t1;
    t1.source_id = "s1";
    t1.target_id = "s2";
    t1.trigger = SignalTrigger("STEP1");
    ActionSignature a1;
    StoreOp op1;
    op1.target = LValueTarget("v1");
    op1.expression = "10";
    a1.instructions.emplace_back(op1);
    t1.transition_action = a1;
    ir.add_transition(t1);

    // s2 checks v1 and dies: transition s2 -> s3 writes v2, never reads v1 again
    TransitionEdge t2;
    t2.source_id = "s2";
    t2.target_id = "s3";
    t2.trigger = SignalTrigger("STEP2");
    t2.guard = "v1 == 10";
    t2.guard_ast = GuardAstNode("v1 == 10");
    ActionSignature a2;
    StoreOp op2;
    op2.target = LValueTarget("v2");
    op2.expression = "99";
    a2.instructions.emplace_back(op2);
    t2.transition_action = a2;
    ir.add_transition(t2);

    // s3 checks v2
    TransitionEdge t3;
    t3.source_id = "s3";
    t3.target_id = "s3";
    t3.trigger = SignalTrigger("CHECK");
    t3.guard = "v2 == 99";
    t3.guard_ast = GuardAstNode("v2 == 99");
    ir.add_transition(t3);

    DiagnosticEngine diag;
    RegisterLivenessPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    ASSERT_TRUE(ir.variables[0].register_index.has_value());
    ASSERT_TRUE(ir.variables[1].register_index.has_value());

    // Because v1 and v2 have completely disjoint active lifetimes across phases, they share the SAME hardware register!
    EXPECT_EQ(*ir.variables[0].register_index, *ir.variables[1].register_index);
}

/**
 * @brief Verify RegisterLivenessPass assigns distinct register allocations for simultaneously interfering variables.
 * @scenario Variables 'vx' and 'vy' are both evaluated simultaneously within the same transition guard expression.
 * @expected 'vx' and 'vy' are allocated different register indices due to lifetime interference.
 */
TEST(RegisterLiveness, InterferingVariableLifetimes_AllocatesDistinctRegisters) {
    FsmIr ir;
    ir.name = "InterferenceMachine";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("vx", DataType::int32(), "0");
    ir.variables.emplace_back("vy", DataType::int32(), "0");

    StateNode s1("s1", "s1");
    ir.states.push_back(s1);

    // Both vx and vy are read simultaneously in the same guard
    TransitionEdge t;
    t.source_id = "s1";
    t.target_id = "s1";
    t.trigger = SignalTrigger("COMPUTE");
    t.guard = "vx + vy > 10";
    t.guard_ast = GuardAstNode("vx + vy > 10");
    ir.add_transition(t);

    DiagnosticEngine diag;
    RegisterLivenessPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    ASSERT_TRUE(ir.variables[0].register_index.has_value());
    ASSERT_TRUE(ir.variables[1].register_index.has_value());

    // Because vx and vy interfere, they MUST receive different registers!
    EXPECT_NE(*ir.variables[0].register_index, *ir.variables[1].register_index);
}

/**
 * @brief Regression: `RegisterLivenessPass` resolves symbolic guard names against `FsmIr::guards`
 * so variables read simultaneously inside a `GuardModel` receive distinct hardware registers.
 */
TEST(RegisterLiveness, SymbolicGuardMetadata_TracksInterferenceAcrossGuardModel) {
    FsmIr ir;
    ir.name = "SymbolicGuardInterference";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("vx", DataType::int32(), "0");
    ir.variables.emplace_back("vy", DataType::int32(), "0");

    StateNode s1("s1", "s1");
    ir.states.push_back(s1);

    ir.add_guard("g_sum", "", std::optional<std::string>{"vx + vy > 10"}, std::optional<std::string>{"vx + vy > 10"});

    TransitionEdge t;
    t.source_id = "s1";
    t.target_id = "s1";
    t.trigger = SignalTrigger("COMPUTE");
    t.guard = "g_sum";
    ir.add_transition(t);

    DiagnosticEngine diag;
    RegisterLivenessPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    ASSERT_TRUE(ir.variables[0].register_index.has_value());
    ASSERT_TRUE(ir.variables[1].register_index.has_value());
    EXPECT_NE(*ir.variables[0].register_index, *ir.variables[1].register_index);
}

/**
 * @brief Verify RegisterLivenessPass tracks variable uses and defs inside condition_action StoreOp instructions.
 */
TEST(RegisterLiveness, ConditionActionStoreOp_TracksUseAndDefCorrectly) {
    FsmIr ir;
    ir.name = "ConditionActionLivenessMachine";
    ir.initial_state_id = "s1";

    ir.variables.emplace_back("v_cond", DataType::int32(), "0");
    ir.variables.emplace_back("v_trans", DataType::int32(), "0");

    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    // s1 -> s2 defines both v_cond and v_trans
    TransitionEdge t1;
    t1.source_id = "s1";
    t1.target_id = "s2";
    t1.trigger = SignalTrigger("INIT_VARS");
    ActionSignature init_act;
    StoreOp st1;
    st1.target = LValueTarget("v_cond");
    st1.expression = "10";
    init_act.instructions.emplace_back(st1);
    StoreOp st2;
    st2.target = LValueTarget("v_trans");
    st2.expression = "20";
    init_act.instructions.emplace_back(st2);
    t1.transition_action = init_act;
    ir.add_transition(t1);

    // s2 -> s1 reads v_cond in condition_action and v_trans in transition_action
    TransitionEdge t2;
    t2.source_id = "s2";
    t2.target_id = "s1";
    t2.trigger = SignalTrigger("STEP");

    ActionSignature cond_act;
    StoreOp cond_st;
    cond_st.target = LValueTarget("v_cond");
    cond_st.op = AssignmentOp::AddAssign;
    cond_st.expression = "1";
    cond_act.instructions.emplace_back(cond_st);
    t2.condition_action = cond_act;

    ActionSignature trans_act;
    StoreOp trans_st;
    trans_st.target = LValueTarget("v_trans");
    trans_st.op = AssignmentOp::AddAssign;
    trans_st.expression = "v_cond";
    trans_act.instructions.emplace_back(trans_st);
    t2.transition_action = trans_act;
    ir.add_transition(t2);

    DiagnosticEngine diag;
    RegisterLivenessPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    ASSERT_TRUE(ir.variables[0].register_index.has_value());
    ASSERT_TRUE(ir.variables[1].register_index.has_value());
    // Both v_cond and v_trans are live across s2 into t2, so they must get distinct registers
    EXPECT_NE(*ir.variables[0].register_index, *ir.variables[1].register_index);
}

// ============================================================================
// TransitionFusionPass Tests
// ============================================================================

/**
 * @brief Verify TransitionFusionPass fuses transient intermediate states and concatenates guards and actions.
 * @scenario State 's_start' transitions on 'EV1' to transient state 's_trans', which immediately transitions to
 * 's_end'.
 * @expected Transient state 's_trans' is eliminated; a direct fused transition connects 's_start' to 's_end'.
 */
TEST(TransitionFusion, TransientIntermediateState_FusesTransitionsAndBypassesState) {
    FsmIr ir;
    ir.name = "FusionMachine";
    ir.initial_state_id = "s_start";

    StateNode s_start("s_start", "s_start");
    StateNode s_trans("s_trans", "s_trans");
    ActionSignature a1("act1");
    StoreOp op1;
    op1.target = LValueTarget("x");
    op1.expression = "x + 1";
    a1.instructions.emplace_back(op1);
    s_trans.exit_actions.push_back(a1);
    StateNode s_end("s_end", "s_end");
    ir.states.push_back(s_start);
    ir.states.push_back(s_trans);
    ir.states.push_back(s_end);

    // Transition 1: s_start -> s_trans on event EV1 with guard G1
    TransitionEdge t1;
    t1.source_id = "s_start";
    t1.target_id = "s_trans";
    t1.trigger = SignalTrigger("EV1");
    t1.guard = "x > 0";
    t1.guard_ast = GuardAstNode("x > 0");
    ir.add_transition(t1);

    // Transition 2: s_trans -> s_end immediate (AnonymousTrigger) unguarded with action A2
    TransitionEdge t2;
    t2.source_id = "s_trans";
    t2.target_id = "s_end";
    t2.trigger = AnonymousTrigger{};
    ActionSignature a2("act2");
    StoreOp op2;
    op2.target = LValueTarget("y");
    op2.expression = "y * 2";
    a2.instructions.emplace_back(op2);
    t2.transition_action = a2;
    ir.add_transition(t2);

    DiagnosticEngine diag;
    TransitionFusionPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // s_trans must have been removed!
    EXPECT_EQ(ir.states.size(), 2);
    EXPECT_EQ(ir.find_state("s_trans"), nullptr);

    // Fused transition must connect s_start directly to s_end
    ASSERT_EQ(ir.transitions.size(), 1);
    const auto& fused = ir.transitions[0];
    EXPECT_EQ(fused.source_id, "s_start");
    EXPECT_EQ(fused.target_id, "s_end");

    // Trigger must be EV1
    ASSERT_TRUE(std::holds_alternative<SignalTrigger>(fused.trigger));
    EXPECT_EQ(std::get<SignalTrigger>(fused.trigger).signal_name, "EV1");

    // Guard from incoming transition is preserved
    ASSERT_TRUE(fused.guard.has_value());
    EXPECT_TRUE(fused.guard->find("x > 0") != std::string::npos);

    // Action must chain both act1 and act2 instructions
    ASSERT_TRUE(fused.transition_action.has_value());
    EXPECT_EQ(fused.transition_action->instructions.size(), 2);
}

/**
 * @brief Regression (BUG-66): TransitionFusionPass must NOT fuse or delete an intermediate state whose
 * outgoing completion transition is guarded, because when the guard is false the machine must remain in Mid.
 */
TEST(TransitionFusion, GuardedCompletionTransition_PreservesIntermediateState) {
    FsmIr ir;
    ir.name = "GuardedCompModel";
    ir.initial_state_id = "A";
    ir.initial_state = "A";
    ir.states.emplace_back("A", "A");
    ir.states.emplace_back("Mid", "Mid");
    ir.states.emplace_back("B", "B");

    TransitionEdge t1("A", "Mid", "EvGo");
    ir.add_transition(t1);

    TransitionEdge t2("Mid", "B", "");
    t2.trigger = AnonymousTrigger{};
    t2.set_guard("x > 50");
    ir.add_transition(t2);

    DiagnosticEngine diag;
    TransitionFusionPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_NE(ir.find_state("Mid"), nullptr);
    EXPECT_EQ(ir.transitions.size(), 2U);
}

/**
 * @brief Verify TransitionFusionPass preserves states requiring external triggers or designated as initial states.
 * @scenario Two states with non-immediate event triggers ('EV1' and 'EV2').
 * @expected Neither state is fused or removed, maintaining explicit state machine topology.
 */
TEST(TransitionFusion, StatesWithExternalTriggersOrInitial_PreservedWithoutFusion) {
    FsmIr ir;
    ir.name = "NonTransientMachine";
    ir.initial_state_id = "s1";

    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    // s1 -> s2 with external event trigger EV
    TransitionEdge t1;
    t1.source_id = "s1";
    t1.target_id = "s2";
    t1.trigger = SignalTrigger("EV1");
    ir.add_transition(t1);

    // s2 -> s1 also has external event trigger EV2 (NOT immediate!)
    TransitionEdge t2;
    t2.source_id = "s2";
    t2.target_id = "s1";
    t2.trigger = SignalTrigger("EV2");
    ir.add_transition(t2);

    DiagnosticEngine diag;
    TransitionFusionPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // Neither state should be removed!
    EXPECT_EQ(ir.states.size(), 2);
    EXPECT_EQ(ir.transitions.size(), 2);
}

/**
 * @brief Verify TransitionFusionPass preserves composite initial substates and states with do_activity.
 */
TEST(TransitionFusion, CompositeInitialSubstateOrDoActivity_PreservedWithoutFusion) {
    FsmIr ir;
    ir.name = "HierarchicalWithActivities";
    ir.initial_state = "Parent";

    StateNode parent("Parent", "Parent composite");
    parent.is_composite = true;
    parent.initial_sub_state = "SubInit";
    parent.children_ids = {"subinit_id", "subother_id"};

    StateNode sub_init("SubInit", "Initial substate");
    sub_init.id = "subinit_id";
    sub_init.parent_state = "Parent";

    StateNode sub_other("SubOther", "Target substate");
    sub_other.id = "subother_id";
    sub_other.parent_state = "Parent";

    StateNode active_do("ActiveDo", "State with do activity");
    active_do.do_activity = "LongComputation";

    ir.states.push_back(parent);
    ir.states.push_back(sub_init);
    ir.states.push_back(sub_other);
    ir.states.push_back(active_do);

    // Incoming and immediate outgoing from SubInit: must NOT be fused because it is initial_sub_state
    TransitionEdge t1;
    t1.source = "Parent";
    t1.target = "SubInit";
    t1.trigger = SignalTrigger("EvEnter");
    ir.add_transition(t1);

    TransitionEdge t2;
    t2.source = "SubInit";
    t2.target = "SubOther";
    t2.trigger = AnonymousTrigger{};
    ir.add_transition(t2);

    // Incoming and immediate outgoing from ActiveDo: must NOT be fused because of do_activity
    TransitionEdge t3;
    t3.source = "SubOther";
    t3.target = "ActiveDo";
    t3.trigger = SignalTrigger("EvCompute");
    ir.add_transition(t3);

    TransitionEdge t4;
    t4.source = "ActiveDo";
    t4.target = "SubOther";
    t4.trigger = AnonymousTrigger{};
    ir.add_transition(t4);

    DiagnosticEngine diag;
    TransitionFusionPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // Both SubInit and ActiveDo must remain preserved in ir.states
    EXPECT_NE(ir.find_state("SubInit"), nullptr);
    EXPECT_NE(ir.find_state("ActiveDo"), nullptr);
}

// ============================================================================
// CommonActionFactoringPass Tests
// ============================================================================

/**
 * @brief Verify CommonActionFactoringPass factors common transition actions on convergent edges into target entry.
 * @scenario Convergent transitions from 's1' and 's2' to 'target' execute identical action 'counter = counter + 1'.
 * @expected Action is factored into target entry actions and stripped from the convergent transitions.
 */
TEST(CommonActionFactoring, ConvergentIncomingEdges_FactorsActionIntoTargetEntry) {
    FsmIr ir;
    ir.name = "ConvergentFactoringFSM";
    ir.initial_state_id = "init";

    StateNode init("init", "init");
    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    StateNode target("target", "target");

    ir.states.push_back(init);
    ir.states.push_back(s1);
    ir.states.push_back(s2);
    ir.states.push_back(target);

    // Initial transition to s1
    TransitionEdge t0;
    t0.source_id = "init";
    t0.target_id = "s1";
    ir.add_transition(t0);

    // Shared common action
    ActionSignature shared_act;
    StoreOp op;
    op.target = LValueTarget("counter");
    op.expression = "counter + 1";
    shared_act.instructions.emplace_back(op);

    // s1 -> target with shared_act
    TransitionEdge t1;
    t1.source_id = "s1";
    t1.target_id = "target";
    t1.trigger = SignalTrigger("EV1");
    t1.transition_action = shared_act;
    ir.add_transition(t1);

    // s2 -> target with shared_act
    TransitionEdge t2;
    t2.source_id = "s2";
    t2.target_id = "target";
    t2.trigger = SignalTrigger("EV2");
    t2.transition_action = shared_act;
    ir.add_transition(t2);

    DiagnosticEngine diag;
    CommonActionFactoringPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // The shared action must now be factored into target's entry actions
    const auto* tgt = ir.find_state("target");
    ASSERT_NE(tgt, nullptr);
    ASSERT_EQ(tgt->entry_actions.size(), 1u);
    EXPECT_EQ(tgt->entry_actions[0].instructions.size(), 1u);

    // And removed from the convergent transitions
    EXPECT_FALSE(ir.transitions[1].transition_action.has_value());
    EXPECT_FALSE(ir.transitions[2].transition_action.has_value());
}

/**
 * @brief Verify CommonActionFactoringPass factors common transition actions on divergent edges into source exit.
 * @scenario Divergent transitions from 'src' to 't1' and 't2' execute identical action 'log_val = 100'.
 * @expected Action is factored into 'src' exit actions and stripped from outgoing transitions.
 */
TEST(CommonActionFactoring, DivergentOutgoingEdges_FactorsActionIntoSourceExit) {
    FsmIr ir;
    ir.name = "DivergentFactoringFSM";
    ir.initial_state_id = "src";

    StateNode src("src", "src");
    StateNode t1_st("t1", "t1");
    StateNode t2_st("t2", "t2");

    ir.states.push_back(src);
    ir.states.push_back(t1_st);
    ir.states.push_back(t2_st);

    ActionSignature shared_act;
    StoreOp op;
    op.target = LValueTarget("log_val");
    op.expression = "100";
    shared_act.instructions.emplace_back(op);

    // src -> t1 with shared_act
    TransitionEdge e1;
    e1.source_id = "src";
    e1.target_id = "t1";
    e1.trigger = SignalTrigger("EV_A");
    e1.transition_action = shared_act;
    ir.add_transition(e1);

    // src -> t2 with shared_act
    TransitionEdge e2;
    e2.source_id = "src";
    e2.target_id = "t2";
    e2.trigger = SignalTrigger("EV_B");
    e2.transition_action = shared_act;
    ir.add_transition(e2);

    DiagnosticEngine diag;
    CommonActionFactoringPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // The shared action must now be factored into src's exit actions
    const auto* s = ir.find_state("src");
    ASSERT_NE(s, nullptr);
    ASSERT_EQ(s->exit_actions.size(), 1u);
    EXPECT_EQ(s->exit_actions[0].instructions.size(), 1u);

    // And removed from the outgoing transitions
    EXPECT_FALSE(ir.transitions[0].transition_action.has_value());
    EXPECT_FALSE(ir.transitions[1].transition_action.has_value());
}

/**
 * @brief Verify CommonActionFactoringPass avoids hoisting into initial state entry actions to protect reset semantics.
 * @scenario Incoming transitions reset the machine to 'start' (initial state), executing action 'flag = 1'.
 * @expected Initial state entry actions are untouched; actions remain on transitions to prevent execution at power-on.
 */
TEST(CommonActionFactoring, InitialStateWithIncomingEdges_PreservesInitialStateSemantics) {
    FsmIr ir;
    ir.name = "InitialPreserveFSM";
    ir.initial_state_id = "start";

    StateNode start("start", "start");
    StateNode s1("s1", "s1");
    StateNode s2("s2", "s2");
    ir.states.push_back(start);
    ir.states.push_back(s1);
    ir.states.push_back(s2);

    ActionSignature act;
    StoreOp op;
    op.target = LValueTarget("flag");
    op.expression = "1";
    act.instructions.emplace_back(op);

    TransitionEdge e1;
    e1.source_id = "s1";
    e1.target_id = "start";
    e1.trigger = SignalTrigger("RESET1");
    e1.transition_action = act;
    ir.add_transition(e1);

    TransitionEdge e2;
    e2.source_id = "s2";
    e2.target_id = "start";
    e2.trigger = SignalTrigger("RESET2");
    e2.transition_action = act;
    ir.add_transition(e2);

    DiagnosticEngine diag;
    CommonActionFactoringPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // Start state is the initial state: must NOT have action factored into entry actions!
    const auto* s = ir.find_state("start");
    ASSERT_NE(s, nullptr);
    EXPECT_TRUE(s->entry_actions.empty());
    EXPECT_TRUE(ir.transitions[0].transition_action.has_value());
    EXPECT_TRUE(ir.transitions[1].transition_action.has_value());
}

/**
 * @brief Verify TransitionFusionPass preserves intermediate states referenced in formal properties.
 */
TEST(TransitionFusion, StateReferencedByFormalProperty_PreservedWithoutFusion) {
    FsmIr ir;
    ir.name = "PropertyPreservedFusionFSM";
    ir.initial_state_id = "s_start";

    ir.states.emplace_back("s_start", "s_start");
    ir.states.emplace_back("s_verify", "s_verify");
    ir.states.emplace_back("s_end", "s_end");

    TransitionEdge t1;
    t1.source_id = "s_start";
    t1.target_id = "s_verify";
    t1.trigger = SignalTrigger("GO");
    ir.add_transition(t1);

    TransitionEdge t2;
    t2.source_id = "s_verify";
    t2.target_id = "s_end";
    t2.trigger = AnonymousTrigger{};
    ir.add_transition(t2);

    ir.add_property(FormalProperty("VerifyReached", PropertyKind::Reachability, "F(s_verify)"));

    DiagnosticEngine diag;
    TransitionFusionPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // s_verify is referenced in ir.properties and must NOT be fused away
    EXPECT_NE(ir.find_state("s_verify"), nullptr);
    EXPECT_EQ(ir.states.size(), 3u);
}

/**
 * @brief Regression: TransitionFusionPass preserves intermediate states carrying traceability requirements and
 * retains priority, transition kind, and edge traceability_reqs on fused transitions.
 */
TEST(TransitionFusion, PreservesTraceabilityReqsAndEdgeMetadata) {
    FsmIr ir;
    ir.name = "FusionMetadataFSM";
    ir.initial_state_id = "s_start";

    ir.states.emplace_back("s_start", "s_start");
    StateNode s_req("s_req", "s_req");
    s_req.traceability_reqs.push_back("REQ_MID");
    ir.states.push_back(std::move(s_req));
    ir.states.emplace_back("s_mid", "s_mid");
    ir.states.emplace_back("s_end", "s_end");

    TransitionEdge t_keep1("s_start", "s_req", "GO1");
    t_keep1.source_id = "s_start";
    t_keep1.target_id = "s_req";
    ir.add_transition(t_keep1);

    TransitionEdge t_keep2("s_req", "s_end", "");
    t_keep2.source_id = "s_req";
    t_keep2.target_id = "s_end";
    t_keep2.trigger = AnonymousTrigger{};
    ir.add_transition(t_keep2);

    TransitionEdge t1("s_start", "s_mid", "GO2");
    t1.source_id = "s_start";
    t1.target_id = "s_mid";
    t1.priority = 3;
    t1.kind = TransitionEdgeKind::Local;
    t1.traceability_reqs.push_back("REQ_E1");
    ir.add_transition(t1);

    TransitionEdge t2("s_mid", "s_end", "");
    t2.source_id = "s_mid";
    t2.target_id = "s_end";
    t2.trigger = AnonymousTrigger{};
    t2.target_is_history = true;
    t2.traceability_reqs.push_back("REQ_E2");
    ir.add_transition(t2);

    DiagnosticEngine diag;
    TransitionFusionPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    // s_req has traceability_reqs and must not be fused away
    EXPECT_NE(ir.find_state("s_req"), nullptr);
    // s_mid has no traceability_reqs and should be fused
    EXPECT_EQ(ir.find_state("s_mid"), nullptr);

    bool found_fused = false;
    for (const auto& t : ir.transitions) {
        if (t.event == "GO2") {
            found_fused = true;
            EXPECT_EQ(t.priority, 3u);
            EXPECT_EQ(t.kind, TransitionEdgeKind::Local);
            EXPECT_TRUE(t.target_is_history);
            EXPECT_EQ(t.traceability_reqs.size(), 2u);
        }
    }
    EXPECT_TRUE(found_fused);
}

/**
 * @brief Regression (BUG-125): DeadActionEliminationPass preserves stores read inside `do_activity_action`,
 * and RegisterLivenessPass assigns distinct register indices to variables simultaneously live in `do_activity_action`.
 */
TEST(DeadActionElimination, DoActivityActionReads_PreservedAndLivenessDistinct) {
    FsmIr ir;
    ir.name = "DoActivityLive";
    ir.initial_state = "Idle";
    ir.initial_state_id = "Idle";
    ir.variables.emplace_back("a", DataType::int32(), "0");
    ir.variables.emplace_back("b", DataType::int32(), "0");
    ir.ports.emplace_back("out_sum", DataType::int32(), PortDirection::Out);

    StateNode idle("Idle", "Idle");
    ActionSignature init_ab("InitAB");
    init_ab.assignments.emplace_back(LValueTarget("a"), "10");
    init_ab.assignments.emplace_back(LValueTarget("b"), "32");
    idle.entry_actions.push_back(init_ab);
    ir.states.push_back(idle);

    StateNode run("Run", "Run");
    ActionSignature do_sum("DoSum");
    PortWriteOp pw;
    pw.port_name = "out_sum";
    pw.expression = "a + b";
    do_sum.instructions.emplace_back(pw);
    run.do_activity = "DoSum";
    run.do_activity_action = do_sum;
    ir.states.push_back(run);

    TransitionEdge t("Idle", "Run", "EvGo");
    t.source_id = "Idle";
    t.target_id = "Run";
    ir.add_transition(t);

    DiagnosticEngine diag;
    DeadActionEliminationPass dae;
    EXPECT_TRUE(dae.run(ir, diag));
    const auto* idle_after = ir.find_state("Idle");
    ASSERT_NE(idle_after, nullptr);
    ASSERT_FALSE(idle_after->entry_actions.empty());
    EXPECT_EQ(idle_after->entry_actions[0].assignments.size(), 2U);

    RegisterLivenessPass liveness;
    EXPECT_TRUE(liveness.run(ir, diag));
    const auto* va = ir.find_variable("a");
    const auto* vb = ir.find_variable("b");
    ASSERT_NE(va, nullptr);
    ASSERT_NE(vb, nullptr);
    ASSERT_TRUE(va->register_index.has_value());
    ASSERT_TRUE(vb->register_index.has_value());
    EXPECT_NE(*va->register_index, *vb->register_index);
}

/**
 * @brief Regression (BUG-126): TransitionFusionPass does not fuse a transient substate across a composite
 * ancestor carrying `entry_actions` or `exit_actions`, preserving hierarchical boundary semantics.
 */
TEST(TransitionFusion, CrossCompositeStatefulBoundary_PreservedWithoutFusion) {
    FsmIr ir;
    ir.name = "BoundaryFusionGuard";
    ir.initial_state = "Idle";
    ir.initial_state_id = "Idle";

    StateNode idle("Idle", "Idle");
    StateNode comp("Comp", "Comp");
    comp.is_composite = true;
    comp.initial_sub_state = "Start";
    ActionSignature comp_ent("CompEnter");
    comp_ent.assignments.emplace_back(LValueTarget("log_val"), "log_val + 10");
    comp.entry_actions.push_back(comp_ent);
    StateNode start("Start", "Start", "Comp");
    StateNode mid("Mid", "Mid", "Comp");
    StateNode done("Done", "Done");
    ir.states = {idle, comp, start, mid, done};

    TransitionEdge t1("Idle", "Mid", "EvGo");
    t1.source_id = "Idle";
    t1.target_id = "Mid";
    ir.add_transition(t1);

    TransitionEdge t2("Mid", "Done", "");
    t2.source_id = "Mid";
    t2.target_id = "Done";
    t2.trigger = AnonymousTrigger{};
    ir.add_transition(t2);

    DiagnosticEngine diag;
    TransitionFusionPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_NE(ir.find_state("Mid"), nullptr);
}
