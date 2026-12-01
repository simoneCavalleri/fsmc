#include "fsm/backend/diagram/dot_serializer.hpp"

#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <sstream>

#include "fsm/ir/guard.hpp"
#include "fsm/ir/type_definition.hpp"

namespace fsm::backend::diagram {

using namespace fsm::ir;
using ir::GuardExpressionParser;

namespace {

std::string escape_id(const std::string& input) {
    std::string res;
    for (char c : input) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
            res += c;
        } else {
            res += '_';
        }
    }
    return res.empty() ? "node" : res;
}

std::string escape_label(const std::string& input) {
    std::string res;
    for (char c : input) {
        if (c == '"') {
            res += "\\\"";
        } else if (c == '\\') {
            res += "\\\\";
        } else {
            res += c;
        }
    }
    return res;
}

std::string build_label(const TransitionEdge& trans, const FsmIr& model) {
    std::string label;
    if (trans.priority > 0) {
        label += "(prio=" + std::to_string(trans.priority) + ")";
    }
    if (const auto* ct = std::get_if<ChangeTrigger>(&trans.trigger)) {
        if (!ct->raw_expression.empty()) {
            if (!label.empty())
                label += " ";
            label += "when(" + ct->raw_expression + ")";
        }
    } else if (const auto* tt = std::get_if<TimeTrigger>(&trans.trigger); tt != nullptr && trans.event.empty()) {
        if (!label.empty())
            label += " ";
        label += std::string(tt->kind == TimeTriggerKind::Every ? "every_" : "after_") +
                 std::to_string(tt->duration_value) + std::string(time_unit_to_string(tt->unit));
    } else if (!trans.event.empty() && trans.event != "Anonymous") {
        if (!label.empty())
            label += " ";
        label += trans.event;
    }
    if (trans.guard && !trans.guard->empty()) {
        if (!label.empty())
            label += " ";
        label += "[" + GuardExpressionParser::to_diagram_string(*trans.guard, model.guards) + "]";
    }
    std::string act =
        trans.transition_action.has_value() ? format_action_expression(*trans.transition_action) : trans.get_action();
    if (!act.empty()) {
        if (!label.empty())
            label += " ";
        label += "/ " + act;
    }
    return label;
}

}  // namespace

std::string DotSerializer::serialize(const FsmIr& model) {
    std::ostringstream out;
    std::string graph_name = model.name.empty() ? "GeneratedFSM" : model.name;

    out << "digraph " << escape_id(graph_name) << " {\n";
    out << "    fontname=\"Helvetica\";\n";
    out << "    fontsize=11;\n";
    out << "    compound=true;\n";
    out << "    rankdir=TB;\n";
    out << "    node [fontname=\"Helvetica\", fontsize=10, shape=box, style=\"rounded,filled\", "
           "fillcolor=\"#f8fafc\", color=\"#334155\", penwidth=1.2];\n";
    out << "    edge [fontname=\"Helvetica\", fontsize=9, color=\"#475569\", arrowsize=0.8];\n\n";

    // Properties, Ports, Variables, Signals directives
    for (const auto& prop : model.properties) {
        out << "    // @fsm:property name=" << prop.name << " kind=" << property_kind_to_string(prop.kind) << " ltl=\""
            << prop.raw_formula << "\"\n";
    }
    for (const auto& port : model.ports) {
        out << "    // @fsm:port name=" << port.name << " type=" << port.type
            << " dir=" << (port.is_out() ? "out" : (port.direction == PortDirection::InOut ? "inout" : "in"));
        if (port.physical_unit.has_value()) {
            out << " unit=\"" << *port.physical_unit << "\"";
        }
        if (port.min_value.has_value()) {
            out << " min=" << *port.min_value;
        }
        if (port.max_value.has_value()) {
            out << " max=" << *port.max_value;
        }
        if (!port.constraint.empty()) {
            out << " constraint=\"" << port.constraint << "\"";
        }
        if (!port.description.empty()) {
            out << " desc=\"" << port.description << "\"";
        }
        out << "\n";
    }
    for (const auto& var : model.variables) {
        out << "    // @fsm:var name=" << var.name << " type=" << var.type;
        if (var.physical_unit.has_value()) {
            out << " unit=\"" << *var.physical_unit << "\"";
        }
        if (!var.initial_value.empty()) {
            out << " init=" << var.initial_value;
        }
        if (var.min_value.has_value()) {
            out << " min=" << *var.min_value;
        }
        if (var.max_value.has_value()) {
            out << " max=" << *var.max_value;
        }
        if (!var.description.empty()) {
            out << " desc=\"" << var.description << "\"";
        }
        out << "\n";
    }
    for (const auto& sig : model.signals) {
        if (sig.attributes.empty()) {
            out << "    // @fsm:signal " << sig.name << "\n";
        } else {
            out << "    // @fsm:signal " << sig.name << "{";
            for (size_t i = 0; i < sig.attributes.size(); ++i) {
                if (i > 0)
                    out << ", ";
                out << sig.attributes[i].type << " " << sig.attributes[i].name;
            }
            out << "}";
            if (!sig.validators.empty()) {
                out << " validator=\"" << sig.validators.front() << "\"";
            }
            out << "\n";
        }
    }
    for (const auto& ct : model.custom_types) {
        if (ct.is_enum()) {
            out << "    // @fsm:enum " << ir::format_enum_directive(ct) << "\n";
        } else if (ct.is_struct()) {
            out << "    // @fsm:struct " << ir::format_struct_directive(ct) << "\n";
        }
    }
    if (!model.properties.empty() || !model.ports.empty() || !model.variables.empty() || !model.signals.empty() ||
        !model.custom_types.empty()) {
        out << "\n";
    }

    // Map parent states
    std::map<std::string, std::string> parent_map;
    for (const auto& s : model.states) {
        parent_map[s.name] = s.parent_state;
    }

    // Choice pseudostates
    for (const auto& choice : model.choice_nodes) {
        out << "    " << escape_id(choice.name)
            << " [shape=diamond, style=filled, fillcolor=\"#fef08a\", color=\"#ca8a04\", label=\""
            << escape_label(choice.name) << "\"];\n";
    }

    // Root initial state
    out << "    __start__ [shape=circle, style=filled, fillcolor=\"#0f172a\", width=0.15, label=\"\"];\n";
    if (!model.initial_state.empty()) {
        out << "    __start__ -> " << escape_id(model.initial_state) << ";\n";
    }

    std::set<size_t> emitted_transitions;

    // Recursive cluster emitter
    std::function<void(const StateNode&, size_t)> emit_state_node = [&](const StateNode& state, size_t indent) {
        std::string pad(indent * 4, ' ');

        if (state.is_composite) {
            std::string comp_label = state.name;
            for (const auto& act : state.entry_actions) {
                comp_label += "\\n(entry / " + format_action_expression(act) + ")";
            }
            if (state.do_activity_action.has_value()) {
                comp_label += "\\n(do / " + format_action_expression(*state.do_activity_action) + ")";
            } else if (state.do_activity.has_value() && !state.do_activity->empty()) {
                comp_label += "\\n(do / " + *state.do_activity + ")";
            }
            for (const auto& act : state.exit_actions) {
                comp_label += "\\n(exit / " + format_action_expression(act) + ")";
            }
            for (const auto& d_evt : state.deferred_events) {
                comp_label += "\\n(defer " + d_evt + ")";
            }

            const bool is_parallel = (state.kind == StateKind::Parallel || !state.orthogonal_regions.empty());

            out << pad << "subgraph cluster_" << escape_id(state.name) << " {\n";
            out << pad << "    label=\"" << escape_label(comp_label) << "\";\n";
            out << pad << "    style=\"" << (is_parallel ? "rounded,dashed,filled" : "rounded,filled") << "\";\n";
            out << pad << "    fillcolor=\"" << (indent % 2 == 1 ? "#f1f5f9" : "#e2e8f0") << "\";\n";
            out << pad << "    color=\"#64748b\";\n";
            out << pad << "    penwidth=1.5;\n";
            if (is_parallel) {
                out << pad << "    // @fsm:parallel\n";
            }
            if (!state.traceability_reqs.empty() ||
                (state.time_invariant.has_value() && !state.time_invariant->empty())) {
                out << pad << "    // @fsm:state name=" << state.name;
                if (state.time_invariant.has_value() && !state.time_invariant->empty()) {
                    out << " invariant=\"" << *state.time_invariant << "\"";
                }
                if (!state.traceability_reqs.empty()) {
                    out << " satisfies=[";
                    for (size_t r = 0; r < state.traceability_reqs.size(); ++r) {
                        if (r > 0)
                            out << ", ";
                        out << "\"" << state.traceability_reqs[r] << "\"";
                    }
                    out << "]";
                }
                out << "\n";
            }
            out << "\n";

            if (!is_parallel && !state.initial_sub_state.empty()) {
                std::string init_node = "__start_" + state.name + "__";
                out << pad << "    " << init_node
                    << " [shape=circle, style=filled, fillcolor=\"#0f172a\", width=0.12, label=\"\"];\n";
                out << pad << "    " << init_node << " -> " << escape_id(state.initial_sub_state) << ";\n";
            }

            bool emit_hist = state.has_history;
            bool emit_deep_hist = state.has_deep_history;
            for (const auto& t : model.transitions) {
                if (t.target == state.name && (t.target_is_history || t.target_is_deep_history)) {
                    emit_hist = true;
                    if (t.target_is_deep_history) {
                        emit_deep_hist = true;
                    }
                }
            }
            if (emit_hist) {
                std::string hist_node = "__hist_" + state.name + "__";
                out << pad << "    " << hist_node
                    << " [shape=circle, style=\"filled,bold\", fillcolor=\"#e0e7ff\", color=\"#4f46e5\", "
                       "width=0.25, label=\""
                    << (emit_deep_hist ? "H*" : "H") << "\"];\n";
            }

            // Child states
            for (const auto& child : model.states) {
                if (child.parent_state == state.name) {
                    emit_state_node(child, indent + 1);
                }
            }

            // Local transitions inside composite state
            for (size_t i = 0; i < model.transitions.size(); ++i) {
                if (emitted_transitions.count(i))
                    continue;
                const auto& trans = model.transitions[i];
                auto it_p = parent_map.find(trans.source);
                std::string p_src = (it_p != parent_map.end()) ? it_p->second : "";
                if (p_src == state.name) {
                    emitted_transitions.insert(i);
                    const std::string target_node = (trans.target_is_history || trans.target_is_deep_history)
                                                        ? ("__hist_" + trans.target + "__")
                                                        : escape_id(trans.target);
                    out << pad << "    " << escape_id(trans.source) << " -> " << target_node;
                    std::string label = build_label(trans, model);
                    std::string comment_val;
                    if (trans.kind == TransitionEdgeKind::Internal) {
                        comment_val = "internal";
                    } else if (trans.kind == TransitionEdgeKind::Local) {
                        comment_val = "local";
                    }
                    if (trans.target_is_deep_history) {
                        if (!comment_val.empty()) {
                            comment_val += ";";
                        }
                        comment_val += "deep_history";
                    } else if (trans.target_is_history) {
                        if (!comment_val.empty()) {
                            comment_val += ";";
                        }
                        comment_val += "history";
                    }
                    if (!label.empty() || !comment_val.empty()) {
                        out << " [";
                        if (!label.empty()) {
                            out << "label=\"" << escape_label(label) << "\"";
                        }
                        if (!comment_val.empty()) {
                            if (!label.empty())
                                out << ", ";
                            out << "comment=\"" << comment_val << "\"";
                        }
                        out << "]";
                    }
                    out << ";\n";
                }
            }

            out << pad << "}\n";
        } else {
            std::string label = state.name;
            if (state.time_invariant.has_value() && !state.time_invariant->empty()) {
                label += "\\n(stay <= " + *state.time_invariant + ")";
            }
            for (const auto& act : state.entry_actions) {
                label += "\\n(entry / " + format_action_expression(act) + ")";
            }
            if (state.do_activity_action.has_value()) {
                label += "\\n(do / " + format_action_expression(*state.do_activity_action) + ")";
            } else if (state.do_activity.has_value() && !state.do_activity->empty()) {
                label += "\\n(do / " + *state.do_activity + ")";
            }
            for (const auto& act : state.exit_actions) {
                label += "\\n(exit / " + format_action_expression(act) + ")";
            }
            for (const auto& d_evt : state.deferred_events) {
                label += "\\n(defer " + d_evt + ")";
            }
            out << pad << escape_id(state.name) << " [label=\"" << escape_label(label) << "\"];\n";
            const bool emit_kind = (state.kind == StateKind::Fork || state.kind == StateKind::Join ||
                                    state.kind == StateKind::EntryPoint || state.kind == StateKind::ExitPoint ||
                                    state.kind == StateKind::Final);
            if (emit_kind || !state.traceability_reqs.empty() ||
                (state.time_invariant.has_value() && !state.time_invariant->empty())) {
                out << pad << "// @fsm:state name=" << state.name;
                if (emit_kind) {
                    out << " kind=" << state_kind_to_string(state.kind);
                }
                if (state.time_invariant.has_value() && !state.time_invariant->empty()) {
                    out << " invariant=\"" << *state.time_invariant << "\"";
                }
                if (!state.traceability_reqs.empty()) {
                    out << " satisfies=[";
                    for (size_t r = 0; r < state.traceability_reqs.size(); ++r) {
                        if (r > 0)
                            out << ", ";
                        out << "\"" << state.traceability_reqs[r] << "\"";
                    }
                    out << "]";
                }
                out << "\n";
            }
        }
    };

    // Emit top-level states
    for (const auto& state : model.states) {
        if (state.parent_state.empty()) {
            emit_state_node(state, 1);
        }
    }

    // Remaining Outer / Cross-boundary transitions
    for (size_t i = 0; i < model.transitions.size(); ++i) {
        if (emitted_transitions.count(i))
            continue;
        const auto& trans = model.transitions[i];
        const std::string target_node = (trans.target_is_history || trans.target_is_deep_history)
                                            ? ("__hist_" + trans.target + "__")
                                            : escape_id(trans.target);
        out << "    " << escape_id(trans.source) << " -> " << target_node;
        std::string label = build_label(trans, model);
        std::string comment_val;
        if (trans.kind == TransitionEdgeKind::Internal) {
            comment_val = "internal";
        } else if (trans.kind == TransitionEdgeKind::Local) {
            comment_val = "local";
        }
        if (trans.target_is_deep_history) {
            if (!comment_val.empty()) {
                comment_val += ";";
            }
            comment_val += "deep_history";
        } else if (trans.target_is_history) {
            if (!comment_val.empty()) {
                comment_val += ";";
            }
            comment_val += "history";
        }
        if (!label.empty() || !comment_val.empty()) {
            out << " [";
            if (!label.empty()) {
                out << "label=\"" << escape_label(label) << "\"";
            }
            if (!comment_val.empty()) {
                if (!label.empty())
                    out << ", ";
                out << "comment=\"" << comment_val << "\"";
            }
            out << "]";
        }
        out << ";\n";
    }

    out << "}\n";
    return out.str();
}

}  // namespace fsm::backend::diagram
