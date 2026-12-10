/**
 * @file common_action_factoring_pass.cpp
 * @brief Implementation of CommonActionFactoringPass.
 */

#include "fsm/middleend/passes/common_action_factoring_pass.hpp"

#include <algorithm>
#include <string>
#include <unordered_set>
#include <vector>

namespace fsm::middleend::passes {

using namespace ir;

bool CommonActionFactoringPass::run(FsmIr& ir, DiagnosticEngine& /*diag*/) {
    bool modified = false;

    auto collect_ancestors = [&](const StateNode& st) {
        std::vector<const StateNode*> ancs;
        std::unordered_set<std::string> visited;
        std::string cur = st.parent_state;
        while (!cur.empty() && visited.insert(cur).second) {
            const auto* p = ir.find_state(cur);
            if (p == nullptr) {
                break;
            }
            ancs.push_back(p);
            cur = p->parent_state;
        }
        return ancs;
    };

    auto is_descendant_of = [&](const std::string& st_name, const std::string& anc_name) -> bool {
        if (st_name == anc_name) {
            return true;
        }
        std::unordered_set<std::string> visited;
        std::string cur = st_name;
        while (!cur.empty() && visited.insert(cur).second) {
            const auto* s = ir.find_state(cur);
            if (s == nullptr) {
                break;
            }
            if (s->parent_state == anc_name) {
                return true;
            }
            cur = s->parent_state;
        }
        return false;
    };

    auto matches_state = [](const std::string& edge_ref_name, const std::string& edge_ref_id, const StateNode& st) {
        if (!edge_ref_name.empty() && (edge_ref_name == st.name || edge_ref_name == st.id)) {
            return true;
        }
        if (!edge_ref_id.empty() && (edge_ref_id == st.id || edge_ref_id == st.name)) {
            return true;
        }
        return false;
    };

    auto is_pseudostate = [&](const StateNode& st) {
        if (ir.is_choice_node(st.name) || ir.is_choice_node(st.id)) {
            return true;
        }
        switch (st.kind) {
            case StateKind::Initial:
            case StateKind::Choice:
            case StateKind::Junction:
            case StateKind::Fork:
            case StateKind::Join:
            case StateKind::ShallowHistory:
            case StateKind::DeepHistory:
            case StateKind::EntryPoint:
            case StateKind::ExitPoint:
            case StateKind::Terminate:
                return true;
            case StateKind::Atomic:
            case StateKind::Composite:
            case StateKind::Parallel:
            case StateKind::Final:
                return false;
        }
        return false;
    };

    // 1. Convergent Transition Factoring:
    // When multiple transitions enter the same target state and all share the identical
    // transition action, factor the action into the target state's entry actions.
    for (auto& state : ir.states) {
        if (is_pseudostate(state)) {
            continue;
        }
        // Semantics safeguard: Do not factor into initial state entry actions to prevent
        // spurious execution during power-on initialization or default composite entry without transition firing.
        bool is_initial =
            (!ir.initial_state.empty() && (state.name == ir.initial_state || state.id == ir.initial_state)) ||
            (!ir.initial_state_id.empty() && (state.name == ir.initial_state_id || state.id == ir.initial_state_id));

        bool is_composite_initial = false;
        for (const auto& other_st : ir.states) {
            if (!other_st.initial_sub_state.empty() &&
                (other_st.initial_sub_state == state.name || other_st.initial_sub_state == state.id)) {
                is_composite_initial = true;
                break;
            }
        }

        if (is_initial || is_composite_initial) {
            continue;
        }

        // Do not hoist into state.entry_actions if any ancestor has History (re-entry via [H]/[H*]
        // would spuriously run the hoisted transition action).
        const auto target_ancestors = collect_ancestors(state);
        bool ancestor_has_history = false;
        for (const auto* anc : target_ancestors) {
            if (anc->has_history || anc->has_deep_history) {
                ancestor_has_history = true;
                break;
            }
        }
        if (ancestor_has_history) {
            continue;
        }

        std::vector<std::size_t> incoming_indices;
        for (std::size_t i = 0; i < ir.transitions.size(); ++i) {
            const auto& t = ir.transitions[i];
            if (t.kind == ir::TransitionEdgeKind::Internal || t.kind == ir::TransitionEdgeKind::Local) {
                continue;
            }
            if (matches_state(t.target, t.target_id, state)) {
                incoming_indices.push_back(i);
            }
        }

        if (incoming_indices.size() >= 2) {
            // Preserve UML 2.5 execution order: if any incoming transition enters an ancestor with
            // entry_actions, transition_action must run BEFORE ancestor entry_actions (not after).
            bool crosses_ancestor_entry = false;
            for (std::size_t idx : incoming_indices) {
                const auto& t = ir.transitions[idx];
                const std::string& src_name = !t.source.empty() ? t.source : t.source_id;
                for (const auto* anc : target_ancestors) {
                    if (!anc->entry_actions.empty() && !is_descendant_of(src_name, anc->name)) {
                        crosses_ancestor_entry = true;
                        break;
                    }
                }
                if (crosses_ancestor_entry) {
                    break;
                }
            }
            if (crosses_ancestor_entry) {
                continue;
            }
            bool all_have_action = true;
            for (std::size_t idx : incoming_indices) {
                const auto& t = ir.transitions[idx];
                if (!t.transition_action.has_value() || t.transition_action->empty() ||
                    t.transition_action->name.rfind("fused_", 0) == 0) {
                    all_have_action = false;
                    break;
                }
            }

            if (all_have_action) {
                const auto& first_act = *ir.transitions[incoming_indices.front()].transition_action;
                bool all_identical = true;
                for (std::size_t i = 1; i < incoming_indices.size(); ++i) {
                    if (!(*ir.transitions[incoming_indices[i]].transition_action == first_act)) {
                        all_identical = false;
                        break;
                    }
                }

                if (all_identical) {
                    // Prepend factored action into target state entry actions
                    state.entry_actions.insert(state.entry_actions.begin(), first_act);
                    for (std::size_t idx : incoming_indices) {
                        ir.transitions[idx].transition_action = std::nullopt;
                    }
                    modified = true;
                }
            }
        }
    }

    // 2. Divergent Transition Factoring:
    // When all outgoing transitions from a source state share the identical transition action,
    // factor the action into the source state's exit actions.
    for (auto& state : ir.states) {
        if (is_pseudostate(state)) {
            continue;
        }
        // Do not sink outgoing transition actions into state.exit_actions if any ancestor composite
        // state has an outgoing non-internal transition (firing that ancestor transition exits
        // `state` and would spuriously execute `state`'s sunk transition action).
        const auto source_ancestors = collect_ancestors(state);
        bool ancestor_has_outgoing = false;
        for (const auto* anc : source_ancestors) {
            for (const auto& t : ir.transitions) {
                if (t.kind != ir::TransitionEdgeKind::Internal && matches_state(t.source, t.source_id, *anc)) {
                    ancestor_has_outgoing = true;
                    break;
                }
            }
            if (ancestor_has_outgoing) {
                break;
            }
        }
        if (ancestor_has_outgoing) {
            continue;
        }

        std::vector<std::size_t> outgoing_indices;
        for (std::size_t i = 0; i < ir.transitions.size(); ++i) {
            const auto& t = ir.transitions[i];
            if (t.kind == ir::TransitionEdgeKind::Internal || t.kind == ir::TransitionEdgeKind::Local) {
                continue;
            }
            if (matches_state(t.source, t.source_id, state)) {
                outgoing_indices.push_back(i);
            }
        }

        if (outgoing_indices.size() >= 2) {
            // Preserve UML 2.5 execution order: if any outgoing transition exits an ancestor with
            // exit_actions, transition_action must run AFTER ancestor exit_actions (not before).
            bool crosses_ancestor_exit = false;
            for (std::size_t idx : outgoing_indices) {
                const auto& t = ir.transitions[idx];
                const std::string& tgt_name = !t.target.empty() ? t.target : t.target_id;
                for (const auto* anc : source_ancestors) {
                    if (!anc->exit_actions.empty() && !is_descendant_of(tgt_name, anc->name)) {
                        crosses_ancestor_exit = true;
                        break;
                    }
                }
                if (crosses_ancestor_exit) {
                    break;
                }
            }
            if (crosses_ancestor_exit) {
                continue;
            }
            bool all_have_action = true;
            for (std::size_t idx : outgoing_indices) {
                const auto& t = ir.transitions[idx];
                if (!t.transition_action.has_value() || t.transition_action->empty() ||
                    t.transition_action->name.rfind("fused_", 0) == 0) {
                    all_have_action = false;
                    break;
                }
            }

            if (all_have_action) {
                const auto& first_act = *ir.transitions[outgoing_indices.front()].transition_action;
                bool all_identical = true;
                for (std::size_t i = 1; i < outgoing_indices.size(); ++i) {
                    if (!(*ir.transitions[outgoing_indices[i]].transition_action == first_act)) {
                        all_identical = false;
                        break;
                    }
                }

                if (all_identical) {
                    // Append factored action into source state exit actions
                    state.exit_actions.push_back(first_act);
                    for (std::size_t idx : outgoing_indices) {
                        ir.transitions[idx].transition_action = std::nullopt;
                    }
                    modified = true;
                }
            }
        }
    }
    (void)modified;
    return true;
}

}  // namespace fsm::middleend::passes
