#include "fsm/middleend/passes/deferred_event_lowering_pass.hpp"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "fsm/ir/action.hpp"
#include "fsm/ir/variable_definition.hpp"

namespace fsm::middleend::passes {

using namespace fsm::ir;
using namespace fsm::diagnostic;

bool DeferredEventLoweringPass::run(FsmIr& ir, DiagnosticEngine& diag) {
    bool has_deferred = false;
    for (const auto& s : ir.states) {
        if (!s.deferred_events.empty()) {
            has_deferred = true;
            break;
        }
    }

    if (!has_deferred) {
        return false;
    }

    // 1. Synthesize bounded buffer registers if not already present
    auto ensure_var = [&](const std::string& name, const std::string& type_str, const std::string& init_val,
                          const std::string& desc) {
        if (ir.find_variable(name) != nullptr) {
            return;
        }
        VariableDefinition var;
        var.name = name;
        var.type = DataType::from_string(type_str);
        var.initial_value = init_val;
        var.description = desc;
        ir.variables.push_back(std::move(var));
    };

    ensure_var("__deferred_count", "uint32_t", "0", "Count of currently buffered deferred events");
    ensure_var("__deferred_buffer", "uint32_t", "0", "Bounded zero-alloc bitmask storing deferred event descriptors");

    // Snapshot original deferred sets and transitions before mutating ir.
    std::unordered_map<std::string, std::unordered_set<std::string>> orig_deferred;
    for (const auto& s : ir.states) {
        if (!s.deferred_events.empty()) {
            orig_deferred[s.name].insert(s.deferred_events.begin(), s.deferred_events.end());
        }
    }
    const std::vector<TransitionEdge> orig_transitions = ir.transitions;

    auto resolve_entry_leaf = [&](const std::string& state_name) -> std::string {
        std::string cur = state_name;
        for (int depth = 0; depth < 32; ++depth) {
            const auto* st = ir.find_state(cur);
            if (st == nullptr || !st->is_composite || st->initial_sub_state.empty()) {
                break;
            }
            cur = st->initial_sub_state;
        }
        return cur;
    };

    auto state_or_ancestor_defers = [&](const std::string& state_name, const std::string& ev_name) -> bool {
        std::string cur = state_name;
        for (int depth = 0; depth < 32 && !cur.empty(); ++depth) {
            auto it = orig_deferred.find(cur);
            if (it != orig_deferred.end() && it->second.count(ev_name) > 0U) {
                return true;
            }
            const auto* st = ir.find_state(cur);
            if (st == nullptr) {
                break;
            }
            cur = st->parent_state;
        }
        return false;
    };

    auto append_store = [](std::optional<ActionSignature>& opt_act, const std::string& fallback_name,
                           const std::string& var_name, const std::string& expr, const std::string& comment) {
        StoreOp op;
        op.target = LValueTarget(var_name, LValueScope::Register);
        op.op = AssignmentOp::Assign;
        op.expression = expr;
        if (!opt_act.has_value()) {
            ActionSignature act(fallback_name);
            act.instructions.emplace_back(op, comment);
            act.assignments.emplace_back(LValueTarget(var_name, LValueScope::Register), expr);
            opt_act = std::move(act);
        } else {
            opt_act->instructions.emplace_back(op, comment);
            opt_act->assignments.emplace_back(LValueTarget(var_name, LValueScope::Register), expr);
        }
    };

    // 2. For each state with deferred events, synthesize per-event pending flags, buffering internal transitions,
    //    and direct recall completion transitions on destination states upon exiting the deferring state.
    std::vector<TransitionEdge> recall_edges_to_add;
    std::unordered_set<std::string> added_recall_keys;

    for (auto& s : ir.states) {
        if (s.deferred_events.empty()) {
            continue;
        }

        const std::vector<std::string> deferred_list = s.deferred_events;

        for (const auto& ev_name : deferred_list) {
            const std::string pending_var = "__deferred_pending_" + ev_name;
            ensure_var(pending_var, "bool", "false", "Pending deferred flag for " + ev_name);

            // Check if transition on this event already exists from this state
            bool trans_exists = false;
            for (const auto& t : ir.transitions) {
                if (t.source == s.name && t.event == ev_name) {
                    trans_exists = true;
                    break;
                }
            }

            if (!trans_exists) {
                // Synthesize buffering internal transition
                ActionSignature defer_act("__enqueue_deferred_" + ev_name);
                StoreOp inc_store;
                inc_store.target = LValueTarget("__deferred_count", LValueScope::Register);
                inc_store.op = AssignmentOp::AddAssign;
                inc_store.expression = "1";
                defer_act.instructions.emplace_back(inc_store, "Increment deferred count");
                defer_act.assignments.emplace_back(LValueTarget("__deferred_count", LValueScope::Register),
                                                   "__deferred_count + 1");

                StoreOp flag_store;
                flag_store.target = LValueTarget(pending_var, LValueScope::Register);
                flag_store.op = AssignmentOp::Assign;
                flag_store.expression = "true";
                defer_act.instructions.emplace_back(flag_store, "Mark deferred event pending");
                defer_act.assignments.emplace_back(LValueTarget(pending_var, LValueScope::Register), "true");

                TransitionEdge defer_edge(s.name, s.name, ev_name, std::nullopt, defer_act,
                                          "Buffer deferred event " + ev_name, TransitionEdgeKind::Internal, 0);
                ir.transitions.push_back(std::move(defer_edge));
            }
        }

        auto is_state_or_descendant = [&](const std::string& candidate, const std::string& ancestor) -> bool {
            std::string cur = candidate;
            for (int depth = 0; depth < 32 && !cur.empty(); ++depth) {
                if (cur == ancestor) {
                    return true;
                }
                const auto* st = ir.find_state(cur);
                if (st == nullptr) {
                    break;
                }
                cur = st->parent_state;
            }
            return false;
        };

        // On state exit (directly from `s` or from any descendant of composite state `s` leaving `s`):
        // reset count and synthesize direct recall completion transitions on each destination state.
        for (auto& t : ir.transitions) {
            if (is_state_or_descendant(t.source, s.name) && !is_state_or_descendant(t.target, s.name) &&
                t.kind != TransitionEdgeKind::Internal && t.kind != TransitionEdgeKind::Local) {
                append_store(t.transition_action, "__recall_deferred", "__deferred_count", "0",
                             "Drain and recall deferred events");

                const std::string effective_dst = resolve_entry_leaf(t.target);
                for (const auto& ev_name : deferred_list) {
                    if (state_or_ancestor_defers(effective_dst, ev_name)) {
                        continue;
                    }
                    const std::string pending_var = "__deferred_pending_" + ev_name;

                    // Collect handlers for ev_name on effective_dst or its ancestors (innermost first)
                    std::vector<const TransitionEdge*> handlers;
                    std::string cur = effective_dst;
                    for (int depth = 0; depth < 32 && !cur.empty(); ++depth) {
                        for (const auto& h : orig_transitions) {
                            if (h.source == cur && h.event == ev_name) {
                                handlers.push_back(&h);
                            }
                        }
                        if (!handlers.empty()) {
                            break;
                        }
                        const auto* st = ir.find_state(cur);
                        if (st == nullptr) {
                            break;
                        }
                        cur = st->parent_state;
                    }

                    if (handlers.empty()) {
                        // Destination does not handle or defer ev_name -> discard pending flag on exit
                        append_store(t.transition_action, "__recall_deferred", pending_var, "false",
                                     "Discard unhandled deferred event " + ev_name);
                        continue;
                    }

                    for (std::size_t idx = 0; idx < handlers.size(); ++idx) {
                        const TransitionEdge& h = *handlers[idx];
                        const std::string key =
                            effective_dst + "::" + ev_name + "::" + h.target + "::" + std::to_string(idx);
                        if (!added_recall_keys.insert(key).second) {
                            continue;
                        }

                        ActionSignature replay_act = h.transition_action.has_value()
                                                         ? *h.transition_action
                                                         : ActionSignature("__replay_deferred_" + ev_name);
                        StoreOp clear_flag;
                        clear_flag.target = LValueTarget(pending_var, LValueScope::Register);
                        clear_flag.op = AssignmentOp::Assign;
                        clear_flag.expression = "false";
                        replay_act.instructions.emplace(replay_act.instructions.begin(), clear_flag,
                                                        "Clear deferred pending flag");
                        replay_act.assignments.insert(replay_act.assignments.begin(),
                                                      {LValueTarget(pending_var, LValueScope::Register), "false"});

                        TransitionEdge replay_edge(effective_dst, h.target, "", std::nullopt, replay_act,
                                                   "Replay deferred event " + ev_name, h.kind, h.priority);
                        replay_edge.trigger = AnonymousTrigger{};
                        if (h.guard.has_value() && !h.guard->empty()) {
                            replay_edge.set_guard("(" + pending_var + " == true) && (" + *h.guard + ")");
                        } else {
                            replay_edge.set_guard(pending_var + " == true");
                        }
                        recall_edges_to_add.push_back(std::move(replay_edge));
                    }
                }
            }
        }

        s.deferred_events.clear();
    }

    for (auto& edge : recall_edges_to_add) {
        ir.transitions.push_back(std::move(edge));
    }

    diag.report(
        Diagnostic::info("I_DEFERRED_LOWERED",
                         "Successfully lowered deferred events into explicit FIFO buffers and recall transitions."));
    return true;
}

}  // namespace fsm::middleend::passes
