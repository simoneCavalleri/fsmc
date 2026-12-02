/**
 * @file test_guard_satisfiability.cpp
 * @brief Unit tests for GuardSatisfiabilityPass interval analysis, dead guards, and mutual exclusivity.
 */

#include <gtest/gtest.h>

#include "fsm/diagnostic/diagnostic_engine.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/middleend/analysis/efsm_interval_analysis.hpp"
#include "fsm/middleend/analysis/guard_satisfiability_pass.hpp"

using namespace fsm::diagnostic;
using namespace fsm::middleend;
using namespace fsm::middleend::analysis;
using namespace fsm::ir;

namespace {

/**
 * @brief Verify that provably disjoint numeric guard intervals emit no ambiguity warnings.
 * @scenario Two transitions from 'Idle' on 'Tick' with disjoint guards 'x > 50' and 'x <= 30'.
 * @expected Pass validates mutual exclusivity and produces zero warnings.
 */
TEST(GuardSatisfiability, DisjointNumericGuardIntervals_EmitsNoWarnings) {
    FsmIr ir;
    ir.states.push_back(StateNode{"Idle"});
    ir.states.push_back(StateNode{"Active"});
    ir.states.push_back(StateNode{"Off"});

    TransitionEdge t1;
    t1.source = "Idle";
    t1.target = "Active";
    t1.event = "Tick";
    t1.guard = "x > 50";
    t1.priority = 1;

    TransitionEdge t2;
    t2.source = "Idle";
    t2.target = "Off";
    t2.event = "Tick";
    t2.guard = "x <= 30";
    t2.priority = 1;

    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_FALSE(diag.has_warnings());
}

/**
 * @brief Verify that overlapping guard intervals on the same event and priority emit warning W0301.
 * @scenario Two transitions from 'Idle' on 'Tick' with overlapping guards 'x > 10' and 'x > 20' sharing priority 1.
 * @expected Pass detects potential non-deterministic race and emits diagnostic warning W0301.
 */
TEST(GuardSatisfiability, OverlappingGuardsIdenticalPriority_EmitsAmbiguityWarning) {
    FsmIr ir;
    ir.states.push_back(StateNode{"Idle"});
    ir.states.push_back(StateNode{"Active"});
    ir.states.push_back(StateNode{"Pending"});

    TransitionEdge t1;
    t1.source = "Idle";
    t1.target = "Active";
    t1.event = "Tick";
    t1.guard = "x > 10";
    t1.priority = 1;

    TransitionEdge t2;
    t2.source = "Idle";
    t2.target = "Pending";
    t2.event = "Tick";
    t2.guard = "x > 20";
    t2.priority = 1;

    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_warnings());

    bool found_w0301 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "W0301") {
            found_w0301 = true;
            break;
        }
    }
    EXPECT_TRUE(found_w0301);
}

/**
 * @brief Verify that contradictory guard conditions emit dead guard warning W0302.
 * @scenario Transition configured with guard 'x > 100 && x < 50' whose interval intersection is empty.
 * @expected Pass identifies unsatisfiable guard and emits dead guard warning W0302.
 */
TEST(GuardSatisfiability, ContradictoryIntervalGuards_EmitsDeadGuardWarning) {
    FsmIr ir;
    ir.states.push_back(StateNode{"Idle"});
    ir.states.push_back(StateNode{"Active"});

    TransitionEdge t1;
    t1.source = "Idle";
    t1.target = "Active";
    t1.event = "Tick";
    t1.guard = "x > 100 && x < 50";
    t1.priority = 1;

    ir.transitions.push_back(t1);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_TRUE(diag.has_warnings());

    bool found_w0302 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "W0302") {
            found_w0302 = true;
            break;
        }
    }
    EXPECT_TRUE(found_w0302);
}

/**
 * @brief Verify that overlapping guards with differentiated transition priorities do not emit ambiguity warnings.
 * @scenario Overlapping guards 'x > 10' and 'x > 20' differentiated by priorities 1 and 2.
 * @expected Pass confirms deterministic evaluation order and produces zero warnings.
 */
TEST(GuardSatisfiability, OverlappingGuardsDifferentiatedPriority_AvoidsAmbiguityWarning) {
    FsmIr ir;
    ir.states.push_back(StateNode{"Idle"});
    ir.states.push_back(StateNode{"Active"});
    ir.states.push_back(StateNode{"Pending"});

    TransitionEdge t1;
    t1.source = "Idle";
    t1.target = "Active";
    t1.event = "Tick";
    t1.guard = "x > 10";
    t1.priority = 1;

    TransitionEdge t2;
    t2.source = "Idle";
    t2.target = "Pending";
    t2.event = "Tick";
    t2.guard = "x > 20";
    t2.priority = 2;  // Distinct priority ensures deterministic resolution

    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_FALSE(diag.has_warnings());
}

/**
 * @brief Verify that complementary boolean guards are recognized as mutually exclusive.
 * @scenario Two transitions on event 'Toggle' with boolean guards 'enabled == true' and 'enabled == false'.
 * @expected Pass recognizes complementary partitioning and produces zero ambiguity warnings.
 */
TEST(GuardSatisfiability, ComplementaryBooleanGuards_RecognizedAsMutuallyExclusive) {
    FsmIr ir;
    ir.states.push_back(StateNode{"Idle"});
    ir.states.push_back(StateNode{"Active"});
    ir.states.push_back(StateNode{"Off"});

    TransitionEdge t1;
    t1.source = "Idle";
    t1.target = "Active";
    t1.event = "Toggle";
    t1.guard = "enabled == true";
    t1.priority = 1;

    TransitionEdge t2;
    t2.source = "Idle";
    t2.target = "Off";
    t2.event = "Toggle";
    t2.guard = "enabled == false";
    t2.priority = 1;

    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_FALSE(diag.has_warnings());
}

/**
 * @brief Verify zero-allocation parse_guard_domain with qualifiers and numeric formats.
 * @scenario Parse guard domain expressions with port/register qualifiers ('in.temp >= 75.5', 'reg.count < 100').
 * @expected Interval boundaries are parsed accurately without throwing exceptions.
 */
TEST(GuardSatisfiability, QualifiedVariableDomainParsing_ExtractsExactIntervalBoundaries) {
    auto ival1 = EFSMIntervalAnalyzer::parse_guard_domain("in.temp >= 75.5", "temp");
    ASSERT_TRUE(ival1.has_value());
    EXPECT_DOUBLE_EQ(ival1->lo, 75.5);

    auto ival2 = EFSMIntervalAnalyzer::parse_guard_domain("reg.count < 100", "count");
    ASSERT_TRUE(ival2.has_value());
    EXPECT_LT(ival2->hi, 100.0);

    auto ival3 = EFSMIntervalAnalyzer::parse_guard_domain("state_val == 42", "state_val");
    ASSERT_TRUE(ival3.has_value());
    EXPECT_DOUBLE_EQ(ival3->lo, 42.0);
    EXPECT_DOUBLE_EQ(ival3->hi, 42.0);
}

/**
 * @brief Verify that distinct triggers (e.g. SignalTrigger vs TimeTrigger) with empty event string do not conflict.
 */
TEST(GuardSatisfiability, DistinctTriggersWithEmptyEventString_DoNotConflict) {
    FsmIr ir;
    ir.states.push_back(StateNode{"Idle"});
    ir.states.push_back(StateNode{"A"});
    ir.states.push_back(StateNode{"B"});

    // Transition 1 on SignalTrigger "SigA", empty event string
    TransitionEdge t1;
    t1.source = "Idle";
    t1.target = "A";
    t1.event = "";
    t1.trigger = SignalTrigger{"SigA", ""};
    t1.guard = "x > 10";
    t1.priority = 1;

    // Transition 2 on SignalTrigger "SigB", empty event string
    TransitionEdge t2;
    t2.source = "Idle";
    t2.target = "B";
    t2.event = "";
    t2.trigger = SignalTrigger{"SigB", ""};
    t2.guard = "x > 10";
    t2.priority = 1;

    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    // Since triggers are different, no W0301 warning should be emitted
    EXPECT_FALSE(diag.has_warnings());
}

/**
 * @brief Regression: `GuardSatisfiabilityPass` resolves symbolic guard names against `FsmIr::guards`
 * so unsatisfiable (`W0302`) and overlapping (`W0301`) symbolic guards are detected.
 */
TEST(GuardSatisfiability, SymbolicGuardMetadata_DetectsUnsatisfiableAndOverlappingGuards) {
    FsmIr ir;
    ir.states.push_back(StateNode{"Idle"});
    ir.states.push_back(StateNode{"A"});
    ir.states.push_back(StateNode{"B"});

    ir.add_guard("g_dead", "", std::optional<std::string>{"x > 10 && x < 5"},
                 std::optional<std::string>{"x > 10 && x < 5"});
    ir.add_guard("g_over1", "", std::optional<std::string>{"y >= 0"}, std::optional<std::string>{"y >= 0"});
    ir.add_guard("g_over2", "", std::optional<std::string>{"y <= 10"}, std::optional<std::string>{"y <= 10"});

    TransitionEdge t1("Idle", "A", "Go1", "g_dead");
    TransitionEdge t2("Idle", "A", "Go2", "g_over1");
    t2.priority = 1;
    TransitionEdge t3("Idle", "B", "Go2", "g_over2");
    t3.priority = 1;

    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);
    ir.transitions.push_back(t3);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));

    bool has_w0302 = false;
    bool has_w0301 = false;
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == "W0302")
            has_w0302 = true;
        if (d.code == "W0301")
            has_w0301 = true;
    }
    EXPECT_TRUE(has_w0302);
    EXPECT_TRUE(has_w0301);
}

/**
 * @brief Regression (F2.1): Verify `!=` mutual exclusivity (`x == 5` vs `x != 5`), `!=` contradiction
 * (`x == 5 && x != 5`), and disjunction (`||`) handling without false positives.
 */
TEST(GuardSatisfiability, InequalityAndDisjunction_SoundExclusivityAndSatisfiability) {
    FsmIr ir;
    ir.states.push_back(StateNode{"Idle"});
    ir.states.push_back(StateNode{"A"});
    ir.states.push_back(StateNode{"B"});
    ir.states.push_back(StateNode{"C"});

    // 1. Mutually exclusive: x == 5 vs x != 5 -> must NOT emit W0301
    TransitionEdge t1("Idle", "A", "EvEq", "x == 5");
    t1.priority = 1;
    TransitionEdge t2("Idle", "B", "EvEq", "x != 5");
    t2.priority = 1;
    ir.transitions.push_back(t1);
    ir.transitions.push_back(t2);

    // 2. Satisfiable disjunction: x < 5 || x > 10 -> must NOT emit W0302
    TransitionEdge t3("Idle", "C", "EvOr", "x < 5 || x > 10");
    ir.transitions.push_back(t3);

    // 3. Nested disjunction inside conjunction: x < 5 && (x > 10 || y == 1) -> must NOT emit W0302
    TransitionEdge t4("Idle", "C", "EvNestedOr", "x < 5 && (x > 10 || y == 1)");
    ir.transitions.push_back(t4);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_FALSE(diag.has_warnings());

    // 4. Contradictory equality/inequality: x == 5 && x != 5 -> MUST emit W0302
    FsmIr ir_contra;
    ir_contra.states.push_back(StateNode{"Idle"});
    ir_contra.states.push_back(StateNode{"Dead"});
    ir_contra.transitions.emplace_back("Idle", "Dead", "EvContra", "x == 5 && x != 5");

    DiagnosticEngine diag_contra;
    EXPECT_TRUE(pass.run(ir_contra, diag_contra));
    bool found_w0302 = false;
    for (const auto& d : diag_contra.get_diagnostics()) {
        if (d.code == "W0302") {
            found_w0302 = true;
        }
    }
    EXPECT_TRUE(found_w0302);
}

/**
 * @brief Regression (BUG-137): GuardSatisfiabilityPass resolves compound symbolic guard ASTs
 * (`x_gt_5 && x_lt_6` on integers -> `W0302`), uses discrete integer bounds (`x < 10` vs `x > 9`
 * without false `W0301`), and evaluates bare boolean clauses (`ready && x > 0` vs `!ready && x > 0`).
 */
TEST(GuardSatisfiability, CompoundSymbolicGuardsDiscreteIntsAndBareBools) {
    FsmIr ir;
    ir.add_port(PortDefinition("x", DataType::int32(), PortDirection::In));
    ir.add_port(PortDefinition("ready", DataType::boolean(), PortDirection::In));
    ir.add_state("Idle");
    ir.add_state("Low");
    ir.add_state("High");
    ir.add_state("ReadyB");
    ir.add_state("NotReadyB");

    ir.add_guard("x_lt_10", "", "x < 10", "x < 10");
    ir.add_guard("x_gt_9", "", "x > 9", "x > 9");
    ir.add_guard("x_gt_0", "", "x > 0", "x > 0");
    ir.add_guard("ready", "", "ready", "ready");

    ir.transitions.emplace_back("Idle", "Low", "EvStep", "x_lt_10");
    ir.transitions.emplace_back("Idle", "High", "EvStep", "x_gt_9");

    TransitionEdge tb1("Idle", "ReadyB", "EvBool");
    tb1.set_guard_ast(GuardAstNode(GuardOp::And, {GuardAstNode("ready"), GuardAstNode("x_gt_0")}));
    ir.transitions.push_back(tb1);

    TransitionEdge tb2("Idle", "NotReadyB", "EvBool");
    tb2.set_guard_ast(
        GuardAstNode(GuardOp::And, {GuardAstNode(GuardOp::Not, {GuardAstNode("ready")}), GuardAstNode("x_gt_0")}));
    ir.transitions.push_back(tb2);

    DiagnosticEngine diag;
    GuardSatisfiabilityPass pass;
    EXPECT_TRUE(pass.run(ir, diag));
    EXPECT_FALSE(diag.has_warnings()) << diag.render_to_string();

    // Dead discrete integer compound symbolic guard: x > 5 && x < 6 -> MUST emit W0302
    FsmIr ir_dead;
    ir_dead.add_port(PortDefinition("x", DataType::int32(), PortDirection::In));
    ir_dead.add_state("Idle");
    ir_dead.add_state("Dead");
    ir_dead.add_guard("x_gt_5", "", "x > 5", "x > 5");
    ir_dead.add_guard("x_lt_6", "", "x < 6", "x < 6");
    TransitionEdge td("Idle", "Dead", "EvDead");
    td.set_guard_ast(GuardAstNode(GuardOp::And, {GuardAstNode("x_gt_5"), GuardAstNode("x_lt_6")}));
    ir_dead.transitions.push_back(td);

    DiagnosticEngine diag_dead;
    EXPECT_TRUE(pass.run(ir_dead, diag_dead));
    bool has_w0302 = false;
    for (const auto& d : diag_dead.get_diagnostics()) {
        if (d.code == "W0302") {
            has_w0302 = true;
        }
    }
    EXPECT_TRUE(has_w0302);
}

}  // namespace
