/**
 * @file transition_fusion_pass.cpp
 * @brief Implementation of TransitionFusionPass.
 */

#include "fsm/middleend/passes/transition_fusion_pass.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_set>
#include <vector>

namespace fsm::middleend::passes {

namespace {

void collect_identifiers_from_text(std::string_view text, std::unordered_set<std::string>& out) {
    std::string current;
    for (char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_') {
            current.push_back(c);
        } else {
            if (!current.empty() && std::isdigit(static_cast<unsigned char>(current[0])) == 0) {
                out.insert(current);
            }
            current.clear();
        }
    }
    if (!current.empty() && std::isdigit(static_cast<unsigned char>(current[0])) == 0) {
        out.insert(current);
    }
}

void collect_property_atoms(const ir::PropertyAstNode& node, std::unordered_set<std::string>& out) {
    if (node.op == ir::TemporalOp::Atom && !node.atom.empty()) {
        out.insert(node.atom);
        collect_identifiers_from_text(node.atom, out);
    }
    for (const auto& child : node.children) {
        collect_property_atoms(child, out);
    }
}

bool is_immediate_trigger(const ir::TriggerVariant& trigger) {
    if (std::holds_alternative<ir::AnonymousTrigger>(trigger)) {
        return true;
    }
    if (std::holds_alternative<ir::SignalTrigger>(trigger)) {
        return std::get<ir::SignalTrigger>(trigger).signal_name.empty();
    }
    return false;
}

std::optional<ir::GuardAstNode> compose_guard_asts(const std::optional<ir::GuardAstNode>& g1,
                                                   const std::optional<ir::GuardAstNode>& g2) {
    if (g1 && g2) {
        return ir::GuardAstNode(ir::GuardOp::And, {*g1, *g2});
    }
    if (g1)
        return g1;
    if (g2)
        return g2;
    return std::nullopt;
}

std::optional<std::string> compose_guard_strings(const std::optional<std::string>& g1,
                                                 const std::optional<std::string>& g2) {
    if (g1 && g2) {
        return "(" + *g1 + ") && (" + *g2 + ")";
    }
    if (g1)
        return g1;
    if (g2)
        return g2;
    return std::nullopt;
}

ir::ActionSignature compose_actions(const std::optional<ir::ActionSignature>& a1,
                                    const std::optional<ir::ActionSignature>& a2) {
    ir::ActionSignature res;
    if (a1) {
        res.instructions.insert(res.instructions.end(), a1->instructions.begin(), a1->instructions.end());
        res.assignments.insert(res.assignments.end(), a1->assignments.begin(), a1->assignments.end());
        res.accepts_event = res.accepts_event || a1->accepts_event;
        if (!a1->name.empty()) {
            res.name = a1->name;
        }
        if (!a1->invocation.empty()) {
            res.invocation = a1->invocation;
        }
    }
    if (a2) {
        res.instructions.insert(res.instructions.end(), a2->instructions.begin(), a2->instructions.end());
        res.assignments.insert(res.assignments.end(), a2->assignments.begin(), a2->assignments.end());
        res.accepts_event = res.accepts_event || a2->accepts_event;
        if (!a2->name.empty()) {
            if (res.name.empty()) {
                res.name = a2->name;
            } else {
                res.name += "_" + a2->name;
            }
        }
        if (!a2->invocation.empty()) {
            if (res.invocation.empty()) {
                res.invocation = a2->invocation;
            } else if (a2->invocation != a2->name) {
                res.invocation += "; " + a2->invocation;
            }
        }
    }
    return res;
}

ir::ActionSignature flatten_actions(const std::vector<ir::ActionSignature>& acts) {
    ir::ActionSignature res;
    for (const auto& a : acts) {
        res = compose_actions(res, a);
    }
    return res;
}

}  // namespace

bool TransitionFusionPass::run(FsmIr& ir, DiagnosticEngine& diag) {
    bool overall_fused = false;
    bool iterate = true;

    std::unordered_set<std::string> property_atoms;
    for (const auto& prop : ir.properties) {
        collect_identifiers_from_text(prop.raw_formula, property_atoms);
        if (prop.ast.has_value()) {
            collect_property_atoms(*prop.ast, property_atoms);
        }
    }

    while (iterate) {
        iterate = false;

        for (auto state_it = ir.states.begin(); state_it != ir.states.end(); ++state_it) {
            const auto& state = *state_it;

            // Cannot fuse initial state, composite initial sub-state, terminate state, state with children,
            // states referenced by formal verification properties, or states with do_activity/deferred_events
            bool is_initial =
                (!ir.initial_state.empty() && (state.name == ir.initial_state || state.id == ir.initial_state)) ||
                (!ir.initial_state_id.empty() &&
                 (state.name == ir.initial_state_id || state.id == ir.initial_state_id));

            bool is_composite_initial = false;
            for (const auto& other_st : ir.states) {
                if (!other_st.initial_sub_state.empty() &&
                    (other_st.initial_sub_state == state.name || other_st.initial_sub_state == state.id)) {
                    is_composite_initial = true;
                    break;
                }
            }

            bool is_referenced_in_property =
                (property_atoms.count(state.name) > 0) || (property_atoms.count(state.id) > 0);

            if (is_initial || is_composite_initial || is_referenced_in_property || !state.children_ids.empty() ||
                state.is_composite || state.has_history || state.has_deep_history ||
                state.kind != ir::StateKind::Atomic || !state.traceability_reqs.empty() || !state.invariants.empty() ||
                (state.time_invariant.has_value() && !state.time_invariant->empty()) ||
                (state.do_activity.has_value() && !state.do_activity->empty()) || !state.deferred_events.empty()) {
                continue;
            }

            // Find all incoming and outgoing transitions
            std::vector<std::size_t> incoming_indices;
            std::vector<std::size_t> outgoing_indices;

            for (std::size_t i = 0; i < ir.transitions.size(); ++i) {
                const auto& edge = ir.transitions[i];
                if (edge.target_id == state.id || edge.target == state.name || edge.target_id == state.name) {
                    incoming_indices.push_back(i);
                }
                if (edge.source_id == state.id || edge.source == state.name || edge.source_id == state.name) {
                    outgoing_indices.push_back(i);
                }
            }

            // Candidate state must have at least 1 incoming transition and exactly 1 outgoing transition
            // where the outgoing transition is immediate (NoTrigger)
            if (incoming_indices.empty() || outgoing_indices.size() != 1) {
                continue;
            }

            const auto& out_edge = ir.transitions[outgoing_indices[0]];
            if (!is_immediate_trigger(out_edge.trigger)) {
                continue;
            }

            // Avoid self-loops on candidate state
            if (out_edge.target_id == state.id || out_edge.target == state.name || out_edge.target_id == state.name) {
                continue;
            }

            // Do not fuse a guarded completion transition (Mid --[g2]--> B): when !g2 holds, the machine must
            // enter and remain in Mid rather than staying stuck in A.
            bool out_is_guarded =
                (out_edge.guard.has_value() && !out_edge.guard->empty() && *out_edge.guard != "true") ||
                (out_edge.guard_ast.has_value() && out_edge.guard_ast->to_string() != "true");
            if (out_is_guarded) {
                continue;
            }

            // Do not fuse across composite hierarchy boundaries whose entered/exited ancestors carry
            // lifecycle actions, invariants, do_activity, or history semantics.
            auto crosses_stateful_boundary = [&](const std::string& other_name, const std::string& other_id) -> bool {
                const auto* other_st = !other_name.empty() ? ir.find_state(other_name) : nullptr;
                if (other_st == nullptr && !other_id.empty()) {
                    other_st = ir.find_state_by_id(other_id);
                }
                const std::string other_parent = (other_st != nullptr) ? other_st->parent_state : "";
                if (other_parent == state.parent_state) {
                    return false;
                }
                auto collect_ancestors = [&](const std::string& start) {
                    std::vector<const ir::StateNode*> chain;
                    std::unordered_set<std::string> visited;
                    std::string cur = start;
                    while (!cur.empty() && visited.insert(cur).second) {
                        const auto* st = ir.find_state(cur);
                        if (st == nullptr) {
                            break;
                        }
                        chain.push_back(st);
                        cur = st->parent_state;
                    }
                    return chain;
                };
                auto mid_anc = collect_ancestors(state.parent_state);
                auto oth_anc = collect_ancestors(other_parent);
                std::unordered_set<std::string> oth_names;
                for (const auto* a : oth_anc) {
                    oth_names.insert(a->name);
                }
                std::unordered_set<std::string> mid_names;
                for (const auto* a : mid_anc) {
                    mid_names.insert(a->name);
                }
                auto is_stateful_anc = [](const ir::StateNode* a) {
                    return !a->entry_actions.empty() || !a->exit_actions.empty() || !a->invariants.empty() ||
                           (a->time_invariant.has_value() && !a->time_invariant->empty()) ||
                           (a->do_activity.has_value() && !a->do_activity->empty()) ||
                           a->do_activity_action.has_value() || a->has_history || a->has_deep_history ||
                           !a->deferred_events.empty();
                };
                for (const auto* a : mid_anc) {
                    if (oth_names.count(a->name) == 0 && is_stateful_anc(a)) {
                        return true;
                    }
                }
                for (const auto* a : oth_anc) {
                    if (mid_names.count(a->name) == 0 && is_stateful_anc(a)) {
                        return true;
                    }
                }
                return false;
            };
            bool boundary_unsafe = crosses_stateful_boundary(out_edge.target, out_edge.target_id);
            for (std::size_t in_idx : incoming_indices) {
                if (boundary_unsafe) {
                    break;
                }
                const auto& in_edge = ir.transitions[in_idx];
                if (crosses_stateful_boundary(in_edge.source, in_edge.source_id)) {
                    boundary_unsafe = true;
                }
            }
            if (boundary_unsafe) {
                continue;
            }

            std::string mid_state_id = state.id;
            auto mid_entry = flatten_actions(state.entry_actions);
            auto mid_exit = flatten_actions(state.exit_actions);

            // Fuse each incoming transition with the outgoing transition
            std::vector<ir::TransitionEdge> new_fused_edges;
            new_fused_edges.reserve(incoming_indices.size());

            for (std::size_t in_idx : incoming_indices) {
                const auto& in_edge = ir.transitions[in_idx];

                ir::TransitionEdge fused;
                fused.source_id = in_edge.source_id;
                fused.source = in_edge.source;
                fused.target_id = out_edge.target_id;
                fused.target = out_edge.target;
                fused.trigger = in_edge.trigger;
                fused.event = in_edge.event;
                fused.kind = in_edge.kind;
                fused.priority = in_edge.priority;
                fused.parent_scope = in_edge.parent_scope;
                fused.target_is_history = out_edge.target_is_history;
                fused.target_is_deep_history = out_edge.target_is_deep_history;
                fused.traceability_reqs = in_edge.traceability_reqs;
                for (const auto& req : out_edge.traceability_reqs) {
                    if (std::find(fused.traceability_reqs.begin(), fused.traceability_reqs.end(), req) ==
                        fused.traceability_reqs.end()) {
                        fused.traceability_reqs.push_back(req);
                    }
                }
                if (auto fused_ast = compose_guard_asts(in_edge.guard_ast, out_edge.guard_ast); fused_ast.has_value()) {
                    fused.set_guard_ast(std::move(fused_ast));
                } else {
                    fused.set_guard(compose_guard_strings(in_edge.guard, out_edge.guard));
                }

                // Preserve and chain condition_action
                auto fused_cond = compose_actions(in_edge.condition_action, out_edge.condition_action);
                if (!fused_cond.empty()) {
                    fused.condition_action = std::move(fused_cond);
                }

                // Chain actions: in_action + mid_entry + mid_exit + out_action
                auto act1 = compose_actions(in_edge.transition_action,
                                            mid_entry.empty() ? std::nullopt : std::make_optional(mid_entry));
                auto act2 = compose_actions(mid_exit.empty() ? std::nullopt : std::make_optional(mid_exit),
                                            out_edge.transition_action);
                auto fused_act = compose_actions(act1, act2);
                if (!fused_act.empty()) {
                    fused.transition_action = std::move(fused_act);
                }

                // Merge clock resets
                fused.clock_resets = in_edge.clock_resets;
                for (const auto& cr : out_edge.clock_resets) {
                    if (std::find(fused.clock_resets.begin(), fused.clock_resets.end(), cr) ==
                        fused.clock_resets.end()) {
                        fused.clock_resets.push_back(cr);
                    }
                }

                new_fused_edges.push_back(std::move(fused));
            }

            // Remove old edges (both incoming and outgoing)
            std::vector<std::size_t> to_remove = incoming_indices;
            to_remove.push_back(outgoing_indices[0]);
            std::sort(to_remove.rbegin(), to_remove.rend());

            for (std::size_t idx : to_remove) {
                ir.transitions.erase(ir.transitions.begin() + static_cast<std::ptrdiff_t>(idx));
            }

            // Insert new fused transitions
            for (auto& fe : new_fused_edges) {
                ir.add_transition(std::move(fe));
            }

            // Remove mid state from its parent's children_ids if it has a parent
            std::string parent_p = state.parent_state;
            std::optional<std::string> parent_pid = state.parent_id;
            for (auto& p_st : ir.states) {
                if ((!parent_p.empty() && (p_st.name == parent_p || p_st.id == parent_p)) ||
                    (parent_pid.has_value() && (p_st.id == *parent_pid || p_st.name == *parent_pid))) {
                    p_st.children_ids.erase(std::remove(p_st.children_ids.begin(), p_st.children_ids.end(), state.id),
                                            p_st.children_ids.end());
                    p_st.children_ids.erase(std::remove(p_st.children_ids.begin(), p_st.children_ids.end(), state.name),
                                            p_st.children_ids.end());
                }
            }

            // Remove mid state
            ir.states.erase(state_it);

            diag.report(diagnostic::Diagnostic::info(
                "TransitionFusion", "Fused transient state '" + mid_state_id + "' into direct transition(s)."));
            overall_fused = true;
            iterate = true;
            break;  // Restart loop after modifying ir.states
        }
    }

    if (overall_fused) {
        ir.canonicalize();
    }

    return true;
}

}  // namespace fsm::middleend::passes
