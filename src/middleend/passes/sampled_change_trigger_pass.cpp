#include "fsm/middleend/passes/sampled_change_trigger_pass.hpp"

#include <string>

namespace fsm::middleend::passes {

using namespace fsm::ir;
using namespace fsm::diagnostic;

bool SampledChangeTriggerPass::run(FsmIr& ir, DiagnosticEngine& diag) {
    bool modified = false;
    std::size_t lowered_count = 0;

    std::vector<TransitionEdge> reset_edges_to_add;
    const std::size_t orig_trans_count = ir.transitions.size();
    for (std::size_t i = 0; i < orig_trans_count; ++i) {
        auto& t = ir.transitions[i];
        if (!std::holds_alternative<ChangeTrigger>(t.trigger)) {
            continue;
        }

        const auto ct = std::get<ChangeTrigger>(t.trigger);
        std::string raw_expr = ct.raw_expression;
        if (raw_expr.empty()) {
            t.trigger = AnonymousTrigger{};
            modified = true;
            continue;
        }

        // 1. Create a unique shadow register variable to track previous predicate state
        std::string shadow_var = "__change_" + t.source + "_" + std::to_string(i) + "_prev";
        if (ir.find_variable(shadow_var) == nullptr) {
            VariableDefinition var_def(shadow_var, DataType::boolean(), "false");
            var_def.description = "Synthesized shadow register tracking previous state of '" + raw_expr + "'";
            ir.variables.push_back(var_def);
        }

        // 2. Add entry action to source state so shadow register captures initial state upon entry
        StateNode* src_node = ir.find_state_by_name(t.source);
        if (!src_node) {
            src_node = ir.find_state_by_id(t.source);
        }
        if (src_node) {
            ActionAssignment entry_assign;
            entry_assign.target = LValueTarget(shadow_var, LValueScope::Register);
            entry_assign.expression = raw_expr;
            StoreOp entry_store;
            entry_store.target = LValueTarget(shadow_var, LValueScope::Register);
            entry_store.op = AssignmentOp::Assign;
            entry_store.expression = raw_expr;
            ActionSignature entry_act("Init_" + shadow_var);
            entry_act.assignments.push_back(entry_assign);
            entry_act.instructions.emplace_back(entry_store, "Initialize sampled change trigger shadow register");
            src_node->entry_actions.push_back(entry_act);
        }

        // 3. Synthesize edge-detection guard: (!prev && curr) for rising edge, (prev && !curr) for falling edge
        std::string edge_guard;
        if (ct.active_on_true) {
            edge_guard = "(!" + shadow_var + " && (" + raw_expr + "))";
        } else {
            edge_guard = "(" + shadow_var + " && !(" + raw_expr + "))";
        }

        std::string full_guard_expr = edge_guard;
        if (t.guard.has_value() && !t.guard->empty() && *t.guard != "true") {
            const std::string resolved_orig = ir.resolve_guard_expression(*t.guard);
            if (!resolved_orig.empty() && resolved_orig != "true") {
                full_guard_expr = "(" + edge_guard + " && (" + resolved_orig + "))";
            }
        }
        const std::string guard_name = shadow_var + "_edge";
        ir.add_guard(guard_name, "Sampled edge-detector guard for change trigger", full_guard_expr, full_guard_expr);
        t.set_guard(guard_name);

        // 4. Synthesize or update action to record the change
        std::string act_name = "Update_" + shadow_var;
        ActionAssignment assign;
        assign.target = LValueTarget(shadow_var, LValueScope::Register);
        assign.expression = raw_expr;
        StoreOp update_store;
        update_store.target = LValueTarget(shadow_var, LValueScope::Register);
        update_store.op = AssignmentOp::Assign;
        update_store.expression = raw_expr;

        ActionSignature new_act(act_name);
        new_act.assignments.push_back(assign);
        new_act.instructions.emplace_back(update_store, "Update sampled change trigger shadow register");

        if (t.transition_action.has_value() && !t.transition_action->name.empty()) {
            t.transition_action->assignments.push_back(assign);
            t.transition_action->instructions.emplace_back(update_store,
                                                           "Update sampled change trigger shadow register");
        } else {
            t.transition_action = new_act;
            ir.actions.push_back(ActionModel(act_name, "Update shadow register for change trigger"));
        }

        // 5. Lower trigger to anonymous sampled transition
        t.trigger = AnonymousTrigger{};
        t.event = "";
        if (t.priority == 0) {
            t.priority = 1;
        }

        // 6. Synthesize internal shadow-reset transition so predicates that start true (or return false while
        //    remaining in source) reset `prev` and allow subsequent rising/falling edges to fire cleanly.
        const std::string reset_guard_name = shadow_var + "_reset";
        const std::string reset_guard_expr = ct.active_on_true ? ("(" + shadow_var + " && !(" + raw_expr + "))")
                                                               : ("(!" + shadow_var + " && (" + raw_expr + "))");
        ir.add_guard(reset_guard_name, "Sampled shadow-register reset guard for change trigger", reset_guard_expr,
                     reset_guard_expr);

        const std::string reset_val = ct.active_on_true ? "false" : "true";
        const std::string reset_act_name = "Reset_" + shadow_var;
        ActionSignature reset_act(reset_act_name);
        reset_act.assignments.emplace_back(LValueTarget(shadow_var, LValueScope::Register), reset_val);
        StoreOp reset_store;
        reset_store.target = LValueTarget(shadow_var, LValueScope::Register);
        reset_store.op = AssignmentOp::Assign;
        reset_store.expression = reset_val;
        reset_act.instructions.emplace_back(reset_store, "Reset sampled change trigger shadow register");
        ir.actions.push_back(ActionModel(reset_act_name, "Reset shadow register for change trigger"));

        TransitionEdge reset_edge(t.source, t.source, "", reset_guard_name, std::move(reset_act),
                                  "Reset sampled shadow register on opposite edge", TransitionEdgeKind::Internal,
                                  t.priority + 1);
        reset_edge.trigger = AnonymousTrigger{};
        reset_edges_to_add.push_back(std::move(reset_edge));

        lowered_count++;
        modified = true;
    }

    for (auto& re : reset_edges_to_add) {
        ir.transitions.push_back(std::move(re));
    }

    if (lowered_count > 0) {
        diag.report(Diagnostic::info(
            "I_SAMPLED_CHANGE_TRIGGER",
            "Lowered " + std::to_string(lowered_count) + " change trigger(s) into sampled edge-detector transitions."));
    }

    return modified;
}

}  // namespace fsm::middleend::passes
