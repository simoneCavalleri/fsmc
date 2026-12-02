#include "fsm/ir/ir_simulator.hpp"

#include <algorithm>
#include <deque>
#include <iostream>
#include <sstream>
#include <string_view>
#include <unordered_set>
#include <variant>

#include "fsm/ir/expression.hpp"
#include "ir_simulator_expr.hpp"

namespace fsm::ir {

std::string SimulationReport::to_json() const {
    auto esc = [](std::string_view s) {
        std::string out;
        out.reserve(s.size() + 4);
        for (char c : s) {
            if (c == '\\') {
                out += "\\\\";
            } else if (c == '"') {
                out += "\\\"";
            } else if (c == '\n') {
                out += "\\n";
            } else {
                out.push_back(c);
            }
        }
        return out;
    };
    auto emit_str_array = [&](std::ostringstream& os, const std::vector<std::string>& arr) {
        os << "[";
        for (std::size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) {
                os << ", ";
            }
            os << "\"" << esc(arr[i]) << "\"";
        }
        os << "]";
    };

    std::ostringstream os;
    os << "{\n";
    os << "  \"model\": \"" << esc(model_name) << "\",\n";
    os << "  \"initial_state\": \"" << esc(initial_state) << "\",\n";
    os << "  \"final_state\": \"" << esc(final_state) << "\",\n";
    os << "  \"final_registers\": {";
    bool first_reg = true;
    for (const auto& [k, v] : final_registers) {
        if (!first_reg) {
            os << ", ";
        }
        os << "\"" << esc(k) << "\": " << v;
        first_reg = false;
    }
    os << "},\n";
    os << "  \"steps\": [\n";
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& st = steps[i];
        os << "    {\n";
        os << "      \"step\": " << st.step_index << ",\n";
        os << "      \"from\": \"" << esc(st.from_state) << "\",\n";
        os << "      \"event\": \"" << esc(st.event) << "\",\n";
        os << "      \"to\": \"" << esc(st.to_state) << "\",\n";
        os << "      \"handled\": " << (st.handled ? "true" : "false") << ",\n";
        os << "      \"deferred\": " << (st.deferred ? "true" : "false") << ",\n";
        os << "      \"recalled\": " << (st.recalled ? "true" : "false") << ",\n";
        os << "      \"exited\": ";
        emit_str_array(os, st.exited_states);
        os << ",\n";
        os << "      \"entered\": ";
        emit_str_array(os, st.entered_states);
        os << ",\n";
        os << "      \"actions\": ";
        emit_str_array(os, st.executed_actions);
        if (!st.emitted_events.empty()) {
            os << ",\n      \"emitted_events\": [";
            for (std::size_t ei = 0; ei < st.emitted_events.size(); ++ei) {
                if (ei > 0) {
                    os << ", ";
                }
                const auto& em = st.emitted_events[ei];
                os << "{\"signal\": \"" << esc(em.signal_name) << "\"";
                if (!em.target_port.empty()) {
                    os << ", \"port\": \"" << esc(em.target_port) << "\"";
                }
                if (!em.numeric_args.empty()) {
                    os << ", \"args\": [";
                    for (std::size_t ai = 0; ai < em.numeric_args.size(); ++ai) {
                        if (ai > 0) {
                            os << ", ";
                        }
                        os << em.numeric_args[ai];
                    }
                    os << "]";
                }
                os << "}";
            }
            os << "]";
        }
        os << "\n";
        os << "    }" << (i + 1 < steps.size() ? "," : "") << "\n";
    }
    os << "  ]\n";
    os << "}\n";
    return os.str();
}

SimulationReport IrSimulator::simulate_detailed(const FsmIr& model, const std::string& trace_content, std::ostream& out,
                                                const SimulationOptions& sim_opts) {
    SimulationReport report;
    report.model_name = model.name;

    std::unordered_map<std::string, double> enum_consts;
    for (const auto& td : model.custom_types) {
        if (!td.is_enum()) {
            continue;
        }
        int64_t next_val = 0;
        for (const auto& ev : td.literals) {
            const int64_t v = ev.value.value_or(next_val);
            next_val = v + 1;
            const double val = static_cast<double>(v);
            enum_consts[td.name + "::" + ev.name] = val;
            enum_consts[td.name + "." + ev.name] = val;
            enum_consts.try_emplace(ev.name, val);
        }
    }

    std::unordered_map<std::string, double> env;
    auto init_struct_fields = [&](auto& self, const std::string& prefix, const DataType& dtype,
                                  std::size_t depth) -> void {
        if (depth > 8 || dtype.is_primitive()) {
            return;
        }
        const auto* st_def = model.find_struct(dtype.custom_name());
        if (st_def == nullptr) {
            return;
        }
        for (const auto& f : st_def->fields) {
            const std::string fpath = prefix + "." + f.name;
            if (!f.type.is_primitive() && model.find_struct(f.type.custom_name()) != nullptr) {
                self(self, fpath, f.type, depth + 1);
            } else {
                double fval = 0.0;
                if (!f.default_value.empty()) {
                    if (auto eit = enum_consts.find(f.default_value); eit != enum_consts.end()) {
                        fval = eit->second;
                    } else {
                        try {
                            fval = std::stod(f.default_value);
                        } catch (...) {
                            fval = 0.0;
                        }
                    }
                }
                env[fpath] = fval;
            }
        }
    };
    for (const auto& var : model.variables) {
        if (!var.type.is_primitive() && model.find_struct(var.type.custom_name()) != nullptr) {
            init_struct_fields(init_struct_fields, var.name, var.type, 0);
            continue;
        }
        if (!var.initial_value.empty()) {
            if (auto eit = enum_consts.find(var.initial_value); eit != enum_consts.end()) {
                env[var.name] = eit->second;
                continue;
            }
            auto init_eval_env = enum_consts;
            for (const auto& [k, v] : env) {
                init_eval_env[k] = v;
            }
            auto init_ast = ExpressionAstNode::parse(var.initial_value);
            if (init_ast.kind != ExpressionKind::RawExpression) {
                if (auto v = init_ast.evaluate_numeric(init_eval_env); v.has_value()) {
                    env[var.name] = *v;
                    continue;
                }
            }
            try {
                env[var.name] = std::stod(var.initial_value);
            } catch (...) {
                env[var.name] = 0.0;
            }
        } else {
            env[var.name] = 0.0;
        }
    }

    // Ancestor chain helper: root -> ... -> state
    auto get_ancestors = [&](const std::string& state_name) -> std::vector<std::string> {
        std::vector<std::string> chain;
        std::string cur = state_name;
        std::size_t guard_depth = 0;
        while (!cur.empty() && guard_depth++ < 64) {
            chain.push_back(cur);
            const auto* st = model.find_state(cur);
            if (st == nullptr || st->parent_state.empty()) {
                break;
            }
            cur = st->parent_state;
        }
        std::reverse(chain.begin(), chain.end());
        return chain;
    };

    auto eval_rhs = [&](const std::string& expr_str, const std::unordered_map<std::string, double>& s_env,
                        double& rhs_out) -> bool {
        if (auto it = s_env.find(expr_str); it != s_env.end()) {
            rhs_out = it->second;
            return true;
        }
        if (auto eit = enum_consts.find(expr_str); eit != enum_consts.end()) {
            rhs_out = eit->second;
            return true;
        }
        auto ast = ExpressionAstNode::parse(expr_str);
        if (ast.kind != ExpressionKind::RawExpression) {
            if (!enum_consts.empty()) {
                auto eval_env = enum_consts;
                for (const auto& [k, v] : s_env) {
                    eval_env[k] = v;
                }
                if (auto v = ast.evaluate_numeric(eval_env); v.has_value()) {
                    rhs_out = *v;
                    return true;
                }
            } else if (auto v = ast.evaluate_numeric(s_env); v.has_value()) {
                rhs_out = *v;
                return true;
            }
        }
        try {
            rhs_out = std::stod(expr_str);
            return true;
        } catch (...) {
            return false;
        }
    };

    auto apply_assign_op = [&](const std::string& target_name, AssignmentOp op, double rhs,
                               std::unordered_map<std::string, double>& s_env) {
        if (op == AssignmentOp::Assign) {
            env[target_name] = rhs;
        } else if (op == AssignmentOp::AddAssign) {
            env[target_name] += rhs;
        } else if (op == AssignmentOp::SubAssign) {
            env[target_name] -= rhs;
        } else if (op == AssignmentOp::MulAssign) {
            env[target_name] *= rhs;
        } else if (op == AssignmentOp::DivAssign && rhs != 0.0) {
            env[target_name] /= rhs;
        }
        s_env[target_name] = env[target_name];
    };

    std::deque<SimulatedEvent> internal_raise_queue;
    std::vector<EmittedSignalRecord>* active_emitted_log = nullptr;

    auto is_internal_trigger_signal = [&](const std::string& sig_name) -> bool {
        for (const auto& tr : model.transitions) {
            if (tr.get_trigger_name() == sig_name) {
                return true;
            }
        }
        return false;
    };

    auto apply_action_sig = [&](const ActionSignature& act_sig, std::unordered_map<std::string, double>& s_env,
                                std::vector<std::string>* action_log) {
        if (action_log != nullptr && !act_sig.name.empty()) {
            action_log->push_back(act_sig.name);
        }
        for (const auto& assign : act_sig.assignments) {
            double rhs = 0.0;
            if (eval_rhs(assign.expression, s_env, rhs)) {
                apply_assign_op(assign.target.full_path(), assign.op, rhs, s_env);
            }
        }
        for (const auto& inst : act_sig.instructions) {
            if (const auto* st = std::get_if<StoreOp>(&inst.op)) {
                double rhs = 0.0;
                if (eval_rhs(st->expression, s_env, rhs)) {
                    apply_assign_op(st->target.full_path(), st->op, rhs, s_env);
                }
            } else if (const auto* pw = std::get_if<PortWriteOp>(&inst.op)) {
                double rhs = 0.0;
                if (eval_rhs(pw->expression, s_env, rhs)) {
                    env[pw->port_name] = rhs;
                    s_env[pw->port_name] = rhs;
                }
            } else if (const auto* se = std::get_if<SignalEmitOp>(&inst.op)) {
                std::vector<double> eval_args;
                for (const auto& arg_expr : se->arguments) {
                    double v = 0.0;
                    if (eval_rhs(arg_expr, s_env, v)) {
                        eval_args.push_back(v);
                    }
                }
                const bool has_port = se->target_port.has_value() && !se->target_port->empty();
                if (!has_port && is_internal_trigger_signal(se->signal_name)) {
                    SimulatedEvent raised;
                    raised.name = se->signal_name;
                    if (const auto* sig_def = model.find_signal(se->signal_name)) {
                        for (std::size_t ai = 0; ai < eval_args.size() && ai < sig_def->attributes.size(); ++ai) {
                            raised.numeric_payload[sig_def->attributes[ai].name] = eval_args[ai];
                        }
                    }
                    internal_raise_queue.push_back(std::move(raised));
                } else if (active_emitted_log != nullptr) {
                    active_emitted_log->push_back(
                        EmittedSignalRecord{se->signal_name, se->target_port.value_or(""), std::move(eval_args)});
                }
            }
        }
    };

    // History tables keyed by composite parent state name
    std::unordered_map<std::string, std::string> shallow_history;
    std::unordered_map<std::string, std::string> deep_history;

    auto resolve_entry_target = [&](const std::string& raw_target, bool via_history = false,
                                    bool via_deep_history = false) -> std::string {
        std::string target = raw_target;
        std::size_t depth = 0;
        while (const auto* st = model.find_state(target)) {
            if (++depth > 64) {
                break;
            }
            if (st->kind == StateKind::DeepHistory && !st->parent_state.empty()) {
                if (auto it = deep_history.find(st->parent_state); it != deep_history.end()) {
                    return it->second;
                }
                const auto* parent = model.find_state(st->parent_state);
                if (parent != nullptr) {
                    const std::string& def_sub = !parent->history_default_sub_state.empty()
                                                     ? parent->history_default_sub_state
                                                     : parent->initial_sub_state;
                    if (!def_sub.empty()) {
                        target = def_sub;
                        continue;
                    }
                }
                break;
            }
            if (st->kind == StateKind::ShallowHistory && !st->parent_state.empty()) {
                if (auto it = shallow_history.find(st->parent_state); it != shallow_history.end()) {
                    target = it->second;
                    via_history = false;
                    via_deep_history = false;
                    continue;
                }
                const auto* parent = model.find_state(st->parent_state);
                if (parent != nullptr) {
                    const std::string& def_sub = !parent->history_default_sub_state.empty()
                                                     ? parent->history_default_sub_state
                                                     : parent->initial_sub_state;
                    if (!def_sub.empty()) {
                        target = def_sub;
                        via_history = false;
                        via_deep_history = false;
                        continue;
                    }
                }
                break;
            }
            if (via_deep_history) {
                if (auto it = deep_history.find(st->name); it != deep_history.end()) {
                    return it->second;
                }
            }
            if (via_history) {
                if (auto it = shallow_history.find(st->name); it != shallow_history.end()) {
                    target = it->second;
                    via_history = false;
                    via_deep_history = false;
                    continue;
                }
                if (!st->history_default_sub_state.empty()) {
                    target = st->history_default_sub_state;
                    via_history = false;
                    via_deep_history = false;
                    continue;
                }
            }
            if (!st->initial_sub_state.empty()) {
                target = st->initial_sub_state;
                via_history = false;
                via_deep_history = false;
            } else {
                break;
            }
        }
        return target;
    };

    std::string current_state = model.initial_state;
    if (current_state.empty() && !model.states.empty()) {
        current_state = model.states.front().name;
    }
    current_state = resolve_entry_target(current_state);
    report.initial_state = current_state;

    // Execute initial entry actions along initial ancestor chain
    {
        auto init_env = env;
        for (const auto& s_name : get_ancestors(current_state)) {
            if (const auto* st = model.find_state(s_name)) {
                for (const auto& act : st->entry_actions) {
                    apply_action_sig(act, init_env, nullptr);
                }
            }
        }
    }

    out << "============================================================================\n"
        << " fsmc IR Simulator : " << model.name << "\n"
        << " Initial State     : " << current_state << "\n"
        << "----------------------------------------------------------------------------\n";

    auto is_event_deferred_in_state = [&](const std::string& state_name, const std::string& ev_name) -> bool {
        for (const auto& anc : get_ancestors(state_name)) {
            if (const auto* st = model.find_state(anc)) {
                if (std::find(st->deferred_events.begin(), st->deferred_events.end(), ev_name) !=
                    st->deferred_events.end()) {
                    return true;
                }
            }
        }
        return false;
    };

    std::unordered_map<std::string, std::string> composite_final_child;
    for (const auto& st : model.states) {
        if (!st.parent_state.empty() &&
            (st.kind == StateKind::Final || st.name == "Final" || st.name == (st.parent_state + "_Final"))) {
            composite_final_child[st.parent_state] = st.name;
        }
    }

    std::deque<SimulatedEvent> deferred_queue;
    std::size_t step_counter = 0;
    std::unordered_map<std::string, std::uint64_t> state_elapsed_by_state;
    std::unordered_map<std::string, bool> change_trigger_prev;
    std::unordered_map<std::string, double> latched_in_ports;

    auto is_declared_in_port_key = [&](const std::string& key) -> bool {
        if (const auto* p = model.find_port(key); p != nullptr && p->is_in()) {
            return true;
        }
        const auto dot = key.find('.');
        if (dot != std::string::npos) {
            if (const auto* p = model.find_port(key.substr(0, dot)); p != nullptr && p->is_in()) {
                return true;
            }
        }
        return false;
    };

    auto process_event = [&](const SimulatedEvent& ev, bool is_recalled, bool silent_if_unhandled = false) -> bool {
        const std::size_t step = step_counter++;
        SimulationTraceStep trace_step;
        trace_step.step_index = step;
        trace_step.from_state = current_state;
        trace_step.event = ev.name;
        trace_step.recalled = is_recalled;

        auto step_env = env;
        for (const auto& [k, v] : latched_in_ports) {
            step_env[k] = v;
        }
        for (const auto& [k, v] : ev.numeric_payload) {
            step_env[k] = v;
            step_env["payload." + k] = v;
            step_env["cmd." + k] = v;
            step_env["event." + k] = v;
            if (is_declared_in_port_key(k)) {
                latched_in_ports[k] = v;
            }
        }

        const bool is_time_tick = (ev.name == "tick" || ev.name == "wait" || ev.name == "advance");
        if (is_time_tick) {
            std::uint64_t delta_ms = 0U;
            auto dit = ev.numeric_payload.find("delta_ms");
            if (dit != ev.numeric_payload.end() && dit->second > 0.0) {
                delta_ms = static_cast<std::uint64_t>(dit->second);
            }
            for (const auto& anc : get_ancestors(current_state)) {
                state_elapsed_by_state[anc] += delta_ms;
                if (const auto* st = model.find_state(anc)) {
                    for (const auto& comp : st->orthogonal_components) {
                        state_elapsed_by_state["__ortho:" + comp] += delta_ms;
                    }
                    if (st->do_activity_action.has_value() && (!st->do_activity_action->assignments.empty() ||
                                                               !st->do_activity_action->instructions.empty())) {
                        apply_action_sig(*st->do_activity_action, step_env, &trace_step.executed_actions);
                    }
                    if (st->time_invariant.has_value() && !st->time_invariant->empty()) {
                        const std::uint64_t lim = st->time_invariant->duration_in_ms();
                        const std::uint64_t elapsed = state_elapsed_by_state[anc];
                        const bool violated =
                            (st->time_invariant->op == TimeInvariantOp::LessThan) ? (elapsed >= lim) : (elapsed > lim);
                        if (violated) {
                            out << "[INVARIANT VIOLATION] State '" << anc << "' exceeded time invariant ("
                                << st->time_invariant->to_string() << ", elapsed=" << elapsed << "ms)\n";
                        }
                    }
                }
            }
        }

        // 1. Safe payload rejection check against SignalDefinition::validators
        if (const auto* sig = model.find_signal(ev.name)) {
            bool payload_valid = true;
            for (const auto& val_expr : sig->validators) {
                bool sym = false;
                if (!simulator_detail::eval_numeric_predicate(val_expr, step_env, sym, &model,
                                                              sim_opts.strict_guards)) {
                    payload_valid = false;
                    break;
                }
            }
            if (!payload_valid) {
                out << "[STEP " << step << "] " << current_state << " --(" << ev.name
                    << ")--> [REJECTED: invalid signal payload]\n";
                trace_step.to_state = current_state;
                for (const auto& [k, v] : env) {
                    trace_step.registers_snapshot[k] = v;
                }
                report.steps.push_back(std::move(trace_step));
                return false;
            }
        }

        // 2. Match transition along active state hierarchy (leaf-to-root)
        const TransitionEdge* matched = nullptr;
        bool used_symbolic_guard = false;
        std::string probe = current_state;
        while (!probe.empty() && matched == nullptr) {
            const TransitionEdge* else_fallback = nullptr;
            for (const auto& tr : model.transitions) {
                if (tr.source != probe) {
                    continue;
                }
                if (is_time_tick) {
                    if (const auto* tt = std::get_if<TimeTrigger>(&tr.trigger)) {
                        std::uint64_t eff_elapsed = state_elapsed_by_state[probe];
                        if (const auto* src_st = model.find_state(tr.source);
                            src_st != nullptr && !src_st->orthogonal_components.empty()) {
                            const auto* dst_st = model.find_state(tr.target);
                            for (const auto& comp : src_st->orthogonal_components) {
                                const bool still_in_dst =
                                    dst_st != nullptr && std::find(dst_st->orthogonal_components.begin(),
                                                                   dst_st->orthogonal_components.end(),
                                                                   comp) != dst_st->orthogonal_components.end();
                                if (!still_in_dst) {
                                    eff_elapsed = state_elapsed_by_state["__ortho:" + comp];
                                    break;
                                }
                            }
                        }
                        if (eff_elapsed < tt->duration_in_ms()) {
                            continue;
                        }
                    } else if (const auto* ct = std::get_if<ChangeTrigger>(&tr.trigger)) {
                        bool ct_sym = false;
                        const bool cur_val = simulator_detail::eval_numeric_predicate(
                            ct->raw_expression, step_env, ct_sym, &model, /*strict_fail_closed=*/true);
                        const std::string ct_key = probe + ":" + ct->raw_expression;
                        const bool prev_val = change_trigger_prev[ct_key];
                        change_trigger_prev[ct_key] = cur_val;
                        const bool edge_fired = ct->active_on_true ? (!prev_val && cur_val) : (prev_val && !cur_val);
                        if (!edge_fired) {
                            continue;
                        }
                    } else if (std::holds_alternative<AnonymousTrigger>(tr.trigger) && tr.guard.has_value() &&
                               tr.guard->find("__change_") != std::string::npos) {
                        // SampledChangeTriggerPass lowers ChangeTrigger to a guarded AnonymousTrigger;
                        // allow evaluation on every time tick via the guard evaluator below.
                    } else {
                        continue;
                    }
                } else if (ev.name == "anonymous_event") {
                    const bool is_anon_edge =
                        (tr.event.empty() && std::holds_alternative<AnonymousTrigger>(tr.trigger)) ||
                        tr.get_trigger_name() == "anonymous_event";
                    if (!is_anon_edge) {
                        continue;
                    }
                    if (auto fit = composite_final_child.find(tr.source);
                        fit != composite_final_child.end() && current_state != fit->second) {
                        continue;
                    }
                } else if (tr.get_trigger_name() != ev.name) {
                    continue;
                }
                const std::string raw_guard = tr.guard.value_or("");
                if (raw_guard == "else" || raw_guard == "otherwise" || raw_guard == "default") {
                    if (else_fallback == nullptr) {
                        else_fallback = &tr;
                    }
                    continue;
                }
                bool sym = false;
                const bool is_sampled_change_guard = (raw_guard.find("__change_") != std::string::npos);
                auto resolve_guard_atom = [&](const std::string& expr) -> bool {
                    bool atom_sym = false;
                    const bool fail_closed = sim_opts.strict_guards || is_sampled_change_guard;
                    bool ok = simulator_detail::eval_numeric_predicate(expr, step_env, atom_sym, &model, fail_closed);
                    if (atom_sym) {
                        sym = true;
                    }
                    return ok;
                };
                auto eval_guard_ast = [&](auto& self, const GuardAstNode& node) -> bool {
                    if (node.op == GuardOp::None) {
                        return resolve_guard_atom(node.expression);
                    }
                    if (node.op == GuardOp::Not && node.children.size() == 1) {
                        return !self(self, node.children[0]);
                    }
                    if (node.op == GuardOp::And && !node.children.empty()) {
                        for (const auto& ch : node.children) {
                            if (!self(self, ch)) {
                                return false;
                            }
                        }
                        return true;
                    }
                    if (node.op == GuardOp::Or && !node.children.empty()) {
                        for (const auto& ch : node.children) {
                            if (self(self, ch)) {
                                return true;
                            }
                        }
                        return false;
                    }
                    return resolve_guard_atom(node.expression);
                };
                if (const auto* st_trig = std::get_if<SignalTrigger>(&tr.trigger)) {
                    if (!st_trig->payload_binding.empty()) {
                        for (const auto& [k, v] : ev.numeric_payload) {
                            step_env[st_trig->payload_binding + "." + k] = v;
                        }
                    }
                }
                bool guard_passed = false;
                if (tr.guard_ast.has_value() && tr.guard_ast->op != GuardOp::None) {
                    guard_passed = eval_guard_ast(eval_guard_ast, *tr.guard_ast);
                } else {
                    guard_passed = resolve_guard_atom(raw_guard);
                }
                if (guard_passed) {
                    matched = &tr;
                    used_symbolic_guard = sym;
                    break;
                }
            }
            if (matched == nullptr && else_fallback != nullptr) {
                matched = else_fallback;
                used_symbolic_guard = false;
            }
            if (matched == nullptr) {
                const auto* st = model.find_state(probe);
                probe = (st != nullptr) ? st->parent_state : "";
            }
        }

        if (matched == nullptr) {
            if (!is_recalled && is_event_deferred_in_state(current_state, ev.name)) {
                deferred_queue.push_back(ev);
                out << "[STEP " << step << "] " << current_state << " --(" << ev.name << ")--> [DEFERRED]\n";
                trace_step.deferred = true;
            } else if (silent_if_unhandled) {
                --step_counter;
                return false;
            } else {
                out << "[STEP " << step << "] " << current_state << " --(" << ev.name << ")--> [UNHANDLED]\n";
            }
            trace_step.to_state = current_state;
            for (const auto& [k, v] : env) {
                trace_step.registers_snapshot[k] = v;
            }
            report.steps.push_back(std::move(trace_step));
            return false;
        }

        trace_step.handled = true;
        trace_step.used_symbolic_guard = used_symbolic_guard;
        active_emitted_log = &trace_step.emitted_events;

        const bool is_internal = (matched->kind == TransitionEdgeKind::Internal);
        const bool via_hist = matched->target_is_history || matched->target_is_deep_history;
        const bool via_deep = matched->target_is_deep_history;
        std::string next_state =
            is_internal ? current_state : resolve_entry_target(matched->target, via_hist, via_deep);
        bool periodic_timer_rearmed = false;
        if (const auto* tt = std::get_if<TimeTrigger>(&matched->trigger)) {
            if ((tt->periodic || tt->kind == TimeTriggerKind::Every) && tt->duration_in_ms() > 0U &&
                state_elapsed_by_state[matched->source] >= tt->duration_in_ms()) {
                state_elapsed_by_state[matched->source] -= tt->duration_in_ms();
                periodic_timer_rearmed = true;
            }
        }

        if (is_internal) {
            if (matched->condition_action.has_value()) {
                apply_action_sig(*matched->condition_action, step_env, &trace_step.executed_actions);
            }
            if (matched->transition_action.has_value()) {
                apply_action_sig(*matched->transition_action, step_env, &trace_step.executed_actions);
            }
        } else {
            // Compute LCA between current_state and next_state per OMG UML 2.5.1 §14.2.3.8
            const auto src_chain = get_ancestors(current_state);
            const auto dst_chain = get_ancestors(next_state);
            std::size_t lca_len = 0;
            const bool is_self = (current_state == next_state);
            const bool is_local = (matched->kind == TransitionEdgeKind::Local);
            if (!is_self) {
                while (lca_len < src_chain.size() && lca_len < dst_chain.size() &&
                       src_chain[lca_len] == dst_chain[lca_len]) {
                    ++lca_len;
                }
            } else if (src_chain.size() > 1) {
                lca_len = src_chain.size() - 1;
            }
            // For External transitions originating from an enclosing composite state (matched->source),
            // UML 2.5.1 mandates exiting and re-entering matched->source itself; for Local transitions,
            // matched->source remains active (not exited/re-entered).
            if (!is_local) {
                for (std::size_t idx = 0; idx < lca_len; ++idx) {
                    if (src_chain[idx] == matched->source) {
                        lca_len = idx;
                        break;
                    }
                }
            }

            const std::unordered_set<std::string> skip_exit(matched->skip_exit_actions.begin(),
                                                            matched->skip_exit_actions.end());
            const std::unordered_set<std::string> skip_entry(matched->skip_entry_actions.begin(),
                                                             matched->skip_entry_actions.end());

            // Record shallow and deep history and reset residence timers for exited states only
            for (std::size_t idx = src_chain.size(); idx > lca_len; --idx) {
                const std::string& exiting = src_chain[idx - 1];
                if (const auto* ex_st = model.find_state(exiting);
                    ex_st != nullptr && !ex_st->orthogonal_components.empty() && ex_st->time_invariant.has_value() &&
                    !ex_st->time_invariant->empty()) {
                    if (const auto* nx_st = model.find_state(next_state);
                        nx_st != nullptr && !nx_st->orthogonal_components.empty() &&
                        nx_st->parent_state == ex_st->parent_state && nx_st->time_invariant.has_value() &&
                        !nx_st->time_invariant->empty() &&
                        nx_st->time_invariant->duration_in_ms() == ex_st->time_invariant->duration_in_ms()) {
                        state_elapsed_by_state[next_state] = state_elapsed_by_state[exiting];
                    }
                }
                if (!(periodic_timer_rearmed && exiting == matched->source)) {
                    state_elapsed_by_state[exiting] = 0U;
                }
                if (idx >= 2) {
                    shallow_history[src_chain[idx - 2]] = exiting;
                }
                deep_history[exiting] = current_state;
                if (idx >= 2) {
                    deep_history[src_chain[idx - 2]] = current_state;
                }
                trace_step.exited_states.push_back(exiting);
                if (const auto* st = model.find_state(exiting)) {
                    if (!st->orthogonal_components.empty()) {
                        const auto* dst_leaf = model.find_state(next_state);
                        for (const auto& comp : st->orthogonal_components) {
                            const bool still_in_dst =
                                dst_leaf != nullptr && std::find(dst_leaf->orthogonal_components.begin(),
                                                                 dst_leaf->orthogonal_components.end(),
                                                                 comp) != dst_leaf->orthogonal_components.end();
                            if (!still_in_dst) {
                                state_elapsed_by_state["__ortho:" + comp] = 0U;
                            }
                        }
                    }
                    for (const auto& act : st->exit_actions) {
                        if (!act.name.empty() && skip_exit.count(act.name) != 0U) {
                            continue;
                        }
                        apply_action_sig(act, step_env, &trace_step.executed_actions);
                    }
                }
            }

            // Transition actions
            if (matched->condition_action.has_value()) {
                apply_action_sig(*matched->condition_action, step_env, &trace_step.executed_actions);
            }
            if (matched->transition_action.has_value()) {
                apply_action_sig(*matched->transition_action, step_env, &trace_step.executed_actions);
            }

            // Enter target states top-down from LCA
            for (std::size_t idx = lca_len; idx < dst_chain.size(); ++idx) {
                const std::string& entering = dst_chain[idx];
                trace_step.entered_states.push_back(entering);
                if (const auto* st = model.find_state(entering)) {
                    for (const auto& act : st->entry_actions) {
                        if (!act.name.empty() && skip_entry.count(act.name) != 0U) {
                            continue;
                        }
                        apply_action_sig(act, step_env, &trace_step.executed_actions);
                    }
                    if (st->do_activity.has_value() && !st->do_activity->empty()) {
                        trace_step.executed_actions.push_back(*st->do_activity);
                    }
                }
            }
        }

        out << "[STEP " << step << "] " << current_state << " --(" << ev.name;
        if (!ev.numeric_payload.empty()) {
            out << " {";
            bool first = true;
            for (const auto& [k, v] : ev.numeric_payload) {
                if (!first) {
                    out << ", ";
                }
                out << k << "=" << v;
                first = false;
            }
            out << "}";
        }
        out << ")--> " << next_state;
        if (is_recalled) {
            out << " [recalled]";
        }
        if (used_symbolic_guard) {
            out << " [symbolic-guard]";
        }
        out << "\n";

        active_emitted_log = nullptr;
        const bool state_changed = (next_state != current_state);
        current_state = std::move(next_state);
        trace_step.to_state = current_state;
        for (const auto& [k, v] : env) {
            trace_step.registers_snapshot[k] = v;
        }
        report.steps.push_back(std::move(trace_step));
        return state_changed;
    };

    auto has_eventless_completion = [&]() -> bool {
        std::string probe = current_state;
        std::size_t depth = 0;
        while (!probe.empty() && depth++ < 64) {
            for (const auto& tr : model.transitions) {
                if (tr.source == probe && tr.event.empty() && std::holds_alternative<AnonymousTrigger>(tr.trigger)) {
                    if (auto fit = composite_final_child.find(tr.source);
                        fit != composite_final_child.end() && current_state != fit->second) {
                        continue;
                    }
                    return true;
                }
            }
            const auto* st = model.find_state(probe);
            probe = (st != nullptr) ? st->parent_state : "";
        }
        return false;
    };

    // OMG UML 2.5.1 §14.2.3.5: If the initial state is a Choice pseudostate (`[*] --> Choice`),
    // immediately resolve outgoing guarded/else branches before processing trace events.
    for (std::size_t hops = 0; hops < 8U; ++hops) {
        const auto* cur_st = model.find_state(current_state);
        const bool is_choice =
            (cur_st != nullptr && cur_st->kind == StateKind::Choice) || model.is_choice_node(current_state);
        if (!is_choice) {
            break;
        }
        SimulatedEvent anon;
        anon.name = "anonymous_event";
        if (!process_event(anon, false)) {
            break;
        }
    }

    auto events = simulator_detail::parse_trace_input(trace_content);
    for (const auto& ev : events) {
        bool changed = process_event(ev, false);
        // Drain internal run-to-completion raised signals and eventless completion/sampled-change transitions
        bool check_completions = changed || !ev.numeric_payload.empty() || !ev.string_payload.empty();
        std::size_t completion_budget = 64;
        while ((!internal_raise_queue.empty() || (check_completions && has_eventless_completion())) &&
               completion_budget-- > 0) {
            if (!internal_raise_queue.empty()) {
                SimulatedEvent raised = std::move(internal_raise_queue.front());
                internal_raise_queue.pop_front();
                if (process_event(raised, false)) {
                    changed = true;
                    check_completions = true;
                }
                continue;
            }
            SimulatedEvent comp;
            comp.name = "anonymous_event";
            comp.numeric_payload = ev.numeric_payload;
            if (!process_event(comp, false, true)) {
                check_completions = false;
                break;
            }
            changed = true;
        }
        // Recall deferred events whenever state changes (bounded to prevent infinite loops)
        std::size_t recall_budget = 64;
        while (changed && !deferred_queue.empty() && recall_budget-- > 0) {
            changed = false;
            std::size_t q_size = deferred_queue.size();
            for (std::size_t i = 0; i < q_size; ++i) {
                SimulatedEvent dev = std::move(deferred_queue.front());
                deferred_queue.pop_front();
                if (is_event_deferred_in_state(current_state, dev.name)) {
                    deferred_queue.push_back(std::move(dev));
                } else {
                    if (process_event(dev, true)) {
                        changed = true;
                        break;
                    }
                }
            }
        }
    }

    report.final_state = current_state;
    for (const auto& [k, v] : env) {
        report.final_registers[k] = v;
    }

    out << "----------------------------------------------------------------------------\n"
        << " Final State       : " << current_state << "\n"
        << "============================================================================\n";
    return report;
}

std::string IrSimulator::simulate_trace(const FsmIr& model, const std::string& trace_content, std::ostream& out) {
    return simulate_detailed(model, trace_content, out).final_state;
}

}  // namespace fsm::ir
