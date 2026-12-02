#include "fsm/middleend/analysis/efsm_interval_analysis.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <queue>
#include <regex>
#include <sstream>
#include <unordered_set>

#include "fsm/ir/numeric_parse.hpp"

namespace fsm::middleend::analysis {

using namespace fsm::ir;
using namespace fsm::diagnostic;

namespace {

thread_local const FsmIr* g_active_ir = nullptr;

struct ScopedActiveIr {
    const FsmIr* prev;
    explicit ScopedActiveIr(const FsmIr* ir) noexcept : prev(g_active_ir) { g_active_ir = ir; }
    ~ScopedActiveIr() noexcept { g_active_ir = prev; }
};

bool has_top_level_or(std::string_view expr) noexcept {
    int paren_depth = 0;
    for (size_t i = 0; i < expr.size(); ++i) {
        if (expr[i] == '(') {
            paren_depth++;
        } else if (expr[i] == ')') {
            if (paren_depth > 0) {
                paren_depth--;
            }
        } else if (paren_depth == 0 && i + 1 < expr.size() && expr[i] == '|' && expr[i + 1] == '|') {
            return true;
        }
    }
    return false;
}

bool is_integer_symbol_in_ir(const FsmIr* ir, std::string_view var_name) {
    if (ir == nullptr || var_name.empty()) {
        return false;
    }
    std::string clean = EFSMIntervalAnalyzer::strip_qualifier(std::string(var_name));
    if (const auto* v = ir->find_variable(clean); v != nullptr) {
        return v->type.is_integer() || (!v->type.is_primitive() && ir->find_enum(v->type.custom_name()) != nullptr);
    }
    if (const auto* p = ir->find_port(clean); p != nullptr) {
        return p->type.is_integer() || (!p->type.is_primitive() && ir->find_enum(p->type.custom_name()) != nullptr);
    }
    for (const auto& sig : ir->signals) {
        for (const auto& attr : sig.attributes) {
            if (attr.name == clean) {
                return attr.type.is_integer() ||
                       (!attr.type.is_primitive() && ir->find_enum(attr.type.custom_name()) != nullptr);
            }
        }
    }
    return false;
}

std::optional<double> resolve_enum_literal_value(const FsmIr* ir, std::string_view tok) {
    if (ir == nullptr || tok.empty()) {
        return std::nullopt;
    }
    while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.front())) != 0) {
        tok.remove_prefix(1);
    }
    while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.back())) != 0) {
        tok.remove_suffix(1);
    }
    if (tok.empty()) {
        return std::nullopt;
    }
    std::string_view enum_part;
    std::string_view lit_part;
    if (auto sep = tok.find("::"); sep != std::string_view::npos) {
        enum_part = tok.substr(0, sep);
        lit_part = tok.substr(sep + 2);
    } else if (auto dot = tok.find('.'); dot != std::string_view::npos) {
        enum_part = tok.substr(0, dot);
        lit_part = tok.substr(dot + 1);
    } else {
        lit_part = tok;
    }
    for (const auto& td : ir->custom_types) {
        if (!td.is_enum()) {
            continue;
        }
        if (!enum_part.empty() && td.name != enum_part) {
            continue;
        }
        int64_t next_val = 0;
        for (const auto& ev : td.literals) {
            const int64_t v = ev.value.value_or(next_val);
            next_val = v + 1;
            if (ev.name == lit_part) {
                return static_cast<double>(v);
            }
        }
    }
    return std::nullopt;
}

using StateEnv = std::unordered_map<std::string, Interval>;

std::optional<Interval> eval_expr_interval(const ExpressionAstNode& node, const StateEnv& env) {
    switch (node.kind) {
        case ExpressionKind::IntegerLiteral:
            if (std::holds_alternative<int64_t>(node.value)) {
                double v = static_cast<double>(std::get<int64_t>(node.value));
                return Interval(v, v);
            }
            return std::nullopt;
        case ExpressionKind::FloatLiteral:
            if (std::holds_alternative<double>(node.value)) {
                double v = std::get<double>(node.value);
                return Interval(v, v);
            }
            return std::nullopt;
        case ExpressionKind::BooleanLiteral:
            if (std::holds_alternative<bool>(node.value)) {
                double v = std::get<bool>(node.value) ? 1.0 : 0.0;
                return Interval(v, v);
            }
            return std::nullopt;
        case ExpressionKind::EnumLiteral: {
            if (auto ev = resolve_enum_literal_value(g_active_ir, node.symbol); ev.has_value()) {
                return Interval(*ev, *ev);
            }
            return std::nullopt;
        }
        case ExpressionKind::VariableRef:
        case ExpressionKind::PortRef:
        case ExpressionKind::EventParamRef: {
            if (auto it = env.find(node.symbol); it != env.end()) {
                return it->second;
            }
            std::string stripped = EFSMIntervalAnalyzer::strip_qualifier(node.symbol);
            if (auto it = env.find(stripped); it != env.end()) {
                return it->second;
            }
            if (auto it = env.find("payload." + stripped); it != env.end()) {
                return it->second;
            }
            if (auto ev = resolve_enum_literal_value(g_active_ir, node.symbol); ev.has_value()) {
                return Interval(*ev, *ev);
            }
            return std::nullopt;
        }
        case ExpressionKind::UnaryOp: {
            if (node.op == ExpressionOp::Negate && !node.children.empty()) {
                auto child_iv = eval_expr_interval(node.children[0], env);
                if (child_iv.has_value()) {
                    return child_iv->mul(-1.0);
                }
            }
            return std::nullopt;
        }
        case ExpressionKind::BinaryOp: {
            if (node.children.size() < 2) {
                return std::nullopt;
            }
            auto lhs_iv = eval_expr_interval(node.children[0], env);
            auto rhs_iv = eval_expr_interval(node.children[1], env);
            if (!lhs_iv.has_value() || !rhs_iv.has_value()) {
                return std::nullopt;
            }
            switch (node.op) {
                case ExpressionOp::Add:
                    return lhs_iv->add(*rhs_iv);
                case ExpressionOp::Subtract:
                    return lhs_iv->sub(*rhs_iv);
                case ExpressionOp::Multiply:
                    return lhs_iv->mul(*rhs_iv);
                case ExpressionOp::Divide:
                    if (!rhs_iv->is_empty() && std::isfinite(rhs_iv->lo) && std::isfinite(rhs_iv->hi) &&
                        std::abs(rhs_iv->lo - rhs_iv->hi) < 1e-9 && rhs_iv->lo != 0.0) {
                        return lhs_iv->div(rhs_iv->lo);
                    }
                    return std::nullopt;
                default:
                    return std::nullopt;
            }
        }
        default:
            return std::nullopt;
    }
}

}  // namespace

std::string Interval::to_string() const {
    if (is_empty())
        return "[empty]";
    std::ostringstream oss;
    oss << "[";
    if (std::isinf(lo) && lo < 0) {
        oss << "-inf";
    } else {
        oss << lo;
    }
    oss << ", ";
    if (std::isinf(hi) && hi > 0) {
        oss << "+inf";
    } else {
        oss << hi;
    }
    oss << "]";
    return oss.str();
}

std::unordered_map<std::string, std::unordered_map<std::string, Interval>>
EFSMIntervalAnalyzer::compute_state_intervals() {
    ScopedActiveIr active_ir_guard(&ir_);
    std::unordered_map<std::string, std::unordered_map<std::string, Interval>> state_envs;

    if (ir_.variables.empty() && ir_.ports.empty()) {
        return state_envs;
    }

    // 1. Initialize environment for initial state
    std::unordered_map<std::string, Interval> init_env;

    for (const auto& var : ir_.variables) {
        if (var.initial_value == "true" || var.initial_value == "TRUE") {
            init_env[var.name] = Interval(1.0, 1.0);
        } else if (var.initial_value == "false" || var.initial_value == "FALSE") {
            init_env[var.name] = Interval(0.0, 0.0);
        } else if (auto val = parse_double(var.initial_value); val.has_value()) {
            init_env[var.name] = Interval(*val, *val);
        } else if (auto ev = resolve_enum_literal_value(&ir_, var.initial_value); ev.has_value()) {
            init_env[var.name] = Interval(*ev, *ev);
        } else if (var.type.is_boolean() && var.initial_value.empty()) {
            init_env[var.name] = Interval(0.0, 0.0);
        } else {
            init_env[var.name] = Interval();
        }
    }

    for (const auto& port : ir_.ports) {
        if (port.default_value == "true" || port.default_value == "TRUE") {
            init_env[port.name] = Interval(1.0, 1.0);
            continue;
        }
        if (port.default_value == "false" || port.default_value == "FALSE") {
            init_env[port.name] = Interval(0.0, 0.0);
            continue;
        }
        if (auto val = parse_double(port.default_value); val.has_value()) {
            init_env[port.name] = Interval(*val, *val);
            continue;
        }
        if (auto ev = resolve_enum_literal_value(&ir_, port.default_value); ev.has_value()) {
            init_env[port.name] = Interval(*ev, *ev);
            continue;
        }
        if (port.min_value.has_value() || port.max_value.has_value()) {
            double lo = port.min_value.value_or(-std::numeric_limits<double>::infinity());
            double hi = port.max_value.value_or(std::numeric_limits<double>::infinity());
            init_env[port.name] = Interval(lo, hi);
        } else if (port.type.is_boolean()) {
            init_env[port.name] = Interval(0.0, 1.0);
        } else {
            init_env[port.name] = Interval();
        }
    }

    std::string root =
        ir_.initial_state.empty() ? (ir_.states.empty() ? "" : ir_.states.front().name) : ir_.initial_state;
    if (root.empty()) {
        return state_envs;
    }

    state_envs[root] = init_env;

    // 2. Fixed-point iteration with worklist
    std::queue<std::string> worklist;
    std::unordered_set<std::string> in_worklist;
    std::unordered_map<std::string, std::size_t> state_visits;
    worklist.push(root);
    in_worklist.insert(root);

    std::size_t iterations = 0;
    constexpr std::size_t kMaxIterations = 200;

    while (!worklist.empty() && iterations++ < kMaxIterations) {
        std::string curr_state = worklist.front();
        worklist.pop();
        in_worklist.erase(curr_state);
        state_visits[curr_state]++;

        // Apply state entry_actions to stored state_envs[curr_state] before evaluating outgoing transitions
        auto& stored_env = state_envs[curr_state];
        auto apply_action_sig = [&](std::unordered_map<std::string, Interval>& env, const ActionSignature& act) {
            for (const auto& assign : act.assignments) {
                apply_assignment(env, assign);
            }
            if (act.assignments.empty()) {
                for (const auto& inst : act.instructions) {
                    if (const auto* st = std::get_if<StoreOp>(&inst.op)) {
                        ActionAssignment a(st->target, st->expression, st->op);
                        apply_assignment(env, a);
                    }
                }
            }
        };
        if (const auto* curr_node = ir_.find_state(curr_state)) {
            for (const auto& entry_act : curr_node->entry_actions) {
                apply_action_sig(stored_env, entry_act);
            }
            // Account for periodic do_activity_action on the state and its composite ancestors (0, 1, or N ticks)
            std::vector<const ActionSignature*> active_do_acts;
            std::unordered_set<std::string> visited_anc;
            for (const StateNode* anc = curr_node; anc != nullptr && visited_anc.insert(anc->name).second;
                 anc = anc->parent_state.empty() ? nullptr : ir_.find_state(anc->parent_state)) {
                if (anc->do_activity_action.has_value() &&
                    (!anc->do_activity_action->assignments.empty() || !anc->do_activity_action->instructions.empty())) {
                    active_do_acts.push_back(&*anc->do_activity_action);
                }
            }
            for (const auto* do_act : active_do_acts) {
                auto step1_env = stored_env;
                apply_action_sig(step1_env, *do_act);
                auto joined_env = stored_env;
                for (const auto& [k, iv] : step1_env) {
                    auto it_j = joined_env.find(k);
                    joined_env[k] = (it_j == joined_env.end()) ? iv : it_j->second.join_with(iv);
                }
                auto step2_env = joined_env;
                apply_action_sig(step2_env, *do_act);
                for (const auto& [k, iv2] : step2_env) {
                    auto it_j = joined_env.find(k);
                    if (it_j == joined_env.end()) {
                        joined_env[k] = iv2;
                    } else if (iv2 != it_j->second) {
                        joined_env[k] = it_j->second.widen_with(iv2);
                    }
                }
                stored_env = std::move(joined_env);
            }
        }
        const auto curr_env = stored_env;

        auto merge_env_into_state = [&](const std::string& target_state,
                                        const std::unordered_map<std::string, Interval>& src_env,
                                        const std::unordered_set<std::string>& skip_keys) {
            auto& target_env = state_envs[target_state];
            bool changed = false;
            bool apply_widening = (state_visits[target_state] >= 3);

            for (const auto& [var_name, interval] : src_env) {
                if (skip_keys.count(var_name) > 0) {
                    continue;
                }
                auto it_tgt = target_env.find(var_name);
                if (it_tgt == target_env.end()) {
                    target_env[var_name] = interval;
                    changed = true;
                } else {
                    auto merged =
                        apply_widening ? it_tgt->second.widen_with(interval) : it_tgt->second.join_with(interval);
                    if (merged != it_tgt->second) {
                        it_tgt->second = merged;
                        changed = true;
                    }
                }
            }

            if (changed && in_worklist.count(target_state) == 0) {
                worklist.push(target_state);
                in_worklist.insert(target_state);
            }
        };

        // Propagate environment along composite hierarchy (entry into initial substate / orthogonal regions, exit to
        // parent group)
        if (const auto* curr_node = ir_.find_state(curr_state)) {
            if (curr_node->is_composite && !curr_node->initial_sub_state.empty()) {
                const auto* init_st = ir_.find_state(curr_node->initial_sub_state);
                merge_env_into_state(init_st != nullptr ? init_st->name : curr_node->initial_sub_state, curr_env, {});
            }
            for (const auto& reg : curr_node->orthogonal_regions) {
                if (!reg.initial_state_id.empty()) {
                    const auto* init_st = ir_.find_state(reg.initial_state_id);
                    merge_env_into_state(init_st != nullptr ? init_st->name : reg.initial_state_id, curr_env, {});
                }
                const std::string& reg_key = !reg.name.empty() ? reg.name : reg.id;
                if (!reg_key.empty()) {
                    if (const auto* reg_st = ir_.find_state(reg_key)) {
                        merge_env_into_state(reg_st->name, curr_env, {});
                    }
                }
            }
            if (!curr_node->parent_state.empty()) {
                const auto* parent_st = ir_.find_state(curr_node->parent_state);
                merge_env_into_state(parent_st != nullptr ? parent_st->name : curr_node->parent_state, curr_env, {});
            }
        }

        // Inspect all outgoing transitions from curr_state
        for (const auto& t : ir_.transitions) {
            if (t.source != curr_state) {
                continue;
            }

            // Propagate variable and port assignments across the transition
            if (t.guard.has_value() && is_guard_unsatisfiable(*t.guard, curr_env)) {
                continue;
            }
            auto next_env = curr_env;
            if (t.guard.has_value() && !t.guard->empty() && *t.guard != "else" && *t.guard != "default" &&
                *t.guard != "otherwise") {
                std::string g_str = ir_.resolve_guard_expression(*t.guard);
                if (!has_top_level_or(g_str)) {
                    for (auto& [var_name, iv] : next_env) {
                        if (auto g_bound = parse_guard_domain(g_str, var_name);
                            g_bound.has_value() && !g_bound->is_empty()) {
                            auto narrowed = iv.intersect_with(*g_bound);
                            if (!narrowed.is_empty()) {
                                iv = narrowed;
                            }
                        }
                    }
                }
            }
            std::unordered_set<std::string> ephemeral_payload_keys;
            if (const auto* sig_trig = std::get_if<SignalTrigger>(&t.trigger)) {
                if (const auto* sig_def = ir_.find_signal(sig_trig->signal_name); sig_def != nullptr) {
                    for (const auto& attr : sig_def->attributes) {
                        Interval attr_iv;
                        for (const auto& val_expr : sig_def->validators) {
                            if (auto bound = parse_guard_domain(val_expr, attr.name); bound.has_value()) {
                                attr_iv = attr_iv.intersect_with(*bound);
                            }
                        }
                        if (t.guard.has_value()) {
                            if (auto g_bound = parse_guard_domain(*t.guard, attr.name); g_bound.has_value()) {
                                attr_iv = attr_iv.intersect_with(*g_bound);
                            }
                        }
                        for (const std::string& pfx : {std::string("payload."), std::string("cmd."),
                                                       std::string("event."), std::string("ev.")}) {
                            std::string k = pfx + attr.name;
                            next_env[k] = attr_iv;
                            ephemeral_payload_keys.insert(k);
                        }
                        if (!sig_trig->payload_binding.empty()) {
                            std::string k = sig_trig->payload_binding + "." + attr.name;
                            next_env[k] = attr_iv;
                            ephemeral_payload_keys.insert(k);
                        }
                    }
                }
            }

            auto process_action_assignments = [&](const std::optional<ActionSignature>& act_opt) {
                if (!act_opt.has_value())
                    return;
                for (const auto& assign : act_opt->assignments) {
                    apply_assignment(next_env, assign);
                }
                if (act_opt->assignments.empty()) {
                    for (const auto& inst : act_opt->instructions) {
                        if (const auto* st = std::get_if<StoreOp>(&inst.op)) {
                            ActionAssignment a(st->target, st->expression, st->op);
                            apply_assignment(next_env, a);
                        }
                    }
                }
            };
            if (t.kind != TransitionEdgeKind::Internal) {
                if (const auto* src_node = ir_.find_state(t.source)) {
                    for (const auto& exit_act : src_node->exit_actions) {
                        apply_action_sig(next_env, exit_act);
                    }
                }
            }
            process_action_assignments(t.condition_action);
            process_action_assignments(t.transition_action);

            // Merge into target state environment (excluding ephemeral transition-local payload bindings)
            merge_env_into_state(t.target, next_env, ephemeral_payload_keys);
        }
    }

    return state_envs;
}

bool EFSMIntervalAnalyzer::is_guard_unsatisfiable(std::string_view guard_expr,
                                                  const std::unordered_map<std::string, Interval>& state_env) const {
    ScopedActiveIr active_ir_guard(&ir_);
    std::string g_str = ir_.resolve_guard_expression(guard_expr);
    auto trim_sv = [](std::string_view sv) -> std::string_view {
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
            sv.remove_prefix(1);
        }
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
            sv.remove_suffix(1);
        }
        return sv;
    };
    std::string_view trimmed = trim_sv(g_str);
    while (trimmed.size() >= 2 && trimmed.front() == '(' && trimmed.back() == ')') {
        int depth = 0;
        bool wraps_all = true;
        for (size_t i = 0; i + 1 < trimmed.size(); ++i) {
            if (trimmed[i] == '(') {
                ++depth;
            } else if (trimmed[i] == ')') {
                --depth;
                if (depth == 0) {
                    wraps_all = false;
                    break;
                }
            }
        }
        if (!wraps_all) {
            break;
        }
        trimmed = trim_sv(trimmed.substr(1, trimmed.size() - 2));
    }
    g_str = std::string(trimmed);
    if (g_str.empty() || g_str == "true" || g_str == "else" || g_str == "default" || g_str == "otherwise") {
        return false;
    }
    if (g_str == "false" || g_str == "0") {
        return true;
    }
    if (has_top_level_or(g_str)) {
        return false;
    }
    // Split top-level conjunctions (`&&`): if any conjunct is unsatisfiable, the whole guard is unsatisfiable.
    {
        int depth = 0;
        std::vector<std::string_view> parts;
        size_t start = 0;
        for (size_t i = 0; i < g_str.size(); ++i) {
            if (g_str[i] == '(') {
                ++depth;
            } else if (g_str[i] == ')') {
                if (depth > 0) {
                    --depth;
                }
            } else if (depth == 0 && i + 1 < g_str.size() && g_str[i] == '&' && g_str[i + 1] == '&') {
                parts.push_back(trim_sv(std::string_view(g_str).substr(start, i - start)));
                start = i + 2;
                ++i;
            }
        }
        if (!parts.empty()) {
            parts.push_back(trim_sv(std::string_view(g_str).substr(start)));
            for (auto part : parts) {
                if (is_guard_unsatisfiable(part, state_env)) {
                    return true;
                }
            }
        }
    }
    // Handle top-level negation `!(inner)` or `not (inner)`: unsatisfiable if `inner` is guaranteed true.
    std::string_view neg_inner;
    if (!g_str.empty() && g_str[0] == '!') {
        neg_inner = trim_sv(std::string_view(g_str).substr(1));
    } else if (g_str.rfind("not ", 0) == 0 || g_str.rfind("not(", 0) == 0) {
        neg_inner = trim_sv(std::string_view(g_str).substr(3));
    }
    if (!neg_inner.empty()) {
        while (neg_inner.size() >= 2 && neg_inner.front() == '(' && neg_inner.back() == ')') {
            int depth = 0;
            bool wraps_all = true;
            for (size_t i = 0; i + 1 < neg_inner.size(); ++i) {
                if (neg_inner[i] == '(') {
                    ++depth;
                } else if (neg_inner[i] == ')') {
                    --depth;
                    if (depth == 0) {
                        wraps_all = false;
                        break;
                    }
                }
            }
            if (!wraps_all) {
                break;
            }
            neg_inner = trim_sv(neg_inner.substr(1, neg_inner.size() - 2));
        }
        std::string resolved_inner = ir_.resolve_guard_expression(neg_inner);
        neg_inner = trim_sv(resolved_inner);
        if (neg_inner == "true" || neg_inner == "1") {
            return true;
        }
        if (!has_top_level_or(neg_inner) && neg_inner.find("&&") == std::string_view::npos &&
            neg_inner.find('!') == std::string_view::npos) {
            bool matched_any = false;
            bool all_guaranteed = true;
            for (const auto& [var_name, iv] : state_env) {
                Interval effective_iv = iv;
                if (const auto* in_p = ir_.find_port(var_name); in_p != nullptr && in_p->is_in()) {
                    double lo = in_p->min_value.value_or(-std::numeric_limits<double>::infinity());
                    double hi = in_p->max_value.value_or(std::numeric_limits<double>::infinity());
                    effective_iv = Interval(lo, hi);
                }
                if (auto guard_iv = parse_guard_domain(std::string(neg_inner), var_name); guard_iv.has_value()) {
                    matched_any = true;
                    if (effective_iv.is_empty() || effective_iv.lo < guard_iv->lo || effective_iv.hi > guard_iv->hi) {
                        all_guaranteed = false;
                        break;
                    }
                }
            }
            if (matched_any && all_guaranteed) {
                return true;
            }
        }
        return false;
    }
    for (const auto& [var_name, iv] : state_env) {
        Interval effective_iv = iv;
        if (const auto* in_p = ir_.find_port(var_name); in_p != nullptr && in_p->is_in()) {
            double lo = in_p->min_value.value_or(-std::numeric_limits<double>::infinity());
            double hi = in_p->max_value.value_or(std::numeric_limits<double>::infinity());
            effective_iv = Interval(lo, hi);
        }
        if (auto guard_iv = parse_guard_domain(g_str, var_name); guard_iv.has_value()) {
            if (effective_iv.intersect_with(*guard_iv).is_empty()) {
                return true;
            }
        }
    }
    return false;
}

std::vector<EFSMAnalysisFinding> EFSMIntervalAnalyzer::analyze(DiagnosticEngine& diag) {
    ScopedActiveIr active_ir_guard(&ir_);
    std::vector<EFSMAnalysisFinding> findings;

    if (ir_.variables.empty() && ir_.ports.empty()) {
        return findings;
    }

    auto state_envs = compute_state_intervals();

    for (const auto& t : ir_.transitions) {
        auto it_curr = state_envs.find(t.source);
        if (it_curr == state_envs.end()) {
            continue;
        }
        const auto& curr_env = it_curr->second;

        // Check guard satisfiability (sorted variable iteration for deterministic diagnostics)
        if (t.guard.has_value() && !t.guard->empty() && *t.guard != "else" && *t.guard != "default") {
            std::string g_str = ir_.resolve_guard_expression(*t.guard);

            std::vector<std::string> sorted_vars;
            sorted_vars.reserve(curr_env.size());
            for (const auto& [vn, _] : curr_env) {
                sorted_vars.push_back(vn);
            }
            std::sort(sorted_vars.begin(), sorted_vars.end());

            for (const auto& var_name : sorted_vars) {
                Interval var_interval = curr_env.at(var_name);
                // External InPorts can take any value in their declared [min, max] domain on subsequent
                // sampling cycles; do not flag a guard on an InPort as unsatisfiable solely because an
                // earlier incoming transition narrowed that InPort to enter t.source.
                if (const auto* in_p = ir_.find_port(var_name); in_p != nullptr && in_p->is_in()) {
                    double lo = in_p->min_value.value_or(-std::numeric_limits<double>::infinity());
                    double hi = in_p->max_value.value_or(std::numeric_limits<double>::infinity());
                    var_interval = Interval(lo, hi);
                }
                auto guard_interval = parse_guard_domain(g_str, var_name);
                if (guard_interval.has_value()) {
                    auto intersection = var_interval.intersect_with(*guard_interval);
                    if (intersection.is_empty()) {
                        std::string msg = "Guard '" + g_str + "' on transition '" + t.source + " -> " + t.target +
                                          "' is unsatisfiable given variable/port '" + var_name + "' range " +
                                          var_interval.to_string();
                        findings.push_back(
                            {var_name, t.id, t.source, t.target, msg, false, EFSMFindingKind::UnsatisfiableGuard});
                        diag.report(Diagnostic::warning("W_EFSM_UNSATISFIABLE_GUARD", msg));
                    }
                }
            }
        }

        // Check assignments
        auto next_env = curr_env;
        auto check_actions = [&](const std::optional<ActionSignature>& act_opt) {
            if (!act_opt.has_value())
                return;
            for (const auto& assign : act_opt->assignments) {
                apply_assignment(next_env, assign);

                const auto* out_p = ir_.find_port(assign.target.name);
                if (out_p != nullptr && out_p->is_out()) {
                    if (out_p->min_value.has_value() || out_p->max_value.has_value()) {
                        double lo = out_p->min_value.value_or(-std::numeric_limits<double>::infinity());
                        double hi = out_p->max_value.value_or(std::numeric_limits<double>::infinity());
                        Interval port_bound(lo, hi);
                        auto assigned_interval = next_env[assign.target.name];
                        auto intersection = port_bound.intersect_with(assigned_interval);
                        if (intersection.is_empty()) {
                            std::string msg = "Out-port '" + out_p->name + "' contract violation on transition '" +
                                              t.source + " -> " + t.target + "': assigned range " +
                                              assigned_interval.to_string() + " violates contract " +
                                              port_bound.to_string();
                            findings.push_back({out_p->name, t.id, t.source, t.target, msg, true,
                                                EFSMFindingKind::PortRangeViolation});
                            diag.report(Diagnostic::warning("W_PORT_RANGE_VIOLATION", msg));
                        }
                    }
                }

                const auto* var_def = ir_.find_variable(assign.target.name);
                if (var_def != nullptr) {
                    if (var_def->min_value.has_value() || var_def->max_value.has_value()) {
                        double lo = var_def->min_value.value_or(-std::numeric_limits<double>::infinity());
                        double hi = var_def->max_value.value_or(std::numeric_limits<double>::infinity());
                        Interval var_bound(lo, hi);
                        auto assigned_interval = next_env[assign.target.name];
                        auto intersection = var_bound.intersect_with(assigned_interval);
                        if (intersection.is_empty()) {
                            std::string msg = "Register variable '" + var_def->name +
                                              "' contract violation on transition '" + t.source + " -> " + t.target +
                                              "': assigned range " + assigned_interval.to_string() +
                                              " violates contract " + var_bound.to_string();
                            findings.push_back({var_def->name, t.id, t.source, t.target, msg, true,
                                                EFSMFindingKind::VariableRangeViolation});
                            diag.report(Diagnostic::warning("W_VARIABLE_RANGE_VIOLATION", msg));
                        }
                    }
                }
            }
        };
        check_actions(t.condition_action);
        check_actions(t.transition_action);
    }

    return findings;
}

std::string EFSMIntervalAnalyzer::strip_qualifier(const std::string& name) {
    auto pos = name.rfind('.');
    if (pos != std::string::npos) {
        return name.substr(pos + 1);
    }
    return name;
}

std::string EFSMIntervalAnalyzer::clean_number_literal(std::string s) {
    while (!s.empty() && (s.back() == 'f' || s.back() == 'F' || s.back() == 'u' || s.back() == 'U' || s.back() == 'l' ||
                          s.back() == 'L')) {
        s.pop_back();
    }
    return s;
}

std::optional<Interval> EFSMIntervalAnalyzer::parse_guard_domain(std::string_view expr, std::string_view var_name) {
    if (expr.empty() || var_name.empty()) {
        return std::nullopt;
    }

    // 1. Check for top-level disjunctions ('||')
    int paren_depth = 0;
    std::vector<std::string_view> or_branches;
    size_t branch_start = 0;
    for (size_t i = 0; i < expr.size(); ++i) {
        if (expr[i] == '(') {
            paren_depth++;
        } else if (expr[i] == ')') {
            if (paren_depth > 0)
                paren_depth--;
        } else if (paren_depth == 0 && i + 1 < expr.size() && expr[i] == '|' && expr[i + 1] == '|') {
            or_branches.push_back(expr.substr(branch_start, i - branch_start));
            i++;  // skip second '|'
            branch_start = i + 1;
        }
    }
    if (!or_branches.empty()) {
        or_branches.push_back(expr.substr(branch_start));
        std::optional<Interval> combined_hull;
        for (const auto& branch : or_branches) {
            auto b_iv = parse_guard_domain(branch, var_name);
            if (!b_iv.has_value()) {
                // If any disjunctive branch does not restrict var_name, var_name is unrestricted
                return std::nullopt;
            }
            if (!combined_hull.has_value()) {
                combined_hull = *b_iv;
            } else {
                combined_hull = combined_hull->join_with(*b_iv);
            }
        }
        return combined_hull;
    }

    // 2. Conjunctions / multiple atomic constraints on var_name
    std::optional<Interval> combined_iv;
    size_t pos = 0;
    while (pos < expr.size()) {
        size_t found = expr.find(var_name, pos);
        if (found == std::string_view::npos) {
            break;
        }

        bool prefix_ok = false;
        bool is_negated = false;
        if (found == 0) {
            prefix_ok = true;
        } else {
            char before = expr[found - 1];
            if (before == '.') {
                std::string_view prefix_str = expr.substr(0, found - 1);
                auto last_delim = prefix_str.find_last_of(" \t\r\n(");
                std::string_view qual =
                    (last_delim == std::string_view::npos) ? prefix_str : prefix_str.substr(last_delim + 1);
                if (qual == "in" || qual == "reg" || qual == "out" || qual == "cmd" || qual == "event" ||
                    qual == "payload") {
                    prefix_ok = true;
                }
            } else if (!std::isalnum(static_cast<unsigned char>(before)) && before != '_') {
                prefix_ok = true;
            }

            // Check if preceded by direct '!' or enclosed in a negated parenthesized group "!(...)"
            if (prefix_ok) {
                // 1. Check direct unary '!' immediately before optional qualifier (e.g. "!in.x > 5")
                size_t p_scan = found;
                while (p_scan > 0 && (expr[p_scan - 1] == ' ' || expr[p_scan - 1] == '\t' || expr[p_scan - 1] == '.' ||
                                      std::isalpha(static_cast<unsigned char>(expr[p_scan - 1])))) {
                    p_scan--;
                }
                size_t bang_count = 0;
                while (p_scan > 0 && expr[p_scan - 1] == '!') {
                    if (p_scan < expr.size() && expr[p_scan] == '=') {
                        break;
                    }
                    ++bang_count;
                    p_scan--;
                    while (p_scan > 0 && (expr[p_scan - 1] == ' ' || expr[p_scan - 1] == '\t')) {
                        p_scan--;
                    }
                }
                if ((bang_count % 2) == 1) {
                    is_negated = !is_negated;
                }

                // 2. Walk enclosing parentheses to handle both "!(x > 5)" and compound "!(x > 5 && y > 5)"
                int balance = 0;
                for (size_t k = found; k > 0; --k) {
                    const char ch = expr[k - 1];
                    if (ch == ')') {
                        ++balance;
                    } else if (ch == '(') {
                        if (balance > 0) {
                            --balance;
                        } else {
                            // expr[k - 1] is an enclosing '(' for 'found'
                            size_t before_paren = k - 1;
                            while (before_paren > 0 &&
                                   (expr[before_paren - 1] == ' ' || expr[before_paren - 1] == '\t')) {
                                before_paren--;
                            }
                            size_t p_bangs = 0;
                            while (before_paren > 0 && expr[before_paren - 1] == '!') {
                                if (before_paren < expr.size() && expr[before_paren] == '=') {
                                    break;
                                }
                                ++p_bangs;
                                before_paren--;
                                while (before_paren > 0 &&
                                       (expr[before_paren - 1] == ' ' || expr[before_paren - 1] == '\t')) {
                                    before_paren--;
                                }
                            }
                            if ((p_bangs % 2) == 1) {
                                // Check whether this negated parenthesized group is compound (contains && or ||)
                                bool compound_negation = false;
                                int d = 0;
                                for (size_t m = k - 1; m < expr.size(); ++m) {
                                    if (expr[m] == '(') {
                                        ++d;
                                    } else if (expr[m] == ')') {
                                        --d;
                                        if (d == 0) {
                                            break;
                                        }
                                    } else if (d == 1 && m + 1 < expr.size() &&
                                               ((expr[m] == '&' && expr[m + 1] == '&') ||
                                                (expr[m] == '|' && expr[m + 1] == '|'))) {
                                        compound_negation = true;
                                        break;
                                    }
                                }
                                if (compound_negation) {
                                    prefix_ok = false;
                                    break;
                                }
                                is_negated = !is_negated;
                            }
                        }
                    }
                }
            }
        }

        size_t after_var = found + var_name.size();
        bool suffix_ok = false;
        if (after_var >= expr.size()) {
            suffix_ok = true;
        } else {
            char after = expr[after_var];
            if (!std::isalnum(static_cast<unsigned char>(after)) && after != '_') {
                suffix_ok = true;
            }
        }

        if (prefix_ok && suffix_ok) {
            std::string_view rem = expr.substr(after_var);
            while (!rem.empty() && (rem.front() == ' ' || rem.front() == '\t')) {
                rem.remove_prefix(1);
            }

            enum class Op { Gte, Gt, Lte, Lt, Eq, Ne, Unknown };
            Op op = Op::Unknown;
            if (rem.size() >= 2 && rem[0] == '>' && rem[1] == '=') {
                op = Op::Gte;
                rem.remove_prefix(2);
            } else if (!rem.empty() && rem[0] == '>') {
                op = Op::Gt;
                rem.remove_prefix(1);
            } else if (rem.size() >= 2 && rem[0] == '<' && rem[1] == '=') {
                op = Op::Lte;
                rem.remove_prefix(2);
            } else if (!rem.empty() && rem[0] == '<') {
                op = Op::Lt;
                rem.remove_prefix(1);
            } else if (rem.size() >= 2 && rem[0] == '=' && rem[1] == '=') {
                op = Op::Eq;
                rem.remove_prefix(2);
            } else if (rem.size() >= 2 && rem[0] == '!' && rem[1] == '=') {
                op = Op::Ne;
                rem.remove_prefix(2);
            }

            if (is_negated && op != Op::Unknown) {
                if (op == Op::Gte)
                    op = Op::Lt;
                else if (op == Op::Gt)
                    op = Op::Lte;
                else if (op == Op::Lte)
                    op = Op::Gt;
                else if (op == Op::Lt)
                    op = Op::Gte;
                else if (op == Op::Eq)
                    op = Op::Ne;
                else if (op == Op::Ne)
                    op = Op::Eq;
            }

            if (op != Op::Unknown) {
                while (!rem.empty() && (rem.front() == ' ' || rem.front() == '\t')) {
                    rem.remove_prefix(1);
                }
                size_t num_len = 0;
                if (!rem.empty() && (rem[0] == '+' || rem[0] == '-')) {
                    num_len++;
                }
                bool has_digits = false;
                while (num_len < rem.size() &&
                       (std::isdigit(static_cast<unsigned char>(rem[num_len])) || rem[num_len] == '.')) {
                    if (std::isdigit(static_cast<unsigned char>(rem[num_len]))) {
                        has_digits = true;
                    }
                    num_len++;
                }
                std::optional<double> c_opt;
                if (has_digits) {
                    c_opt = parse_double(rem.substr(0, num_len));
                } else if (!rem.empty() && (std::isalpha(static_cast<unsigned char>(rem[0])) != 0 || rem[0] == '_')) {
                    size_t id_len = 0;
                    while (id_len < rem.size() && (std::isalnum(static_cast<unsigned char>(rem[id_len])) != 0 ||
                                                   rem[id_len] == '_' || rem[id_len] == ':' || rem[id_len] == '.')) {
                        id_len++;
                    }
                    c_opt = resolve_enum_literal_value(g_active_ir, rem.substr(0, id_len));
                }
                if (c_opt.has_value()) {
                    const double c = *c_opt;
                    const bool is_int_exact = is_integer_symbol_in_ir(g_active_ir, var_name) && (std::floor(c) == c);
                    const double strict_step = is_int_exact ? 1.0 : 1e-6;
                    Interval clause_iv;
                    bool valid_clause = true;
                    switch (op) {
                        case Op::Gte:
                            clause_iv = Interval(c, std::numeric_limits<double>::infinity());
                            break;
                        case Op::Gt:
                            clause_iv = Interval(c + strict_step, std::numeric_limits<double>::infinity());
                            break;
                        case Op::Lte:
                            clause_iv = Interval(-std::numeric_limits<double>::infinity(), c);
                            break;
                        case Op::Lt:
                            clause_iv = Interval(-std::numeric_limits<double>::infinity(), c - strict_step);
                            break;
                        case Op::Eq:
                            clause_iv = Interval(c, c);
                            break;
                        default:
                            valid_clause = false;
                            break;
                    }
                    if (valid_clause) {
                        if (!combined_iv.has_value()) {
                            combined_iv = clause_iv;
                        } else {
                            combined_iv = combined_iv->intersect_with(clause_iv);
                        }
                    }
                }
            }
        }

        pos = found + 1;
    }

    return combined_iv;
}

void EFSMIntervalAnalyzer::apply_assignment(std::unordered_map<std::string, Interval>& env,
                                            const ActionAssignment& assign) {
    const std::string var = strip_qualifier(assign.target.name);
    std::string expr = assign.expression;

    auto update_target = [&](const Interval& rhs_iv) {
        if (assign.op == AssignmentOp::Assign) {
            env[var] = rhs_iv;
        } else if (assign.op == AssignmentOp::AddAssign) {
            env[var] = env[var].add(rhs_iv);
        } else if (assign.op == AssignmentOp::SubAssign) {
            env[var] = env[var].sub(rhs_iv);
        } else if (assign.op == AssignmentOp::MulAssign) {
            env[var] = env[var].mul(rhs_iv);
        } else if (assign.op == AssignmentOp::DivAssign) {
            if (!rhs_iv.is_empty() && std::abs(rhs_iv.lo - rhs_iv.hi) < 1e-6 && rhs_iv.lo != 0.0) {
                env[var] = env[var].div(rhs_iv.lo);
            } else {
                env[var] = Interval();
            }
        }
    };

    if (assign.expr_ast.has_value() && assign.expr_ast->kind != ExpressionKind::RawExpression) {
        if (auto ast_iv = eval_expr_interval(*assign.expr_ast, env); ast_iv.has_value()) {
            update_target(*ast_iv);
            return;
        }
    }

    if (expr == "true" || expr == "true;") {
        update_target(Interval(1.0, 1.0));
        return;
    }
    if (expr == "false" || expr == "false;") {
        update_target(Interval(0.0, 0.0));
        return;
    }

    // Pure numeric literal check (must consume the entire string)
    try {
        size_t idx = 0;
        std::string cleaned = clean_number_literal(expr);
        if (!cleaned.empty()) {
            double c = std::stod(cleaned, &idx);
            while (idx < cleaned.size() && (cleaned[idx] == ' ' || cleaned[idx] == '\t' || cleaned[idx] == ';')) {
                idx++;
            }
            if (idx == cleaned.size()) {
                update_target(Interval(c, c));
                return;
            }
        }
    } catch (...) {
    }

    if (auto it_raw = env.find(expr); it_raw != env.end()) {
        update_target(it_raw->second);
        return;
    }

    std::string clean_expr = strip_qualifier(expr);
    auto it_direct = env.find(clean_expr);
    if (it_direct != env.end()) {
        update_target(it_direct->second);
        return;
    }

    static const std::regex add_re(
        R"((?:(?:in|reg|out)\.)?([a-zA-Z0-9_]+)\s*\+\s*([+-]?\d+(?:\.\d+)?[fFuUlL]*)|([+-]?\d+(?:\.\d+)?[fFuUlL]*)\s*\+\s*(?:(?:in|reg|out)\.)?([a-zA-Z0-9_]+))");
    std::smatch match;
    if (std::regex_search(expr, match, add_re)) {
        std::string matched_var = match[1].matched ? match[1].str() : match[4].str();
        std::string num_str = match[1].matched ? match[2].str() : match[3].str();
        double k = std::stod(clean_number_literal(num_str));
        auto it = env.find(matched_var);
        if (it != env.end()) {
            update_target(it->second.add(k));
            return;
        }
    }

    static const std::regex sub_re(R"((?:(?:in|reg|out)\.)?([a-zA-Z0-9_]+)\s*-\s*([+-]?\d+(?:\.\d+)?[fFuUlL]*))");
    if (std::regex_search(expr, match, sub_re)) {
        std::string matched_var = match[1].str();
        double k = std::stod(clean_number_literal(match[2].str()));
        auto it = env.find(matched_var);
        if (it != env.end()) {
            update_target(it->second.sub(k));
            return;
        }
    }

    static const std::regex mul_re(
        R"((?:(?:in|reg|out)\.)?([a-zA-Z0-9_]+)\s*\*\s*([+-]?\d+(?:\.\d+)?[fFuUlL]*)|([+-]?\d+(?:\.\d+)?[fFuUlL]*)\s*\*\s*(?:(?:in|reg|out)\.)?([a-zA-Z0-9_]+))");
    if (std::regex_search(expr, match, mul_re)) {
        std::string matched_var = match[1].matched ? match[1].str() : match[4].str();
        std::string num_str = match[1].matched ? match[2].str() : match[3].str();
        double k = std::stod(clean_number_literal(num_str));
        auto it = env.find(matched_var);
        if (it != env.end()) {
            update_target(it->second.mul(k));
            return;
        }
    }

    static const std::regex div_re(R"((?:(?:in|reg|out)\.)?([a-zA-Z0-9_]+)\s*/\s*([+-]?\d+(?:\.\d+)?[fFuUlL]*))");
    if (std::regex_search(expr, match, div_re)) {
        std::string matched_var = match[1].str();
        double k = std::stod(clean_number_literal(match[2].str()));
        auto it = env.find(matched_var);
        if (it != env.end()) {
            update_target(it->second.div(k));
            return;
        }
    }

    static const std::regex bin_var_re(
        R"((?:(?:in|reg|out)\.)?([a-zA-Z0-9_]+)\s*([\+\-\*])\s*(?:(?:in|reg|out)\.)?([a-zA-Z0-9_]+))");
    if (std::regex_search(expr, match, bin_var_re)) {
        std::string v1 = match[1].str();
        std::string op = match[2].str();
        std::string v2 = match[3].str();
        auto it1 = env.find(v1);
        auto it2 = env.find(v2);
        if (it1 != env.end() && it2 != env.end()) {
            if (op == "+")
                update_target(it1->second.add(it2->second));
            else if (op == "-")
                update_target(it1->second.sub(it2->second));
            else if (op == "*")
                update_target(it1->second.mul(it2->second));
            return;
        }
    }

    update_target(Interval());
}

}  // namespace fsm::middleend::analysis
