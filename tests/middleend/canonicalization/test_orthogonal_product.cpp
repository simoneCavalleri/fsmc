/**
 * @file test_orthogonal_product.cpp
 * @brief Unit tests for OrthogonalProductPass Cartesian product canonicalization.
 */

#include <gtest/gtest.h>

#include <unordered_set>

#include "fsm/diagnostic/diagnostic_engine.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/middleend/passes/boundary_action_fusion_pass.hpp"
#include "fsm/middleend/passes/fork_join_lowering_pass.hpp"
#include "fsm/middleend/passes/orthogonal_interference_pass.hpp"
#include "fsm/middleend/passes/orthogonal_product_pass.hpp"

using namespace fsm::diagnostic;
using namespace fsm::middleend::passes;
using namespace fsm::ir;

namespace {

/**
 * @brief Verify OrthogonalProductPass expands concurrent regions into Cartesian product states.
 * @scenario Parallel state 'DualChannel' with 2 orthogonal regions (A with A1, A2; B with B1, B2).
 * @expected Composite state with 4 Cartesian product states (A1_B1, A1_B2, A2_B1, A2_B2) and synchronized transitions.
 */
TEST(OrthogonalProduct, ConcurrentRegions_ExpandedToCartesianProductStates) {
    FsmIr model;
    model.name = "DualChannelController";

    auto& par = model.add_state("DualChannel", "", StateKind::Parallel);
    OrthogonalRegion r1;
    r1.id = "RegionA";
    r1.name = "RegionA";
    r1.initial_state_id = "A1";
    r1.state_ids = {"A1", "A2"};

    OrthogonalRegion r2;
    r2.id = "RegionB";
    r2.name = "RegionB";
    r2.initial_state_id = "B1";
    r2.state_ids = {"B1", "B2"};

    par.orthogonal_regions.push_back(r1);
    par.orthogonal_regions.push_back(r2);

    model.add_state("A1", "RegionA");
    model.add_state("A2", "RegionA");
    model.add_state("B1", "RegionB");
    model.add_state("B2", "RegionB");

    TransitionEdge t1;
    t1.source = "A1";
    t1.target = "A2";
    t1.event = "EvA";
    model.add_transition(t1);

    TransitionEdge t2;
    t2.source = "B1";
    t2.target = "B2";
    t2.event = "EvB";
    model.add_transition(t2);

    OrthogonalProductPass pass;
    DiagnosticEngine diag;
    bool ok = pass.run(model, diag);

    EXPECT_TRUE(ok);
    const auto* updated_par = model.find_state("DualChannel");
    ASSERT_NE(updated_par, nullptr);
    EXPECT_EQ(updated_par->kind, StateKind::Composite);
    EXPECT_TRUE(updated_par->orthogonal_regions.empty());

    // Should have 4 product states and no individual A1/A2/B1/B2
    EXPECT_EQ(model.find_state("A1"), nullptr);
    EXPECT_EQ(model.find_state("B1"), nullptr);

    const auto* s_a1_b1 = model.find_state("DualChannel_A1_B1");
    const auto* s_a1_b2 = model.find_state("DualChannel_A1_B2");
    const auto* s_a2_b1 = model.find_state("DualChannel_A2_B1");
    const auto* s_a2_b2 = model.find_state("DualChannel_A2_B2");

    EXPECT_NE(s_a1_b1, nullptr);
    EXPECT_NE(s_a1_b2, nullptr);
    EXPECT_NE(s_a2_b1, nullptr);
    EXPECT_NE(s_a2_b2, nullptr);

    EXPECT_EQ(updated_par->initial_sub_state, "DualChannel_A1_B1");
}

/**
 * @brief Reject malformed parallel states instead of silently changing their semantics.
 * @scenario Run OrthogonalProductPass on a parallel state with only one region.
 * @expected The pass reports EORTHO001, leaves the state parallel, and performs no lowering.
 */
TEST(OrthogonalProduct, IncompleteParallelState_ReportsDiagnosticWithoutMutation) {
    FsmIr model;
    model.name = "IncompleteParallelController";
    model.add_state("ParallelRoot", "", StateKind::Parallel);

    OrthogonalRegion only_region;
    only_region.id = "OnlyRegion";
    only_region.name = "OnlyRegion";
    only_region.initial_state_id = "Idle";
    only_region.state_ids = {"Idle"};
    model.find_state_mut("ParallelRoot")->orthogonal_regions.push_back(only_region);
    model.add_state("Idle", "OnlyRegion");

    OrthogonalProductPass pass;
    DiagnosticEngine diagnostics;
    EXPECT_FALSE(pass.run(model, diagnostics));
    ASSERT_EQ(diagnostics.get_diagnostics().size(), 1u);
    EXPECT_EQ(diagnostics.get_diagnostics().front().code, "EORTHO001");
    ASSERT_NE(model.find_state("ParallelRoot"), nullptr);
    EXPECT_EQ(model.find_state("ParallelRoot")->kind, StateKind::Parallel);
}

/**
 * @brief Preserve and update the parallel parent after vector-backed state replacement.
 * @scenario Lower two orthogonal regions while product states are erased and inserted in the state vector.
 * @expected The original parent remains addressable as a composite with the generated initial product state.
 */
TEST(OrthogonalProduct, ParentState_RemainsValidAfterProductReplacement) {
    FsmIr model;
    model.name = "StableParentController";
    auto& parent = model.add_state("ParallelRoot", "", StateKind::Parallel);

    OrthogonalRegion first;
    first.id = "First";
    first.name = "First";
    first.initial_state_id = "FirstIdle";
    first.state_ids = {"FirstIdle"};
    OrthogonalRegion second;
    second.id = "Second";
    second.name = "Second";
    second.initial_state_id = "SecondIdle";
    second.state_ids = {"SecondIdle"};
    parent.orthogonal_regions = {first, second};
    model.add_state("FirstIdle", "First");
    model.add_state("SecondIdle", "Second");

    OrthogonalProductPass pass;
    DiagnosticEngine diagnostics;
    ASSERT_TRUE(pass.run(model, diagnostics));
    const auto* updated_parent = model.find_state("ParallelRoot");
    ASSERT_NE(updated_parent, nullptr);
    EXPECT_EQ(updated_parent->kind, StateKind::Composite);
    EXPECT_EQ(updated_parent->initial_sub_state, "ParallelRoot_FirstIdle_SecondIdle");
}

/**
 * @brief Regression test: no zombie transitions survive the purge step.
 *
 * @scenario A parallel state 'P' has two regions (R1: {X, Y}, R2: {A, B}).
 *   An intra-region transition exists: X --Ev--> Operational_Y_A (i.e. the
 *   target has been remapped by step 5 before the purge).  With the old "&&"
 *   condition the purge missed this transition because its target was no longer
 *   in all_sub_state_names, leaving a zombie transition that caused the emitter
 *   to reference the undeclared type 'X'.
 *
 * @expected After lowering, no transition whose source is one of the original
 *   sub-states (X, Y, A, B) remains in the IR.
 */
TEST(OrthogonalProduct, ZombieTransitions_AreFullyPurgedAfterTargetRemap) {
    FsmIr model;
    model.name = "ZombieController";

    // Parallel parent with two regions
    auto& par = model.add_state("P", "", StateKind::Parallel);

    OrthogonalRegion r1;
    r1.id = "R1";
    r1.name = "R1";
    r1.initial_state_id = "X";
    r1.state_ids = {"X", "Y"};

    OrthogonalRegion r2;
    r2.id = "R2";
    r2.name = "R2";
    r2.initial_state_id = "A";
    r2.state_ids = {"A", "B"};

    par.orthogonal_regions = {r1, r2};

    model.add_state("X", "R1");
    model.add_state("Y", "R1");
    model.add_state("A", "R2");
    model.add_state("B", "R2");

    // Intra-region transition: X --Ev1--> Y (within R1)
    TransitionEdge t1;
    t1.source = "X";
    t1.target = "Y";
    t1.event = "Ev1";
    model.add_transition(t1);

    // Intra-region transition: A --Ev2--> B (within R2)
    TransitionEdge t2;
    t2.source = "A";
    t2.target = "B";
    t2.event = "Ev2";
    model.add_transition(t2);

    OrthogonalProductPass pass;
    DiagnosticEngine diag;
    ASSERT_TRUE(pass.run(model, diag));

    // No transition may have a pre-lowering sub-state as its source.
    // Before the fix, t1 and t2 could survive as zombies when the target had
    // been remapped (target no longer in all_sub_state_names → "&&" missed them).
    const std::unordered_set<std::string> pre_lowering_sources{"X", "Y", "A", "B"};
    for (const auto& t : model.transitions) {
        EXPECT_EQ(pre_lowering_sources.count(t.source), 0u)
            << "Zombie transition survived purge: " << t.source << " --" << t.event << "--> " << t.target;
    }

    // Sanity: original sub-states must not be present in model.states either.
    EXPECT_EQ(model.find_state("X"), nullptr);
    EXPECT_EQ(model.find_state("Y"), nullptr);
    EXPECT_EQ(model.find_state("A"), nullptr);
    EXPECT_EQ(model.find_state("B"), nullptr);

    // Product states must exist.
    EXPECT_NE(model.find_state("P_X_A"), nullptr);
    EXPECT_NE(model.find_state("P_X_B"), nullptr);
    EXPECT_NE(model.find_state("P_Y_A"), nullptr);
    EXPECT_NE(model.find_state("P_Y_B"), nullptr);
}

/**
 * @brief External transition targeting a sub-state is remapped to the matching first product state.
 *
 * @scenario An external state 'Idle' transitions into sub-state 'X' of a parallel region.
 *   After lowering, the target must be remapped to the first product state that contains 'X'.
 *
 * @expected The transition from 'Idle' now targets a product state, not the removed 'X'.
 */
TEST(OrthogonalProduct, ExternalTransition_TargetingSubState_RemappedToProductState) {
    FsmIr model;
    model.name = "ExternalRemapController";

    model.add_state("Idle");

    auto& par = model.add_state("P", "", StateKind::Parallel);

    OrthogonalRegion r1;
    r1.id = "R1";
    r1.name = "R1";
    r1.initial_state_id = "X";
    r1.state_ids = {"X", "Y"};

    OrthogonalRegion r2;
    r2.id = "R2";
    r2.name = "R2";
    r2.initial_state_id = "A";
    r2.state_ids = {"A"};

    par.orthogonal_regions = {r1, r2};
    model.add_state("X", "R1");
    model.add_state("Y", "R1");
    model.add_state("A", "R2");

    // External transition: Idle --Start--> X (sub-state of R1)
    TransitionEdge ext;
    ext.source = "Idle";
    ext.target = "X";
    ext.event = "Start";
    model.add_transition(ext);

    OrthogonalProductPass pass;
    DiagnosticEngine diag;
    ASSERT_TRUE(pass.run(model, diag));

    // The external transition must have been remapped to the first product
    // state that contains 'X', which is 'P_X_A'.
    bool found = false;
    for (const auto& t : model.transitions) {
        if (t.source == "Idle" && t.event == "Start") {
            EXPECT_EQ(t.target, "P_X_A") << "External transition was not remapped to the correct product state";
            found = true;
        }
    }
    EXPECT_TRUE(found) << "External transition from 'Idle' was lost after lowering";
}

/**
 * @brief Verify that a Fork entering orthogonal regions is resolved to the corresponding product state.
 * @scenario State 'Init' transitions via Fork1 to RegionA (A1) and RegionB (B1).
 * @expected ForkJoinLoweringPass synthesizes multi-target edge; OrthogonalProductPass resolves it
 *           to target the Cartesian product state 'DualChannel_A1_B1' directly with target_ids cleared.
 */
TEST(OrthogonalProduct, ForkToParallelRegions_ResolvedToProductState) {
    FsmIr model;
    model.name = "ForkProductModel";
    model.initial_state = "Init";
    model.add_state("Init");

    auto& par = model.add_state("DualChannel", "", StateKind::Parallel);
    OrthogonalRegion r1;
    r1.id = "RegionA";
    r1.name = "RegionA";
    r1.initial_state_id = "A1";
    r1.state_ids = {"A1", "A2"};

    OrthogonalRegion r2;
    r2.id = "RegionB";
    r2.name = "RegionB";
    r2.initial_state_id = "B1";
    r2.state_ids = {"B1", "B2"};

    par.orthogonal_regions = {r1, r2};
    model.add_state("A1", "RegionA");
    model.add_state("A2", "RegionA");
    model.add_state("B1", "RegionB");
    model.add_state("B2", "RegionB");

    // Fork pseudostate
    StateNode fork_node("Fork1");
    fork_node.kind = StateKind::Fork;
    model.add_state(fork_node);

    model.add_transition(TransitionEdge("Init", "Fork1", "EvStart"));
    model.add_transition(TransitionEdge("Fork1", "A1", ""));
    model.add_transition(TransitionEdge("Fork1", "B1", ""));

    DiagnosticEngine diag;
    ASSERT_TRUE(ForkJoinLoweringPass{}.run(model, diag));
    EXPECT_EQ(model.find_state("Fork1"), nullptr);

    OrthogonalProductPass product_pass;
    ASSERT_TRUE(product_pass.run(model, diag));

    // The transition from 'Init' must now directly target the product state 'DualChannel_A1_B1'
    const TransitionEdge* fork_res = nullptr;
    for (const auto& t : model.transitions) {
        if (t.source == "Init" && t.event == "EvStart") {
            fork_res = &t;
            break;
        }
    }
    ASSERT_NE(fork_res, nullptr);
    EXPECT_EQ(fork_res->target, "DualChannel_A1_B1");
    EXPECT_TRUE(fork_res->target_ids.empty());
    EXPECT_TRUE(fork_res->multi_target_ids.empty());
}

/**
 * @brief Verify that a Join rendezvous exiting orthogonal regions is resolved from the corresponding product state.
 * @scenario A2 in RegionA and B2 in RegionB transition to Join1, which transitions to Done.
 * @expected ForkJoinLoweringPass synthesizes multi-source edge; OrthogonalProductPass resolves it
 *           to originate from the Cartesian product state 'DualChannel_A2_B2' directly with source_ids cleared.
 */
TEST(OrthogonalProduct, JoinFromParallelRegions_ResolvedFromProductState) {
    FsmIr model;
    model.name = "JoinProductModel";
    model.initial_state = "DualChannel";

    auto& par = model.add_state("DualChannel", "", StateKind::Parallel);
    OrthogonalRegion r1;
    r1.id = "RegionA";
    r1.name = "RegionA";
    r1.initial_state_id = "A1";
    r1.state_ids = {"A1", "A2"};

    OrthogonalRegion r2;
    r2.id = "RegionB";
    r2.name = "RegionB";
    r2.initial_state_id = "B1";
    r2.state_ids = {"B1", "B2"};

    par.orthogonal_regions = {r1, r2};
    model.add_state("A1", "RegionA");
    model.add_state("A2", "RegionA");
    model.add_state("B1", "RegionB");
    model.add_state("B2", "RegionB");

    // Internal transitions to reach A2 and B2
    model.add_transition(TransitionEdge("A1", "A2", "EvStepA"));
    model.add_transition(TransitionEdge("B1", "B2", "EvStepB"));

    // Join pseudostate
    StateNode join_node("Join1");
    join_node.kind = StateKind::Join;
    model.add_state(join_node);

    model.add_state("Done");

    model.add_transition(TransitionEdge("A2", "Join1", ""));
    model.add_transition(TransitionEdge("B2", "Join1", ""));
    model.add_transition(TransitionEdge("Join1", "Done", "EvComplete"));

    DiagnosticEngine diag;
    ASSERT_TRUE(ForkJoinLoweringPass{}.run(model, diag));
    EXPECT_EQ(model.find_state("Join1"), nullptr);

    OrthogonalProductPass product_pass;
    ASSERT_TRUE(product_pass.run(model, diag));

    // The transition targeting 'Done' must now originate from 'DualChannel_A2_B2'
    const TransitionEdge* join_res = nullptr;
    for (const auto& t : model.transitions) {
        if (t.target == "Done" && t.event == "EvComplete") {
            join_res = &t;
            break;
        }
    }
    ASSERT_NE(join_res, nullptr);
    EXPECT_EQ(join_res->source, "DualChannel_A2_B2");
    EXPECT_TRUE(join_res->source_ids.empty());
    EXPECT_TRUE(join_res->multi_source_ids.empty());
}

/**
 * @brief Verify that exceeding the maximum configured product state limit aborts with EORTHO003.
 */
TEST(OrthogonalProduct, ProductExplosion_ExceedingLimit_ReportsDiagnosticAndAborts) {
    FsmIr model;
    model.name = "ExplosionModel";
    model.initial_state = "ParallelState";

    model.add_state("ParallelState", "", StateKind::Parallel);

    std::vector<OrthogonalRegion> regions;
    // Create 3 regions with 3 states each: 3 * 3 * 3 = 27 product states
    for (int r = 0; r < 3; ++r) {
        OrthogonalRegion region;
        region.id = "Region" + std::to_string(r);
        region.name = region.id;
        region.initial_state_id = region.id + "_S0";
        for (int s = 0; s < 3; ++s) {
            std::string s_id = region.id + "_S" + std::to_string(s);
            region.state_ids.push_back(s_id);
            model.add_state(s_id, region.id);
        }
        regions.push_back(region);
    }

    auto* par = model.find_state_mut("ParallelState");
    ASSERT_NE(par, nullptr);
    par->orthogonal_regions = regions;

    DiagnosticEngine diag;
    // Set limit to 20, whereas 27 states would be produced
    OrthogonalProductPass pass(/*max_product_states=*/20);
    EXPECT_FALSE(pass.run(model, diag));
    EXPECT_TRUE(diag.has_errors());

    bool found_eortho003 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "EORTHO003") {
            found_eortho003 = true;
            break;
        }
    }
    EXPECT_TRUE(found_eortho003);
}

/**
 * @brief Outgoing transition from a sub-state must be replicated across all product states containing that sub-state.
 * @scenario Sub-state 'X' in Region 1 has an external transition to 'SafeMode' on 'EvFault'.
 * @expected Both 'P_X_A' and 'P_X_B' have transitions to 'SafeMode' on 'EvFault'.
 */
TEST(OrthogonalProduct, ExternalExitFromSubState_ReplicatedAcrossAllMatchingProductStates) {
    FsmIr model;
    model.name = "ExternalExitModel";
    model.add_state("SafeMode");

    auto& par = model.add_state("P", "", StateKind::Parallel);
    OrthogonalRegion r1;
    r1.id = "R1";
    r1.name = "R1";
    r1.initial_state_id = "X";
    r1.state_ids = {"X", "Y"};

    OrthogonalRegion r2;
    r2.id = "R2";
    r2.name = "R2";
    r2.initial_state_id = "A";
    r2.state_ids = {"A", "B"};

    par.orthogonal_regions = {r1, r2};
    model.add_state("X", "R1");
    model.add_state("Y", "R1");
    model.add_state("A", "R2");
    model.add_state("B", "R2");

    TransitionEdge exit_trans;
    exit_trans.source = "X";
    exit_trans.target = "SafeMode";
    exit_trans.event = "EvFault";
    model.add_transition(exit_trans);

    OrthogonalProductPass pass;
    DiagnosticEngine diag;
    ASSERT_TRUE(pass.run(model, diag));

    bool found_p_x_a = false;
    bool found_p_x_b = false;
    for (const auto& t : model.transitions) {
        if (t.event == "EvFault" && t.target == "SafeMode") {
            if (t.source == "P_X_A") {
                found_p_x_a = true;
            } else if (t.source == "P_X_B") {
                found_p_x_b = true;
            } else {
                FAIL() << "Unexpected source for EvFault: " << t.source;
            }
        }
    }
    EXPECT_TRUE(found_p_x_a) << "Missing transition from P_X_A to SafeMode on EvFault";
    EXPECT_TRUE(found_p_x_b) << "Missing transition from P_X_B to SafeMode on EvFault";
}

/**
 * @brief External transition entering a sub-state must activate initial states in all other regions.
 * @scenario External transition 'Idle --EnterY--> Y'. Region 2 has states A and B, where B is initial_state.
 * @expected The transition is remapped to target 'P_Y_B', not 'P_Y_A'.
 */
TEST(OrthogonalProduct, ExternalEntryIntoSubState_ActivatesInitialStatesInOtherRegions) {
    FsmIr model;
    model.name = "ExternalEntryModel";
    model.add_state("Idle");

    auto& par = model.add_state("P", "", StateKind::Parallel);
    OrthogonalRegion r1;
    r1.id = "R1";
    r1.name = "R1";
    r1.initial_state_id = "X";
    r1.state_ids = {"X", "Y"};

    OrthogonalRegion r2;
    r2.id = "R2";
    r2.name = "R2";
    // Crucial: B is initial state even though A is listed first in state_ids!
    r2.initial_state_id = "B";
    r2.state_ids = {"A", "B"};

    par.orthogonal_regions = {r1, r2};
    model.add_state("X", "R1");
    model.add_state("Y", "R1");
    model.add_state("A", "R2");
    model.add_state("B", "R2");

    TransitionEdge enter_trans;
    enter_trans.source = "Idle";
    enter_trans.target = "Y";
    enter_trans.event = "EnterY";
    model.add_transition(enter_trans);

    OrthogonalProductPass pass;
    DiagnosticEngine diag;
    ASSERT_TRUE(pass.run(model, diag));

    bool found = false;
    for (const auto& t : model.transitions) {
        if (t.source == "Idle" && t.event == "EnterY") {
            EXPECT_EQ(t.target, "P_Y_B") << "Target should have activated initial state B of region 2";
            found = true;
        }
    }
    EXPECT_TRUE(found);
}

/**
 * @brief Verify internal self-loops in orthogonal regions remain Internal transitions in product states.
 * @scenario Lower deferred events inside an orthogonal region before OrthogonalProductPass.
 * @expected Generated self-loop in product state retains TransitionEdgeKind::Internal.
 */
TEST(OrthogonalProduct, InternalSelfLoopInRegion_RemainsInternalInProduct) {
    FsmIr model;
    model.name = "DeferredProductModel";

    auto& par = model.add_state("P", "", StateKind::Parallel);
    OrthogonalRegion r1;
    r1.id = "R1";
    r1.name = "R1";
    r1.initial_state_id = "X";
    r1.state_ids = {"X", "Y"};

    OrthogonalRegion r2;
    r2.id = "R2";
    r2.name = "R2";
    r2.initial_state_id = "A";
    r2.state_ids = {"A", "B"};

    par.orthogonal_regions = {r1, r2};
    model.add_state("X", "R1");
    model.add_state("Y", "R1");
    model.add_state("A", "R2");
    model.add_state("B", "R2");

    TransitionEdge internal_loop("X", "X", "EvDefer", std::nullopt, std::nullopt, "", TransitionEdgeKind::Internal);
    model.add_transition(internal_loop);

    OrthogonalProductPass pass;
    DiagnosticEngine diag;
    ASSERT_TRUE(pass.run(model, diag));

    bool found_internal = false;
    for (const auto& t : model.transitions) {
        if (t.source == "P_X_A" && t.target == "P_X_A" && t.event == "EvDefer") {
            EXPECT_EQ(t.kind, TransitionEdgeKind::Internal);
            found_internal = true;
        }
    }
    EXPECT_TRUE(found_internal);
}

/**
 * @brief Verify BoundaryActionFusionPass skips unchanged orthogonal region entry/exit hooks.
 * @scenario Parallel state P with region R1 (A1 -> A2 on EvA) and region R2 (B1 with enter_b1/exit_b1).
 * @expected Transition P_A1_B1 -> P_A2_B1 executes exit_a1 and enter_a2, but NOT exit_b1 or enter_b1.
 */
TEST(OrthogonalProduct, SkipsUnchangedRegionEntryExitActionsOnProductTransition) {
    FsmIr model;
    model.name = "OrthoSkipHooksTest";
    model.initial_state = "P";

    auto& par = model.add_state("P", "", StateKind::Parallel);
    OrthogonalRegion r1;
    r1.id = "R1";
    r1.name = "R1";
    r1.initial_state_id = "A1";
    r1.state_ids = {"A1", "A2"};

    OrthogonalRegion r2;
    r2.id = "R2";
    r2.name = "R2";
    r2.initial_state_id = "B1";
    r2.state_ids = {"B1"};

    par.orthogonal_regions = {r1, r2};

    auto make_store_act = [](const std::string& name) {
        ActionSignature sig(name);
        StoreOp op;
        op.expression = name;
        sig.instructions.emplace_back(op);
        return sig;
    };

    auto& a1 = model.add_state("A1", "R1");
    a1.entry_actions = {make_store_act("enter_a1")};
    a1.exit_actions = {make_store_act("exit_a1")};

    auto& a2 = model.add_state("A2", "R1");
    a2.entry_actions = {make_store_act("enter_a2")};
    a2.exit_actions = {make_store_act("exit_a2")};

    auto& b1 = model.add_state("B1", "R2");
    b1.entry_actions = {make_store_act("enter_b1")};
    b1.exit_actions = {make_store_act("exit_b1")};

    TransitionEdge t("A1", "A2", "EvA", std::nullopt, make_store_act("act_a"));
    model.add_transition(t);

    DiagnosticEngine diag;
    OrthogonalProductPass ortho_pass;
    ASSERT_TRUE(ortho_pass.run(model, diag));
    ASSERT_TRUE(BoundaryActionFusionPass{}.run(model, diag));

    bool found = false;
    for (const auto& tr : model.transitions) {
        if (tr.source == "P_A1_B1" && tr.target == "P_A2_B1" && tr.event == "EvA") {
            found = true;
            ASSERT_TRUE(tr.transition_action.has_value());
            ASSERT_EQ(tr.transition_action->instructions.size(), 3u);
            EXPECT_EQ(std::get<StoreOp>(tr.transition_action->instructions[0].op).expression, "exit_a1");
            EXPECT_EQ(std::get<StoreOp>(tr.transition_action->instructions[1].op).expression, "act_a");
            EXPECT_EQ(std::get<StoreOp>(tr.transition_action->instructions[2].op).expression, "enter_a2");
        }
    }
    EXPECT_TRUE(found);
}

/**
 * @brief Verify simultaneous orthogonal transitions combine actions with valid C++ identifier and single guard without
 * extra parens.
 * @scenario Parallel state P with R1 (A1 -> A2 on EvGo [g1] / act1) and R2 (B1 -> B2 on EvGo / act2).
 * @expected Combined action name is 'act1_and_act2' with 2 ActionCallOps and guard is 'g1' (no wrapping parens).
 */
TEST(OrthogonalProduct, SimultaneousTransitionsSanitizeCombinedActionAndSingleGuard) {
    FsmIr model;
    model.name = "SimulOrthoTest";
    model.initial_state = "P";

    auto& par = model.add_state("P", "", StateKind::Parallel);
    OrthogonalRegion r1{"R1", "R1", "A1", {"A1", "A2"}, 0};
    OrthogonalRegion r2{"R2", "R2", "B1", {"B1", "B2"}, 0};
    par.orthogonal_regions = {r1, r2};

    model.add_state("A1", "R1");
    model.add_state("A2", "R1");
    model.add_state("B1", "R2");
    model.add_state("B2", "R2");

    model.add_transition(TransitionEdge("A1", "A2", "EvGo", "g1", ActionSignature("act1")));
    model.add_transition(TransitionEdge("B1", "B2", "EvGo", std::nullopt, ActionSignature("act2")));

    DiagnosticEngine diag;
    OrthogonalProductPass pass;
    ASSERT_TRUE(pass.run(model, diag));

    bool found = false;
    for (const auto& tr : model.transitions) {
        if (tr.source == "P_A1_B1" && tr.target == "P_A2_B2" && tr.event == "EvGo") {
            found = true;
            ASSERT_TRUE(tr.guard.has_value());
            EXPECT_EQ(*tr.guard, "g1");
            ASSERT_TRUE(tr.transition_action.has_value());
            EXPECT_EQ(tr.transition_action->name, "act1_and_act2");
            ASSERT_EQ(tr.transition_action->instructions.size(), 2u);
        }
    }
    EXPECT_TRUE(found);
}

/**
 * @brief Verify simultaneous orthogonal transitions with assignment actions preserve assignments without synthesizing
 * external service calls.
 * @scenario Expand parallel regions where both transitions execute assignments on the same event.
 * @expected Combined product transition retains both assignments and keeps instructions empty.
 */
TEST(OrthogonalProduct, SimultaneousAssignmentActions_DoNotEmitExternalServiceCalls) {
    FsmIr model;
    model.name = "OrthoAssign";
    auto& par = model.add_state("P");
    par.kind = StateKind::Parallel;
    OrthogonalRegion r1{"R1", "R1", "A1", {"A1", "A2"}, 0};
    OrthogonalRegion r2{"R2", "R2", "B1", {"B1", "B2"}, 0};
    par.orthogonal_regions = {r1, r2};

    model.add_state("A1", "R1");
    model.add_state("A2", "R1");
    model.add_state("B1", "R2");
    model.add_state("B2", "R2");
    model.add_variable(VariableDefinition("hits", DataType{PrimitiveTypeKind::Int32}, "0"));

    ActionSignature a1("inc_1");
    a1.assignments.emplace_back(LValueTarget("hits"), "hits + 1");
    ActionSignature a2("inc_10");
    a2.assignments.emplace_back(LValueTarget("hits"), "hits + 10");

    model.add_transition(TransitionEdge("A1", "A2", "GO", std::nullopt, std::move(a1)));
    model.add_transition(TransitionEdge("B1", "B2", "GO", std::nullopt, std::move(a2)));

    DiagnosticEngine diag;
    OrthogonalProductPass pass;
    ASSERT_TRUE(pass.run(model, diag));

    bool found = false;
    for (const auto& tr : model.transitions) {
        if (tr.source == "P_A1_B1" && tr.target == "P_A2_B2" && tr.event == "GO") {
            found = true;
            ASSERT_TRUE(tr.transition_action.has_value());
            EXPECT_EQ(tr.transition_action->name, "inc_1_and_inc_10");
            EXPECT_EQ(tr.transition_action->assignments.size(), 2u);
            EXPECT_TRUE(tr.transition_action->instructions.empty());
        }
    }
    EXPECT_TRUE(found);
}

/**
 * @brief Regression: `OrthogonalProductPass` propagates `deferred_events` and `traceability_reqs`
 * from member region states to synthesized Cartesian product states.
 * @scenario Expand parallel state `P` with `A1` (`defer Ping`, `REQ_A1`) and `B1` (`REQ_B1`).
 * @expected Product state `P_A1_B1` keeps `Ping` in `deferred_events` and both `REQ_A1`, `REQ_B1` in
 * `traceability_reqs`.
 */
TEST(OrthogonalProduct, MemberDeferredEventsAndTraceabilityReqs_PropagatedToProductStates) {
    FsmIr model;
    model.name = "OrthoMetaProd";
    model.initial_state = "P";

    auto& par = model.add_state("P", "", StateKind::Parallel);
    par.is_composite = true;
    OrthogonalRegion r1{"R1", "R1", "A1", {"A1"}, 0};
    OrthogonalRegion r2{"R2", "R2", "B1", {"B1"}, 0};
    par.orthogonal_regions = {r1, r2};

    auto& a1 = model.add_state("A1", "R1");
    a1.deferred_events.push_back("Ping");
    a1.traceability_reqs.push_back("REQ_A1");
    auto& b1 = model.add_state("B1", "R2");
    b1.traceability_reqs.push_back("REQ_B1");

    DiagnosticEngine diag;
    OrthogonalProductPass pass;
    ASSERT_TRUE(pass.run(model, diag));

    const auto* prod = model.find_state("P_A1_B1");
    ASSERT_NE(prod, nullptr);
    ASSERT_EQ(prod->deferred_events.size(), 1u);
    EXPECT_EQ(prod->deferred_events[0], "Ping");
    ASSERT_EQ(prod->traceability_reqs.size(), 2u);
    EXPECT_EQ(prod->traceability_reqs[0], "REQ_A1");
    EXPECT_EQ(prod->traceability_reqs[1], "REQ_B1");
}

/**
 * @brief Regression (F2.3): Verify OrthogonalProductPass combines condition_action from multiple
 * simultaneously firing orthogonal regions instead of discarding secondary regions' condition actions.
 */
TEST(OrthogonalProduct, SimultaneousRegions_CombinesAllConditionActions) {
    FsmIr model;
    model.name = "OrthoCondAction";
    model.initial_state = "P";

    auto& par = model.add_state("P", "", StateKind::Parallel);
    OrthogonalRegion r1;
    r1.id = "R1";
    r1.name = "R1";
    r1.initial_state_id = "A1";
    r1.state_ids = {"A1", "A2"};
    OrthogonalRegion r2;
    r2.id = "R2";
    r2.name = "R2";
    r2.initial_state_id = "B1";
    r2.state_ids = {"B1", "B2"};
    par.orthogonal_regions = {r1, r2};

    model.add_state("A1", "R1");
    model.add_state("A2", "R1");
    model.add_state("B1", "R2");
    model.add_state("B2", "R2");

    TransitionEdge t1("A1", "A2", "Sync");
    ActionSignature c1("CondAct1");
    c1.assignments.emplace_back(LValueTarget("x"), "1");
    t1.condition_action = c1;
    model.add_transition(t1);

    TransitionEdge t2("B1", "B2", "Sync");
    ActionSignature c2("CondAct2");
    c2.assignments.emplace_back(LValueTarget("y"), "2");
    t2.condition_action = c2;
    model.add_transition(t2);

    DiagnosticEngine diag;
    OrthogonalProductPass pass;
    ASSERT_TRUE(pass.run(model, diag));

    bool found_combined = false;
    for (const auto& t : model.transitions) {
        if (t.source == "P_A1_B1" && t.target == "P_A2_B2" && t.event == "Sync") {
            ASSERT_TRUE(t.condition_action.has_value());
            EXPECT_EQ(t.condition_action->assignments.size(), 2u);
            EXPECT_NE(t.condition_action->name.find("CondAct1"), std::string::npos);
            EXPECT_NE(t.condition_action->name.find("CondAct2"), std::string::npos);
            found_combined = true;
        }
    }
    EXPECT_TRUE(found_combined);
}

/**
 * @brief Regression (BUG-34): Verify OrthogonalProductPass preserves TimeTrigger on intra-region
 * timed transitions instead of overwriting them with SignalTrigger.
 */
TEST(OrthogonalProduct, IntraRegionTimeTrigger_PreservedInProductTransitions) {
    FsmIr model;
    model.name = "OrthoTimed";
    model.initial_state = "P";

    auto& par = model.add_state("P", "", StateKind::Parallel);
    OrthogonalRegion r1{"R1", "R1", "A1", {"A1", "A2"}, 0};
    OrthogonalRegion r2{"R2", "R2", "B1", {"B1", "B2"}, 0};
    par.orthogonal_regions = {r1, r2};

    model.add_state("A1", "R1");
    model.add_state("A2", "R1");
    model.add_state("B1", "R2");
    model.add_state("B2", "R2");

    model.add_transition(TransitionEdge("A1", "A2", "GoA"));
    TransitionEdge timed("B1", "B2", "after_100ms");
    timed.trigger = TimeTrigger(TimeTriggerKind::After, 100, TimeUnit::Milliseconds);
    model.add_transition(timed);

    DiagnosticEngine diag;
    OrthogonalProductPass pass;
    ASSERT_TRUE(pass.run(model, diag));

    bool found_timed = false;
    for (const auto& t : model.transitions) {
        if (t.source == "P_A2_B1" && t.target == "P_A2_B2") {
            ASSERT_TRUE(std::holds_alternative<TimeTrigger>(t.trigger));
            EXPECT_EQ(std::get<TimeTrigger>(t.trigger).duration_in_ms(), 100U);
            found_timed = true;
        }
    }
    EXPECT_TRUE(found_timed);
}

/**
 * @brief Regression (BUG-85): OrthogonalProductPass merges `StateNode::do_activity_action` from active region states
 * into Cartesian product states, and OrthogonalInterferencePass detects write-write races with `do_activity_action`.
 */
TEST(OrthogonalProduct, DoActivityAction_MergedIntoProductStatesAndCheckedForRaces) {
    FsmIr model;
    model.name = "OrthoDoMerge";
    model.initial_state = "P";
    model.add_variable(VariableDefinition("shared_v", DataType::int32(), "0"));

    auto& par = model.add_state("P", "", StateKind::Parallel);
    OrthogonalRegion r1{"R1", "R1", "R1A", {"R1A", "R1B"}, 0};
    OrthogonalRegion r2{"R2", "R2", "R2A", {"R2A"}, 0};
    par.orthogonal_regions = {r1, r2};

    model.add_state("R1A", "R1");
    model.add_state("R1B", "R1");
    auto& r2a = model.add_state("R2A", "R2");
    ActionSignature do_act("R2A_do");
    do_act.assignments.emplace_back("shared_v", "shared_v + 10");
    r2a.do_activity = "R2A_do";
    r2a.do_activity_action = do_act;

    TransitionEdge tr("R1A", "R1B", "EvGo");
    ActionSignature tr_act("IncShared");
    tr_act.assignments.emplace_back("shared_v", "shared_v + 1");
    tr.transition_action = tr_act;
    model.add_transition(tr);

    DiagnosticEngine race_diag;
    OrthogonalInterferencePass race_pass;
    race_pass.run(model, race_diag);
    bool found_race = false;
    for (const auto& d : race_diag.get_diagnostics()) {
        if (d.code == "W_CONCURRENT_DATA_RACE") {
            found_race = true;
            break;
        }
    }
    EXPECT_TRUE(found_race);

    DiagnosticEngine prod_diag;
    OrthogonalProductPass prod_pass;
    ASSERT_TRUE(prod_pass.run(model, prod_diag));

    const StateNode* p_a = model.find_state("P_R1A_R2A");
    const StateNode* p_b = model.find_state("P_R1B_R2A");
    ASSERT_NE(p_a, nullptr);
    ASSERT_NE(p_b, nullptr);
    ASSERT_TRUE(p_a->do_activity_action.has_value());
    ASSERT_TRUE(p_b->do_activity_action.has_value());
    EXPECT_FALSE(p_a->do_activity_action->assignments.empty());
    EXPECT_FALSE(p_b->do_activity_action->assignments.empty());
}

/**
 * @brief Regression (BUG-103 & BUG-104): OrthogonalProductPass records active regional state names in
 * `orthogonal_components` and propagates regional `StateNode::time_invariant` constraints onto product states.
 */
TEST(OrthogonalProductPassTest, ProductStates_RecordOrthogonalComponentsAndPropagateTimeInvariant) {
    FsmIr model;
    model.name = "OrthoCompInv";
    model.initial_state = "Working";

    StateNode working("Working");
    working.kind = StateKind::Parallel;
    working.is_composite = true;
    working.orthogonal_regions.emplace_back("R1", "R1A");
    working.orthogonal_regions.back().state_ids = {"R1A", "R1B"};
    working.orthogonal_regions.emplace_back("R2", "R2A");
    working.orthogonal_regions.back().state_ids = {"R2A", "R2B"};
    model.add_state(std::move(working));

    StateNode r1a("R1A", "", "Working");
    r1a.time_invariant = StateTimeInvariant("stay", TimeInvariantOp::LessEqual, 50U, TimeUnit::Milliseconds);
    model.add_state(std::move(r1a));
    model.add_state(StateNode("R1B", "", "Working"));
    model.add_state(StateNode("R2A", "", "Working"));
    model.add_state(StateNode("R2B", "", "Working"));
    TransitionEdge t1("R1A", "R1B", "Ev1");
    t1.traceability_reqs.push_back("REQ-ORTHO-TR");
    model.add_transition(std::move(t1));
    model.add_transition(TransitionEdge("R2A", "R2B", "Ev2"));

    DiagnosticEngine diag;
    OrthogonalProductPass pass;
    ASSERT_TRUE(pass.run(model, diag));

    const StateNode* p_aa = model.find_state("Working_R1A_R2A");
    const StateNode* p_bb = model.find_state("Working_R1B_R2B");
    ASSERT_NE(p_aa, nullptr);
    ASSERT_NE(p_bb, nullptr);
    ASSERT_TRUE(p_aa->time_invariant.has_value());
    EXPECT_EQ(p_aa->time_invariant->duration_in_ms(), 50U);
    EXPECT_NE(std::find(p_bb->orthogonal_components.begin(), p_bb->orthogonal_components.end(), "R1B"),
              p_bb->orthogonal_components.end());
    EXPECT_NE(std::find(p_bb->orthogonal_components.begin(), p_bb->orthogonal_components.end(), "R2B"),
              p_bb->orthogonal_components.end());
    bool found_req = false;
    for (const auto& tr : model.transitions) {
        if (tr.source == "Working_R1A_R2A" && tr.target == "Working_R1B_R2A") {
            found_req = std::find(tr.traceability_reqs.begin(), tr.traceability_reqs.end(), "REQ-ORTHO-TR") !=
                        tr.traceability_reqs.end();
        }
    }
    EXPECT_TRUE(found_req);
}

}  // namespace
