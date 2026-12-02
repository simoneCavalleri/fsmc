#include "fsm/middleend/passes/choice_inlining_pass.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace fsm::middleend::passes {

using namespace fsm::ir;
using namespace fsm::diagnostic;

namespace {

bool is_else_guard(const std::optional<std::string>& g) {
    return !g.has_value() || g->empty() || *g == "else" || *g == "otherwise" || *g == "default";
}

std::optional<GuardAstNode> extract_non_else_guard_ast(const TransitionEdge& edge) {
    if (is_else_guard(edge.guard)) {
        return std::nullopt;
    }
    if (edge.guard_ast.has_value()) {
        const std::string text = edge.guard_ast->to_string();
        if (text.empty() || text == "else" || text == "otherwise" || text == "default") {
            return std::nullopt;
        }
        return edge.guard_ast;
    }
    if (edge.guard.has_value() && !edge.guard->empty()) {
        return GuardAstNode(*edge.guard);
    }
    return std::nullopt;
}

std::optional<GuardAstNode> combine_choice_guard_asts(const std::optional<GuardAstNode>& lhs,
                                                      const std::optional<GuardAstNode>& rhs) {
    if (!lhs.has_value()) {
        return rhs;
    }
    if (!rhs.has_value()) {
        return lhs;
    }
    return GuardAstNode(GuardOp::And, {*lhs, *rhs});
}

std::string replace_whole_word(const std::string& expr, const std::string& var_name, const std::string& replacement) {
    if (var_name.empty()) {
        return expr;
    }
    std::string out;
    out.reserve(expr.size() + 16);
    std::size_t i = 0;
    while (i < expr.size()) {
        if (expr.compare(i, var_name.size(), var_name) == 0) {
            const bool left_ok = (i == 0) || (std::isalnum(static_cast<unsigned char>(expr[i - 1])) == 0 &&
                                              expr[i - 1] != '_' && expr[i - 1] != '.');
            const std::size_t end_pos = i + var_name.size();
            const bool right_ok =
                (end_pos >= expr.size()) || (std::isalnum(static_cast<unsigned char>(expr[end_pos])) == 0 &&
                                             expr[end_pos] != '_' && expr[end_pos] != '.');
            if (left_ok && right_ok) {
                out += replacement;
                i = end_pos;
                continue;
            }
        }
        out.push_back(expr[i++]);
    }
    return out;
}

std::vector<ActionAssignment> collect_incoming_assignments(const FsmIr& ir, const TransitionEdge& in,
                                                           const std::string& choice_name) {
    std::vector<ActionAssignment> assigns;
    auto append_from_sig = [&](const ActionSignature& sig) {
        if (!sig.assignments.empty()) {
            for (const auto& a : sig.assignments) {
                assigns.push_back(a);
            }
        } else {
            for (const auto& inst : sig.instructions) {
                if (const auto* st = std::get_if<StoreOp>(&inst.op)) {
                    assigns.emplace_back(st->target, st->expression, st->op);
                }
            }
        }
    };
    auto append_from = [&](const std::optional<ActionSignature>& sig) {
        if (sig.has_value()) {
            append_from_sig(*sig);
        }
    };

    // OMG UML 2.5.1 §14.2.3.8 / §14.2.3.5.3: Exiting the source state (and any exited ancestors up to LCA with
    // the Choice pseudostate) executes exit_actions BEFORE the incoming transition effect and BEFORE evaluating
    // outgoing dynamic Choice guards.
    if (in.kind != TransitionEdgeKind::Internal && in.kind != TransitionEdgeKind::Local) {
        std::vector<std::string> choice_ancestors;
        if (const StateNode* cst = ir.find_state(choice_name); cst != nullptr) {
            std::string p = cst->parent_state;
            for (int d = 0; d < 32 && !p.empty(); ++d) {
                choice_ancestors.push_back(p);
                const StateNode* pst = ir.find_state(p);
                p = (pst != nullptr) ? pst->parent_state : "";
            }
        }
        std::string cur = in.source;
        for (int d = 0; d < 32 && !cur.empty(); ++d) {
            if (std::find(choice_ancestors.begin(), choice_ancestors.end(), cur) != choice_ancestors.end()) {
                break;
            }
            const StateNode* st = ir.find_state(cur);
            if (st == nullptr) {
                break;
            }
            for (const auto& ex_act : st->exit_actions) {
                append_from_sig(ex_act);
            }
            cur = st->parent_state;
        }
    }

    append_from(in.condition_action);
    append_from(in.transition_action);
    return assigns;
}

GuardAstNode apply_weakest_precondition(const GuardAstNode& node, const std::vector<ActionAssignment>& assigns,
                                        FsmIr& ir, std::size_t& wp_counter) {
    if (assigns.empty()) {
        return node;
    }
    if (node.op == GuardOp::None) {
        if (node.expression.empty() || node.expression == "else" || node.expression == "otherwise" ||
            node.expression == "default") {
            return node;
        }
        const bool was_named_guard = (ir.find_guard(node.expression) != nullptr);
        std::string expr = ir.resolve_guard_expression(node.expression);
        const std::string orig_expr = expr;
        for (auto it = assigns.rbegin(); it != assigns.rend(); ++it) {
            const std::string lhs = it->target.full_path();
            if (lhs.empty() || it->expression.empty()) {
                continue;
            }
            std::string rhs;
            switch (it->op) {
                case AssignmentOp::Assign:
                    rhs = "(" + it->expression + ")";
                    break;
                case AssignmentOp::AddAssign:
                    rhs = "(" + lhs + " + (" + it->expression + "))";
                    break;
                case AssignmentOp::SubAssign:
                    rhs = "(" + lhs + " - (" + it->expression + "))";
                    break;
                case AssignmentOp::MulAssign:
                    rhs = "(" + lhs + " * (" + it->expression + "))";
                    break;
                case AssignmentOp::DivAssign:
                    rhs = "(" + lhs + " / (" + it->expression + "))";
                    break;
                default:
                    rhs = "(" + it->expression + ")";
                    break;
            }
            expr = replace_whole_word(expr, lhs, rhs);
        }
        if (expr == orig_expr) {
            return node;
        }
        if (was_named_guard) {
            const std::string wp_name = node.expression + "_wp_" + std::to_string(++wp_counter);
            ir.add_guard(wp_name, "", expr, expr);
            return GuardAstNode(wp_name);
        }
        return GuardAstNode(expr);
    }
    GuardAstNode result;
    result.op = node.op;
    result.expression = node.expression;
    result.children.reserve(node.children.size());
    for (const auto& ch : node.children) {
        result.children.push_back(apply_weakest_precondition(ch, assigns, ir, wp_counter));
    }
    return result;
}

}  // namespace

bool ChoiceInliningPass::run(FsmIr& ir, DiagnosticEngine& /*diag*/) {
    // Collect all choice/junction state names deterministically
    std::vector<std::string> choice_names;
    for (const auto& c : ir.choice_nodes) {
        if (std::find(choice_names.begin(), choice_names.end(), c.name) == choice_names.end()) {
            choice_names.push_back(c.name);
        }
    }
    for (const auto& s : ir.states) {
        if (s.kind == StateKind::Choice || s.kind == StateKind::Junction || s.kind == StateKind::EntryPoint ||
            s.kind == StateKind::ExitPoint) {
            if (std::find(choice_names.begin(), choice_names.end(), s.name) == choice_names.end()) {
                choice_names.push_back(s.name);
            }
        }
    }

    if (choice_names.empty()) {
        return true;
    }

    bool modified = false;
    bool progress = true;
    std::size_t max_iterations = choice_names.size() + 1;
    std::size_t iter = 0;

    // Iterate over choice nodes until fixed point to handle chained choice nodes (C1 -> C2)
    while (progress && iter++ < max_iterations) {
        progress = false;
        for (const auto& choice_name : choice_names) {
            std::vector<TransitionEdge> incoming;
            std::vector<TransitionEdge> outgoing;
            bool has_self_loop = false;

            for (const auto& t : ir.transitions) {
                if (t.target == choice_name && t.source == choice_name) {
                    has_self_loop = true;
                } else if (t.target == choice_name) {
                    incoming.push_back(t);
                } else if (t.source == choice_name) {
                    outgoing.push_back(t);
                }
            }

            if (!has_self_loop && incoming.empty()) {
                bool is_initial_choice = (ir.initial_state == choice_name);
                for (const auto& s : ir.states) {
                    if (s.initial_sub_state == choice_name) {
                        is_initial_choice = true;
                        break;
                    }
                }
                if (!is_initial_choice) {
                    ir.transitions.erase(
                        std::remove_if(ir.transitions.begin(), ir.transitions.end(),
                                       [&](const TransitionEdge& t) { return t.source == choice_name; }),
                        ir.transitions.end());
                    ir.states.erase(std::remove_if(ir.states.begin(), ir.states.end(),
                                                   [&](const StateNode& s) { return s.name == choice_name; }),
                                    ir.states.end());
                    ir.choice_nodes.erase(
                        std::remove_if(ir.choice_nodes.begin(), ir.choice_nodes.end(),
                                       [&](const ChoiceNodeModel& c) { return c.name == choice_name; }),
                        ir.choice_nodes.end());
                    modified = true;
                    progress = true;
                } else if (!outgoing.empty()) {
                    // Initial Choice pseudostate (`[*] --> Choice`): ensure outgoing branches are explicit
                    // AnonymousTrigger completion edges and lower `[else]` fallback into negated sibling guards.
                    const bool has_guarded_sib =
                        std::any_of(outgoing.begin(), outgoing.end(),
                                    [](const TransitionEdge& o) { return extract_non_else_guard_ast(o).has_value(); });
                    if (has_guarded_sib) {
                        std::optional<GuardAstNode> neg_all;
                        for (const auto& sib : outgoing) {
                            if (auto sib_g = extract_non_else_guard_ast(sib); sib_g.has_value()) {
                                GuardAstNode neg(GuardOp::Not, {*sib_g});
                                neg_all = combine_choice_guard_asts(neg_all, neg);
                            }
                        }
                        for (auto& tr : ir.transitions) {
                            if (tr.source != choice_name) {
                                continue;
                            }
                            if (tr.event.empty()) {
                                tr.trigger = AnonymousTrigger{};
                            }
                            if (!extract_non_else_guard_ast(tr).has_value() && neg_all.has_value()) {
                                tr.set_guard_ast(*neg_all);
                                modified = true;
                            }
                        }
                    }
                }
                continue;
            }

            if (has_self_loop || incoming.empty() || outgoing.empty()) {
                continue;
            }

            // Generate composite transitions: evaluate guarded branches before `else` fallbacks
            std::stable_sort(outgoing.begin(), outgoing.end(), [](const TransitionEdge& a, const TransitionEdge& b) {
                return extract_non_else_guard_ast(a).has_value() && !extract_non_else_guard_ast(b).has_value();
            });
            const bool has_guarded_sibling = std::any_of(outgoing.begin(), outgoing.end(), [](const TransitionEdge& o) {
                return extract_non_else_guard_ast(o).has_value();
            });
            std::size_t wp_counter = 0;
            std::vector<TransitionEdge> inlined_edges;
            for (const auto& in : incoming) {
                const auto in_assigns = collect_incoming_assignments(ir, in, choice_name);
                for (const auto& out : outgoing) {
                    TransitionEdge composite;
                    composite.source = in.source;
                    composite.source_id = in.source_id.empty() ? compute_deterministic_id(in.source) : in.source_id;
                    composite.source_ids = in.source_ids;
                    composite.multi_source_ids = in.multi_source_ids;
                    composite.target = out.target;
                    composite.target_id = out.target_id.empty() ? compute_deterministic_id(out.target) : out.target_id;
                    composite.target_ids = out.target_ids;
                    composite.multi_target_ids = out.multi_target_ids;
                    composite.event = in.event.empty() ? out.event : in.event;
                    composite.trigger = !in.event.empty() || !std::holds_alternative<AnonymousTrigger>(in.trigger)
                                            ? in.trigger
                                            : out.trigger;
                    composite.target_is_history = out.target_is_history;
                    composite.target_is_deep_history = out.target_is_deep_history;
                    composite.kind = TransitionEdgeKind::External;
                    composite.traceability_reqs = in.traceability_reqs;
                    for (const auto& req : out.traceability_reqs) {
                        if (std::find(composite.traceability_reqs.begin(), composite.traceability_reqs.end(), req) ==
                            composite.traceability_reqs.end()) {
                            composite.traceability_reqs.push_back(req);
                        }
                    }

                    const bool out_has_guard = extract_non_else_guard_ast(out).has_value();
                    if (out.priority > 0) {
                        composite.priority = out.priority;
                    } else if (has_guarded_sibling) {
                        if (out_has_guard) {
                            composite.priority = (in.priority > 0) ? in.priority : 1;
                        } else {
                            // `else` / unguarded fallback must always evaluate after guarded siblings.
                            composite.priority = (in.priority > 0) ? (in.priority + 1) : 0;
                        }
                    } else {
                        composite.priority = in.priority;
                    }

                    // Combine Guards as target-agnostic GuardAstNode
                    auto out_guard = extract_non_else_guard_ast(out);
                    if (!out_guard.has_value() && has_guarded_sibling) {
                        // Conjoin negation of guarded siblings on [else] fallback branches so they remain
                        // mutually exclusive with guarded branches in ModelChecker, SMV, and C++/C99 codegen.
                        for (const auto& sib : outgoing) {
                            if (auto sib_g = extract_non_else_guard_ast(sib); sib_g.has_value()) {
                                GuardAstNode neg(GuardOp::Not, {*sib_g});
                                out_guard = combine_choice_guard_asts(out_guard, neg);
                            }
                        }
                    }
                    // OMG UML 2.5.1 §14.2.3.5.3: Choice pseudostates are dynamic — outgoing guards observe
                    // the state AFTER the incoming transition's effects. Apply weakest precondition substitution
                    // when the incoming transition mutates variables tested by outgoing choice guards.
                    if (out_guard.has_value() && !in_assigns.empty()) {
                        out_guard = apply_weakest_precondition(*out_guard, in_assigns, ir, wp_counter);
                    }
                    auto combined_guard = combine_choice_guard_asts(extract_non_else_guard_ast(in), out_guard);
                    if (combined_guard.has_value()) {
                        composite.set_guard_ast(std::move(combined_guard));
                    }

                    // Combine Condition Actions
                    if (in.condition_action.has_value() || out.condition_action.has_value()) {
                        std::string cond_name;
                        if (in.condition_action.has_value() && !in.condition_action->name.empty() &&
                            out.condition_action.has_value() && !out.condition_action->name.empty()) {
                            cond_name = in.condition_action->name + "_" + out.condition_action->name;
                        } else if (out.condition_action.has_value() && !out.condition_action->name.empty()) {
                            cond_name = out.condition_action->name;
                        } else if (in.condition_action.has_value() && !in.condition_action->name.empty()) {
                            cond_name = in.condition_action->name;
                        } else {
                            cond_name = "InlinedCondAction";
                        }
                        ActionSignature csig(cond_name);
                        std::vector<std::string> cond_invs;
                        if (in.condition_action.has_value()) {
                            csig.accepts_event = csig.accepts_event || in.condition_action->accepts_event;
                            if (!in.condition_action->invocation.empty() &&
                                in.condition_action->invocation != in.condition_action->name) {
                                cond_invs.push_back(in.condition_action->invocation);
                            }
                            for (const auto& a : in.condition_action->assignments) {
                                csig.assignments.push_back(a);
                            }
                            for (const auto& inst : in.condition_action->instructions) {
                                csig.instructions.push_back(inst);
                            }
                        }
                        if (out.condition_action.has_value()) {
                            csig.accepts_event = csig.accepts_event || out.condition_action->accepts_event;
                            if (!out.condition_action->invocation.empty() &&
                                out.condition_action->invocation != out.condition_action->name) {
                                cond_invs.push_back(out.condition_action->invocation);
                            }
                            for (const auto& a : out.condition_action->assignments) {
                                csig.assignments.push_back(a);
                            }
                            for (const auto& inst : out.condition_action->instructions) {
                                csig.instructions.push_back(inst);
                            }
                        }
                        if (!cond_invs.empty()) {
                            std::string inv_str;
                            for (std::size_t i = 0; i < cond_invs.size(); ++i) {
                                if (i > 0)
                                    inv_str += "; ";
                                inv_str += cond_invs[i];
                            }
                            csig.invocation = std::move(inv_str);
                        }
                        composite.condition_action = std::move(csig);
                    }

                    // Combine Transition Actions
                    std::string combined_act_name;
                    std::string in_act = in.get_action();
                    std::string out_act = out.get_action();
                    if (!in_act.empty() && !out_act.empty()) {
                        combined_act_name = in_act + "_" + out_act;
                    } else if (!out_act.empty()) {
                        combined_act_name = out_act;
                    } else if (!in_act.empty()) {
                        combined_act_name = in_act;
                    }

                    // Combine Action Signatures (assignments, instructions, invocation, accepts_event)
                    if (in.transition_action.has_value() || out.transition_action.has_value()) {
                        ActionSignature sig;
                        sig.name = combined_act_name.empty() ? "InlinedAction" : combined_act_name;
                        std::vector<std::string> trans_invs;
                        if (in.transition_action.has_value()) {
                            sig.accepts_event = sig.accepts_event || in.transition_action->accepts_event;
                            if (!in.transition_action->invocation.empty() &&
                                in.transition_action->invocation != in.transition_action->name) {
                                trans_invs.push_back(in.transition_action->invocation);
                            }
                            for (const auto& a : in.transition_action->assignments) {
                                sig.assignments.push_back(a);
                            }
                            for (const auto& inst : in.transition_action->instructions) {
                                sig.instructions.push_back(inst);
                            }
                        }
                        if (out.transition_action.has_value()) {
                            sig.accepts_event = sig.accepts_event || out.transition_action->accepts_event;
                            if (!out.transition_action->invocation.empty() &&
                                out.transition_action->invocation != out.transition_action->name) {
                                trans_invs.push_back(out.transition_action->invocation);
                            }
                            for (const auto& a : out.transition_action->assignments) {
                                sig.assignments.push_back(a);
                            }
                            for (const auto& inst : out.transition_action->instructions) {
                                sig.instructions.push_back(inst);
                            }
                        }
                        if (!trans_invs.empty()) {
                            std::string inv_str;
                            for (std::size_t i = 0; i < trans_invs.size(); ++i) {
                                if (i > 0)
                                    inv_str += "; ";
                                inv_str += trans_invs[i];
                            }
                            sig.invocation = std::move(inv_str);
                        } else {
                            sig.invocation = sig.name;
                        }
                        composite.transition_action = std::move(sig);
                    } else if (!combined_act_name.empty()) {
                        composite.transition_action = ActionSignature(combined_act_name);
                    }

                    // Combine clock resets
                    for (const auto& cr : in.clock_resets) {
                        if (std::find(composite.clock_resets.begin(), composite.clock_resets.end(), cr) ==
                            composite.clock_resets.end()) {
                            composite.clock_resets.push_back(cr);
                        }
                    }
                    for (const auto& cr : out.clock_resets) {
                        if (std::find(composite.clock_resets.begin(), composite.clock_resets.end(), cr) ==
                            composite.clock_resets.end()) {
                            composite.clock_resets.push_back(cr);
                        }
                    }

                    composite.id = compute_deterministic_id(composite.source + "->" + composite.target + ":" +
                                                            composite.event + "[" + composite.guard.value_or("") + "]");
                    inlined_edges.push_back(std::move(composite));
                }
            }

            // Remove original incoming & outgoing edges
            ir.transitions.erase(std::remove_if(ir.transitions.begin(), ir.transitions.end(),
                                                [&](const TransitionEdge& t) {
                                                    return t.target == choice_name || t.source == choice_name;
                                                }),
                                 ir.transitions.end());

            // Append inlined edges
            for (auto& edge : inlined_edges) {
                ir.transitions.push_back(std::move(edge));
            }

            // Remove choice node from states list and choice_nodes list
            ir.states.erase(std::remove_if(ir.states.begin(), ir.states.end(),
                                           [&](const StateNode& s) { return s.name == choice_name; }),
                            ir.states.end());
            ir.choice_nodes.erase(std::remove_if(ir.choice_nodes.begin(), ir.choice_nodes.end(),
                                                 [&](const ChoiceNodeModel& c) { return c.name == choice_name; }),
                                  ir.choice_nodes.end());

            modified = true;
            progress = true;
        }
    }

    return modified;
}

}  // namespace fsm::middleend::passes
