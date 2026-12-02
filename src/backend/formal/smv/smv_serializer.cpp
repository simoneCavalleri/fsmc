#include "fsm/backend/formal/smv_serializer.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <sstream>

#include "fsm/ir/guard.hpp"
#include "fsm/ir/type_definition.hpp"

namespace fsm::backend::formal {

using namespace fsm::ir;

namespace {

std::string sanitize_smv_ident(std::string_view name) {
    std::string res;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_') {
            res += c;
        } else if (c == '.' || c == ':') {
            res += '_';
        }
    }
    return res.empty() ? "ident" : res;
}

void extract_smv_identifiers(const std::string& expr, const std::set<std::string>& known,
                             std::set<std::string>& out_free) {
    std::string cur;
    for (std::size_t i = 0; i <= expr.length(); ++i) {
        char c = (i < expr.length()) ? expr[i] : '\0';
        if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_') {
            cur += c;
        } else {
            if (!cur.empty()) {
                if (std::isalpha(static_cast<unsigned char>(cur[0])) != 0 || cur[0] == '_') {
                    if (known.find(cur) == known.end()) {
                        out_free.insert(cur);
                    }
                }
                cur.clear();
            }
        }
    }
}

std::string to_smv_predicate(std::string_view expr) {
    std::string s(expr);

    // Strip domain prefixes (in., out., reg.)
    for (const char* prefix : {"in.", "out.", "reg."}) {
        size_t pos = 0;
        size_t plen = std::string_view(prefix).length();
        while ((pos = s.find(prefix, pos)) != std::string::npos) {
            bool prefix_boundary =
                (pos == 0) || (!std::isalnum(static_cast<unsigned char>(s[pos - 1])) && s[pos - 1] != '_');
            bool suffix_ident = (pos + plen < s.size()) &&
                                (std::isalpha(static_cast<unsigned char>(s[pos + plen])) || s[pos + plen] == '_');
            if (prefix_boundary && suffix_ident) {
                s.erase(pos, plen);
            } else {
                pos += plen;
            }
        }
    }

    // Recursively transform C++ guard template helpers: fsm::not_<X>, fsm::and_<X, Y>, fsm::or_<X, Y>
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& [prefix, op] :
             {std::pair{"fsm::not_<", "!"}, std::pair{"fsm::and_<", " & "}, std::pair{"fsm::or_<", " | "}}) {
            size_t p = s.find(prefix);
            if (p != std::string::npos) {
                size_t start = p + std::string(prefix).length();
                int depth = 1;
                size_t end = start;
                while (end < s.length() && depth > 0) {
                    if (s[end] == '<')
                        depth++;
                    else if (s[end] == '>')
                        depth--;
                    end++;
                }
                if (depth == 0) {
                    std::string inner = s.substr(start, end - start - 1);
                    std::string repl;
                    if (std::string(prefix) == "fsm::not_<") {
                        repl = "!(" + inner + ")";
                    } else {
                        std::vector<std::string> args;
                        size_t arg_start = 0;
                        int inner_depth = 0;
                        for (size_t i = 0; i < inner.length(); ++i) {
                            if (inner[i] == '<' || inner[i] == '(')
                                inner_depth++;
                            else if (inner[i] == '>' || inner[i] == ')')
                                inner_depth--;
                            else if (inner[i] == ',' && inner_depth == 0) {
                                args.push_back(inner.substr(arg_start, i - arg_start));
                                arg_start = i + 1;
                            }
                        }
                        args.push_back(inner.substr(arg_start));
                        repl = "(";
                        for (size_t i = 0; i < args.size(); ++i) {
                            if (i > 0)
                                repl += op;
                            std::string a = args[i];
                            a.erase(0, a.find_first_not_of(" \t"));
                            if (a.find_last_not_of(" \t") != std::string::npos) {
                                a.erase(a.find_last_not_of(" \t") + 1);
                            }
                            repl += a;
                        }
                        repl += ")";
                    }
                    s.replace(p, end - p, repl);
                    changed = true;
                    break;
                }
            }
        }
    }

    // Replace boolean and relational operators
    size_t pos = 0;
    while ((pos = s.find("&&", pos)) != std::string::npos) {
        s.replace(pos, 2, "&");
        pos += 1;
    }
    pos = 0;
    while ((pos = s.find("||", pos)) != std::string::npos) {
        s.replace(pos, 2, "|");
        pos += 1;
    }
    static const std::regex kw_not(R"(\bnot\b)", std::regex::optimize);
    static const std::regex kw_and(R"(\band\b)", std::regex::optimize);
    static const std::regex kw_or(R"(\bor\b)", std::regex::optimize);
    s = std::regex_replace(s, kw_not, "!");
    s = std::regex_replace(s, kw_and, "&");
    s = std::regex_replace(s, kw_or, "|");

    pos = 0;
    while ((pos = s.find("==", pos)) != std::string::npos) {
        s.replace(pos, 2, "=");
        pos += 1;
    }

    static const std::regex true_kw(R"(\btrue\b)", std::regex::optimize);
    static const std::regex false_kw(R"(\bfalse\b)", std::regex::optimize);
    s = std::regex_replace(s, true_kw, "TRUE");
    s = std::regex_replace(s, false_kw, "FALSE");

    // Normalize floating-point literals to integer constants for nuXmv finite domain
    // (nuXmv discrete models forbid mixed-type comparisons like integer variable vs Real literal 30.0)
    static const std::regex float_lit(R"(\b(\d+)\.\d+\b)", std::regex::optimize);
    s = std::regex_replace(s, float_lit, "$1");

    // Strip C++ enum scope qualifiers (`EnumType::Literal` -> `Literal`) since SMV enum values are bare symbols
    static const std::regex scoped_enum_re(R"(\b[A-Za-z_][A-Za-z0-9_]*::([A-Za-z_][A-Za-z0-9_]*)\b)",
                                           std::regex::optimize);
    s = std::regex_replace(s, scoped_enum_re, "$1");

    // Flatten struct member access (`v.x` -> `v_x`) since SMV `.` is reserved for MODULE instance access
    static const std::regex struct_field_re(R"(\b([A-Za-z_][A-Za-z0-9_]*)\.([A-Za-z_][A-Za-z0-9_]*)\b)",
                                            std::regex::optimize);
    while (std::regex_search(s, struct_field_re)) {
        s = std::regex_replace(s, struct_field_re, "$1_$2");
    }

    return s;
}

std::string format_ast_for_smv(const PropertyAstNode& node, const std::vector<std::string>& event_names,
                               const std::set<std::string>& data_var_names) {
    auto format_bare_atom = [&](const std::string& atom) -> std::string {
        if (atom.find('=') != std::string::npos || atom.find('<') != std::string::npos ||
            atom.find('>') != std::string::npos) {
            return to_smv_predicate(atom);
        }
        std::string sanitized = sanitize_smv_ident(atom);
        if (sanitized == "true" || sanitized == "TRUE") {
            return "TRUE";
        }
        if (sanitized == "false" || sanitized == "FALSE") {
            return "FALSE";
        }
        if (std::find(event_names.begin(), event_names.end(), atom) != event_names.end() ||
            std::find(event_names.begin(), event_names.end(), sanitized) != event_names.end()) {
            return "event = " + sanitized;
        }
        if (data_var_names.count(sanitized) != 0U) {
            return sanitized;
        }
        return "state = " + sanitized;
    };

    if (node.op == TemporalOp::Atom) {
        return format_bare_atom(node.atom);
    }
    if (node.op == TemporalOp::Not) {
        if (!node.children.empty()) {
            return "!(" + format_ast_for_smv(node.children[0], event_names, data_var_names) + ")";
        }
        return "!(" + format_bare_atom(node.atom) + ")";
    }
    if (node.op == TemporalOp::Globally) {
        if (!node.children.empty()) {
            return "G (" + format_ast_for_smv(node.children[0], event_names, data_var_names) + ")";
        }
        return "G (" + format_bare_atom(node.atom) + ")";
    }
    if (node.op == TemporalOp::Finally) {
        if (!node.children.empty()) {
            return "F (" + format_ast_for_smv(node.children[0], event_names, data_var_names) + ")";
        }
        return "F (" + format_bare_atom(node.atom) + ")";
    }
    if (node.op == TemporalOp::Next) {
        if (!node.children.empty()) {
            return "X (" + format_ast_for_smv(node.children[0], event_names, data_var_names) + ")";
        }
        return "X (" + format_bare_atom(node.atom) + ")";
    }
    if (node.op == TemporalOp::AG || node.op == TemporalOp::EG || node.op == TemporalOp::AF ||
        node.op == TemporalOp::EF || node.op == TemporalOp::AX || node.op == TemporalOp::EX) {
        std::string op_name;
        switch (node.op) {
            case TemporalOp::AG:
                op_name = "AG";
                break;
            case TemporalOp::EG:
                op_name = "EG";
                break;
            case TemporalOp::AF:
                op_name = "AF";
                break;
            case TemporalOp::EF:
                op_name = "EF";
                break;
            case TemporalOp::AX:
                op_name = "AX";
                break;
            case TemporalOp::EX:
                op_name = "EX";
                break;
            default:
                break;
        }
        if (!node.children.empty()) {
            return op_name + " (" + format_ast_for_smv(node.children[0], event_names, data_var_names) + ")";
        }
        return op_name + " (" + format_bare_atom(node.atom) + ")";
    }
    if (node.op == TemporalOp::AU || node.op == TemporalOp::EU) {
        std::string path_q = (node.op == TemporalOp::AU) ? "A" : "E";
        if (node.children.size() >= 2) {
            return path_q + " [" + format_ast_for_smv(node.children[0], event_names, data_var_names) + " U " +
                   format_ast_for_smv(node.children[1], event_names, data_var_names) + "]";
        }
    }
    if (node.op == TemporalOp::Until || node.op == TemporalOp::Implies || node.op == TemporalOp::Equivalent ||
        node.op == TemporalOp::And || node.op == TemporalOp::Or) {
        std::string op_str;
        switch (node.op) {
            case TemporalOp::Until:
                op_str = " U ";
                break;
            case TemporalOp::Implies:
                op_str = " -> ";
                break;
            case TemporalOp::Equivalent:
                op_str = " <-> ";
                break;
            case TemporalOp::And:
                op_str = " & ";
                break;
            case TemporalOp::Or:
                op_str = " | ";
                break;
            default:
                break;
        }
        std::string result = "(";
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            if (i > 0)
                result += op_str;
            result += format_ast_for_smv(node.children[i], event_names, data_var_names);
        }
        result += ")";
        return result;
    }
    return format_bare_atom(node.atom);
}

std::string to_smv_formula(const FormalProperty& prop, const std::vector<std::string>& event_names,
                           const std::set<std::string>& data_var_names) {
    if (prop.ast.has_value()) {
        return format_ast_for_smv(*prop.ast, event_names, data_var_names);
    }
    return to_smv_predicate(prop.raw_formula);
}

}  // namespace

std::string SmvSerializer::serialize(const FsmIr& model) {
    std::ostringstream out;
    std::string model_name = model.name.empty() ? "main" : model.name;

    out << "-- ============================================================================\n";
    out << "-- nuXmv / SMV Formal Verification Model: " << model_name << "\n";
    out << "-- Generated automatically by fsmc (https://github.com/simoneCavalleri/fsmc)\n";
    out << "-- ============================================================================\n\n";

    for (const auto& ct : model.custom_types) {
        if (ct.is_enum()) {
            out << "-- @fsm:enum " << ir::format_enum_directive(ct) << "\n";
        } else if (ct.is_struct()) {
            out << "-- @fsm:struct " << ir::format_struct_directive(ct) << "\n";
        }
    }
    for (const auto& port : model.ports) {
        out << "-- @fsm:port name=" << port.name << " type=" << port.type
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
        out << "-- @fsm:var name=" << var.name << " type=" << var.type;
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
    for (const auto& choice : model.choice_nodes) {
        out << "-- @fsm:choice name=" << sanitize_smv_ident(choice.name) << "\n";
    }
    bool has_typed_signals = false;
    for (const auto& sig : model.signals) {
        if (!sig.attributes.empty() || !sig.validators.empty()) {
            has_typed_signals = true;
            out << "-- @fsm:signal " << sig.name;
            if (!sig.attributes.empty()) {
                out << "{";
                for (size_t i = 0; i < sig.attributes.size(); ++i) {
                    if (i > 0)
                        out << ", ";
                    out << sig.attributes[i].type << " " << sig.attributes[i].name;
                }
                out << "}";
            }
            if (!sig.validators.empty()) {
                out << " validator=\"" << sig.validators.front() << "\"";
            }
            out << "\n";
        }
    }
    if (!model.custom_types.empty() || !model.ports.empty() || !model.variables.empty() ||
        !model.choice_nodes.empty() || has_typed_signals) {
        out << "\n";
    }

    out << "MODULE main\n\n";

    // 1. VAR declarations
    out << "VAR\n";

    // State enumeration: collect all states, choice nodes, and transition endpoints
    std::vector<std::string> state_names;
    auto add_state = [&](std::string_view st) {
        if (st.empty() || st == "[*]" || st == "None" || st == "none") {
            return;
        }
        std::string sanitized = sanitize_smv_ident(st);
        if (std::find(state_names.begin(), state_names.end(), sanitized) == state_names.end()) {
            state_names.push_back(sanitized);
        }
    };

    for (const auto& s : model.states) {
        add_state(s.name);
    }
    for (const auto& c : model.choice_nodes) {
        add_state(c.name);
    }
    for (const auto& t : model.transitions) {
        add_state(t.source);
        add_state(t.target);
    }
    if (state_names.empty()) {
        state_names.push_back("Idle");
    }

    out << "  state : {";
    for (std::size_t i = 0; i < state_names.size(); ++i) {
        if (i > 0)
            out << ", ";
        out << sanitize_smv_ident(state_names[i]);
    }
    out << "};\n";

    // Global Event enumeration
    out << "  event : {none";
    std::vector<std::string> event_names;
    for (const auto& t : model.transitions) {
        if (std::holds_alternative<ChangeTrigger>(t.trigger) || std::holds_alternative<TimeTrigger>(t.trigger)) {
            continue;
        }
        std::string evt = t.event.empty() ? t.get_trigger_name() : t.event;
        if (!evt.empty() && evt != "none" && evt != "Anonymous" &&
            std::find(event_names.begin(), event_names.end(), evt) == event_names.end()) {
            event_names.push_back(evt);
        }
    }
    for (const auto& sig : model.signals) {
        if (!sig.name.empty() && sig.name != "none" &&
            std::find(event_names.begin(), event_names.end(), sig.name) == event_names.end()) {
            event_names.push_back(sig.name);
        }
    }
    for (const auto& e : event_names) {
        out << ", " << sanitize_smv_ident(e);
    }
    out << "};\n";

    // Track all known identifier names (states, events, vars, ports)
    std::set<std::string> known_idents;
    for (const auto& s : state_names)
        known_idents.insert(s);
    for (const auto& e : event_names)
        known_idents.insert(sanitize_smv_ident(e));
    known_idents.insert("state");
    known_idents.insert("event");
    known_idents.insert("none");
    known_idents.insert("TRUE");
    known_idents.insert("FALSE");
    known_idents.insert("true");
    known_idents.insert("false");

    for (const auto& ct : model.custom_types) {
        if (ct.is_enum()) {
            for (const auto& lit : ct.literals) {
                known_idents.insert(sanitize_smv_ident(lit.name));
            }
        }
    }

    auto resolve_smv_type = [&](const DataType& dt, std::optional<int64_t> min_v,
                                std::optional<int64_t> max_v) -> std::string {
        const std::string dt_name = dt.custom_name().empty() ? dt.to_cpp_type() : dt.custom_name();
        for (const auto& ct : model.custom_types) {
            if (ct.is_enum() && !ct.literals.empty() && ct.name == dt_name) {
                std::string enum_set = "{";
                for (std::size_t i = 0; i < ct.literals.size(); ++i) {
                    if (i > 0) {
                        enum_set += ", ";
                    }
                    enum_set += sanitize_smv_ident(ct.literals[i].name);
                }
                enum_set += "}";
                return enum_set;
            }
        }
        return dt.to_smv_type(min_v, max_v);
    };

    // State variables & physical quantities
    for (const auto& var : model.variables) {
        std::string vname = sanitize_smv_ident(var.name);
        known_idents.insert(vname);
        std::optional<int64_t> min_v = var.min_value;
        std::optional<int64_t> max_v = var.max_value;
        if (!min_v.has_value() || !max_v.has_value()) {
            int64_t min_seen = 0;
            int64_t max_seen = 100;
            auto consider_val = [&](const std::string& s) {
                try {
                    std::size_t idx = 0;
                    long long v = std::stoll(s, &idx);
                    if (idx == s.size()) {
                        min_seen = std::min<int64_t>(min_seen, v);
                        max_seen = std::max<int64_t>(max_seen, v);
                    }
                } catch (...) {
                }
            };
            consider_val(var.initial_value);
            for (const auto& t : model.transitions) {
                if (!t.transition_action.has_value()) {
                    continue;
                }
                for (const auto& asgn : t.transition_action->assignments) {
                    if (asgn.target.name == var.name || asgn.target == var.name) {
                        consider_val(asgn.expression);
                    }
                }
            }
            if (min_seen < 0 && !min_v.has_value()) {
                min_v = std::min<int64_t>(-100, min_seen);
                if (!max_v.has_value()) {
                    max_v = max_seen;
                }
            } else if (max_seen > 100 && !max_v.has_value()) {
                if (!min_v.has_value()) {
                    min_v = 0;
                }
                max_v = max_seen;
            }
        }
        out << "  " << vname << " : " << resolve_smv_type(var.type, min_v, max_v) << ";";
        if (var.physical_unit.has_value()) {
            out << " -- physical unit: " << *var.physical_unit;
        }
        out << "\n";
    }

    // Typed Ports (InPorts / OutPorts with bounds)
    for (const auto& port : model.ports) {
        std::string pname = sanitize_smv_ident(port.name);
        known_idents.insert(pname);
        if (const auto* sd = port.type.custom_name().empty() ? nullptr : model.find_struct(port.type.custom_name());
            sd != nullptr && !sd->fields.empty()) {
            for (const auto& fld : sd->fields) {
                std::string flat_name = pname + "_" + sanitize_smv_ident(fld.name);
                known_idents.insert(flat_name);
                out << "  " << flat_name << " : " << resolve_smv_type(fld.type, std::nullopt, std::nullopt) << ";";
                out << " -- port (" << port_direction_to_string(port.direction) << ") struct field\n";
            }
            continue;
        }
        std::optional<int64_t> min_int =
            port.min_value.has_value() ? std::make_optional(static_cast<int64_t>(*port.min_value)) : std::nullopt;
        std::optional<int64_t> max_int =
            port.max_value.has_value() ? std::make_optional(static_cast<int64_t>(*port.max_value)) : std::nullopt;
        out << "  " << pname << " : " << resolve_smv_type(port.type, min_int, max_int) << ";";
        out << " -- port (" << port_direction_to_string(port.direction) << ")\n";
    }

    // Collect and declare free boolean guard variables.
    // When trans.guard holds a synthetic name (guard_A_to_B_N), we resolve the raw
    // boolean expression from model.guards[n].raw_expression for correct SMV emission.
    auto resolve_guard_expr = [&](const std::string& guard_val) -> std::string {
        // Check if this guard name has a raw expression registered in model.guards
        auto it = std::find_if(model.guards.begin(), model.guards.end(),
                               [&guard_val](const GuardModel& gm) { return gm.name == guard_val; });
        if (it != model.guards.end() && it->raw_expression.has_value() && !it->raw_expression->empty()) {
            return to_smv_predicate(*it->raw_expression);
        }
        // First lower C++ combinator templates (fsm::and_<g1, g2> -> (g1 & g2)) before
        // substituting relational guard expressions that may contain '<' or '>'.
        std::string lowered = to_smv_predicate(guard_val);
        std::string out_expr;
        for (std::size_t i = 0; i < lowered.size();) {
            if (std::isalpha(static_cast<unsigned char>(lowered[i])) != 0 || lowered[i] == '_') {
                std::size_t start = i;
                while (i < lowered.size() &&
                       (std::isalnum(static_cast<unsigned char>(lowered[i])) != 0 || lowered[i] == '_')) {
                    ++i;
                }
                std::string tok = lowered.substr(start, i - start);
                auto git = std::find_if(model.guards.begin(), model.guards.end(),
                                        [&tok](const GuardModel& gm) { return gm.name == tok; });
                if (git != model.guards.end() && git->raw_expression.has_value() && !git->raw_expression->empty() &&
                    *git->raw_expression != tok) {
                    out_expr += "(" + to_smv_predicate(*git->raw_expression) + ")";
                    continue;
                }
                out_expr += tok;
            } else {
                out_expr.push_back(lowered[i++]);
            }
        }
        return out_expr;
    };

    auto is_fallback_guard = [](const std::optional<std::string>& g) {
        if (!g.has_value() || g->empty()) {
            return true;
        }
        return *g == "else" || *g == "otherwise" || *g == "default";
    };

    std::set<std::string> free_guard_vars;
    for (const auto& t : model.transitions) {
        if (!is_fallback_guard(t.guard)) {
            std::string resolved = resolve_guard_expr(*t.guard);
            std::string smv_guard = to_smv_predicate(resolved);
            extract_smv_identifiers(smv_guard, known_idents, free_guard_vars);
        }
    }
    for (const auto& gvar : free_guard_vars) {
        known_idents.insert(gvar);
        out << "  " << gvar << " : boolean; -- input guard condition\n";
    }

    // Discrete tick counters for TimeTriggers
    std::map<std::string, std::uint64_t> state_max_timeouts;
    for (const auto& t : model.transitions) {
        if (std::holds_alternative<TimeTrigger>(t.trigger)) {
            const auto& tt = std::get<TimeTrigger>(t.trigger);
            const std::string& src = t.source;
            if (!src.empty()) {
                std::uint64_t dur = tt.duration_in_ms();
                if (dur == 0)
                    dur = 1;
                state_max_timeouts[src] = std::max(state_max_timeouts[src], dur);
            }
        }
    }

    for (const auto& [st_name, max_dur] : state_max_timeouts) {
        out << "  timer_" << sanitize_smv_ident(st_name) << " : 0.." << max_dur << ";\n";
    }
    out << "\n";

    // 2. ASSIGN declarations
    out << "ASSIGN\n";

    // Initial state (resolve composite states to their initial leaf substate so nuXmv does not stall in parent)
    auto resolve_initial_leaf = [&](const std::string& st_name) -> std::string {
        std::string cur = st_name;
        std::set<std::string> visited;
        while (!cur.empty() && visited.insert(cur).second) {
            const auto* s = model.find_state(cur);
            if (s == nullptr || !s->is_composite || s->initial_sub_state.empty()) {
                break;
            }
            cur = s->initial_sub_state;
        }
        return cur;
    };

    std::string init_st = model.initial_state;
    if (init_st.empty()) {
        if (const auto* s = model.find_state_by_id(model.initial_state_id)) {
            init_st = s->name;
        } else {
            init_st = model.initial_state_id;
        }
    }
    if (init_st.empty() && !model.states.empty()) {
        init_st = model.states.front().name;
    }
    if (init_st.empty()) {
        init_st = "Idle";
    }
    const std::string init_leaf = resolve_initial_leaf(init_st);
    out << "  init(state) := " << sanitize_smv_ident(init_leaf) << ";\n";

    // Collect initial entry-action overrides along initial state ancestry (top-down)
    std::map<std::string, std::string> init_entry_overrides;
    {
        std::vector<const StateNode*> init_chain;
        std::set<std::string> visited;
        std::string cur = init_leaf;
        while (!cur.empty() && visited.insert(cur).second) {
            const auto* s = model.find_state(cur);
            if (s == nullptr) {
                break;
            }
            init_chain.push_back(s);
            cur = s->parent_state;
        }
        std::reverse(init_chain.begin(), init_chain.end());
        for (const auto* s : init_chain) {
            for (const auto& ea : s->entry_actions) {
                for (const auto& asgn : ea.assignments) {
                    if (asgn.op == AssignmentOp::Assign && !asgn.expression.empty()) {
                        init_entry_overrides[asgn.target.name] = asgn.expression;
                    }
                }
                if (ea.assignments.empty()) {
                    for (const auto& inst : ea.instructions) {
                        if (const auto* st = std::get_if<StoreOp>(&inst.op);
                            st != nullptr && st->op == AssignmentOp::Assign && !st->expression.empty()) {
                            init_entry_overrides[st->target.name] = st->expression;
                        }
                    }
                }
            }
        }
    }

    // Initial variables
    for (const auto& var : model.variables) {
        std::string val = var.initial_value.empty() ? "0" : var.initial_value;
        if (auto oit = init_entry_overrides.find(var.name); oit != init_entry_overrides.end()) {
            val = oit->second;
        }
        if (var.type.is_boolean()) {
            if (val == "1" || val == "true" || val == "TRUE") {
                val = "TRUE";
            } else {
                val = "FALSE";
            }
        } else {
            val = to_smv_predicate(val);
        }
        out << "  init(" << sanitize_smv_ident(var.name) << ") := " << val << ";\n";
    }

    // Initial timer counters
    for (const auto& [st_name, max_dur] : state_max_timeouts) {
        out << "  init(timer_" << sanitize_smv_ident(st_name) << ") := 0;\n";
        out << "  next(timer_" << sanitize_smv_ident(st_name) << ") := case\n"
            << "    state = " << sanitize_smv_ident(st_name) << " & timer_" << sanitize_smv_ident(st_name) << " < "
            << max_dur << " : timer_" << sanitize_smv_ident(st_name) << " + 1;\n"
            << "    TRUE : 0;\n"
            << "  esac;\n";
    }
    out << "\n";

    // State transitions: next(state) := case ... esac;
    out << "  next(state) := case\n";
    auto sorted_transitions = model.transitions;
    std::stable_sort(sorted_transitions.begin(), sorted_transitions.end(), [](const auto& a, const auto& b) {
        auto pa = (a.priority == 0) ? std::numeric_limits<std::uint32_t>::max() : a.priority;
        auto pb = (b.priority == 0) ? std::numeric_limits<std::uint32_t>::max() : b.priority;
        return pa < pb;
    });

    for (const auto& t : sorted_transitions) {
        const std::string& src = t.source;
        const std::string dst =
            (t.target_is_history || t.target_is_deep_history) ? t.target : resolve_initial_leaf(t.target);
        std::string evt = t.event.empty() ? t.get_trigger_name() : t.event;

        if (src.empty() || dst.empty())
            continue;

        out << "    state = " << sanitize_smv_ident(src);
        if (std::holds_alternative<TimeTrigger>(t.trigger)) {
            const auto& tt = std::get<TimeTrigger>(t.trigger);
            std::uint64_t dur = tt.duration_in_ms();
            if (dur == 0)
                dur = 1;
            out << " & timer_" << sanitize_smv_ident(src) << " >= " << dur;
        } else if (std::holds_alternative<ChangeTrigger>(t.trigger)) {
            const auto& ct = std::get<ChangeTrigger>(t.trigger);
            if (!ct.raw_expression.empty()) {
                out << " & (" << to_smv_predicate(ct.raw_expression) << ")";
            }
        } else if (!evt.empty() && evt != "Anonymous" && evt != "none") {
            out << " & event = " << sanitize_smv_ident(evt);
        }
        if (!is_fallback_guard(t.guard)) {
            std::string guard_str = to_smv_predicate(resolve_guard_expr(*t.guard));
            out << " & (" << guard_str << ")";
        }
        out << " : " << sanitize_smv_ident(dst) << ";";
        std::string act = t.get_action();
        if (t.transition_action.has_value() && !t.transition_action->assignments.empty()) {
            act.clear();
            for (std::size_t i = 0; i < t.transition_action->assignments.size(); ++i) {
                if (i > 0) {
                    act += "; ";
                }
                const auto& asgn = t.transition_action->assignments[i];
                act += asgn.target.full_path() + " = " + asgn.expression;
            }
        }
        const bool has_kind = (t.kind == TransitionEdgeKind::Internal || t.kind == TransitionEdgeKind::Local);
        std::string change_expr;
        if (const auto* ct = std::get_if<ChangeTrigger>(&t.trigger); ct != nullptr && !ct->raw_expression.empty()) {
            change_expr = ct->raw_expression;
        }
        if (has_kind || !change_expr.empty() || !act.empty()) {
            out << " --";
            bool need_sep = false;
            if (t.kind == TransitionEdgeKind::Internal) {
                out << " kind=internal";
                need_sep = true;
            } else if (t.kind == TransitionEdgeKind::Local) {
                out << " kind=local";
                need_sep = true;
            }
            if (!change_expr.empty()) {
                if (need_sep)
                    out << " |";
                out << " change=" << change_expr;
                need_sep = true;
            }
            if (!act.empty()) {
                if (need_sep)
                    out << " |";
                out << " action: " << act;
            }
        }
        out << "\n";
    }
    out << "    TRUE : state;\n";
    out << "  esac;\n\n";

    // Data-path variable evolution: next(var) := case ... esac;
    for (const auto& var : model.variables) {
        if (var.type.is_string()) {
            continue;
        }
        bool has_assign = false;
        for (const auto& t : sorted_transitions) {
            if (t.source.empty() || t.target.empty() || !t.transition_action.has_value()) {
                continue;
            }
            for (const auto& assign : t.transition_action->assignments) {
                if ((assign.target.name == var.name || assign.target == var.name) &&
                    assign.op == AssignmentOp::Assign && !assign.expression.empty()) {
                    has_assign = true;
                    break;
                }
            }
            if (has_assign) {
                break;
            }
        }
        if (!has_assign) {
            continue;
        }

        std::string vname = sanitize_smv_ident(var.name);
        out << "  next(" << vname << ") := case\n";
        for (const auto& t : sorted_transitions) {
            if (t.source.empty() || t.target.empty() || !t.transition_action.has_value()) {
                continue;
            }
            const ActionAssignment* matched_assign = nullptr;
            for (const auto& assign : t.transition_action->assignments) {
                if ((assign.target.name == var.name || assign.target == var.name) &&
                    assign.op == AssignmentOp::Assign && !assign.expression.empty()) {
                    matched_assign = &assign;
                }
            }
            if (matched_assign == nullptr) {
                continue;
            }

            const std::string& src = t.source;
            std::string evt = t.event.empty() ? t.get_trigger_name() : t.event;
            out << "    state = " << sanitize_smv_ident(src);
            if (std::holds_alternative<TimeTrigger>(t.trigger)) {
                const auto& tt = std::get<TimeTrigger>(t.trigger);
                std::uint64_t dur = tt.duration_in_ms();
                if (dur == 0)
                    dur = 1;
                out << " & timer_" << sanitize_smv_ident(src) << " >= " << dur;
            } else if (!evt.empty() && evt != "Anonymous" && evt != "none") {
                out << " & event = " << sanitize_smv_ident(evt);
            }
            if (!is_fallback_guard(t.guard)) {
                std::string guard_str = to_smv_predicate(resolve_guard_expr(*t.guard));
                out << " & (" << guard_str << ")";
            }
            out << " : " << to_smv_predicate(matched_assign->expression) << ";\n";
        }
        out << "    TRUE : " << vname << ";\n";
        out << "  esac;\n\n";
    }

    // 3. Formal Properties (LTLSPEC & INVARSPEC)
    std::set<std::string> data_var_names;
    for (const auto& var : model.variables) {
        const std::string vn = sanitize_smv_ident(var.name);
        if (std::find(state_names.begin(), state_names.end(), vn) == state_names.end()) {
            data_var_names.insert(vn);
        }
    }
    for (const auto& port : model.ports) {
        const std::string pn = sanitize_smv_ident(port.name);
        if (std::find(state_names.begin(), state_names.end(), pn) == state_names.end()) {
            data_var_names.insert(pn);
        }
    }
    if (!model.properties.empty()) {
        out << "-- ============================================================================\n";
        out << "-- Formal Specifications & Verification Goals\n";
        out << "-- ============================================================================\n\n";

        for (const auto& prop : model.properties) {
            std::string prop_name = sanitize_smv_ident(prop.name);
            std::string smv_formula = to_smv_formula(prop, event_names, data_var_names);

            auto ast_has_ctl = [](auto& self, const PropertyAstNode& n) -> bool {
                if (n.op == TemporalOp::AG || n.op == TemporalOp::EG || n.op == TemporalOp::AF ||
                    n.op == TemporalOp::EF || n.op == TemporalOp::AX || n.op == TemporalOp::EX ||
                    n.op == TemporalOp::AU || n.op == TemporalOp::EU) {
                    return true;
                }
                for (const auto& c : n.children) {
                    if (self(self, c))
                        return true;
                }
                return false;
            };

            bool is_ctl = (prop.ast.has_value() && ast_has_ctl(ast_has_ctl, *prop.ast)) ||
                          prop.name.find("ctl") != std::string::npos ||
                          prop.description.find("CTL") != std::string::npos;
            if (!is_ctl) {
                static const std::regex ctl_re(R"(\b(AG|AF|EF|EG|AX|EX)\b|A\s*\[|E\s*\[)");
                is_ctl = std::regex_search(smv_formula, ctl_re);
            }

            if (prop.kind == PropertyKind::Invariant) {
                // INVARSPEC does not take the leading 'G' temporal operator
                std::string invar_formula = smv_formula;
                if (invar_formula.rfind("G (", 0) == 0 && invar_formula.back() == ')') {
                    invar_formula = invar_formula.substr(3, invar_formula.length() - 4);
                } else if (invar_formula.rfind("G(", 0) == 0 && invar_formula.back() == ')') {
                    invar_formula = invar_formula.substr(2, invar_formula.length() - 3);
                }
                out << "INVARSPEC -- " << prop_name << "\n";
                out << "  " << invar_formula << ";\n\n";
            } else if (is_ctl) {
                out << "CTLSPEC -- " << prop_name << "\n";
                out << "  " << smv_formula << ";\n\n";
            } else {
                out << "LTLSPEC -- " << prop_name << "\n";
                out << "  " << smv_formula << ";\n\n";
            }
        }
    }

    auto format_lifecycle_action = [](const ActionSignature& act) -> std::string {
        if (!act.assignments.empty()) {
            std::string s;
            for (std::size_t i = 0; i < act.assignments.size(); ++i) {
                if (i > 0) {
                    s += "; ";
                }
                s += act.assignments[i].target.full_path() + " = " + act.assignments[i].expression;
            }
            return s;
        }
        return act.name;
    };

    for (const auto& s : model.states) {
        if (!s.parent_state.empty() || s.is_composite || s.kind == StateKind::Parallel ||
            !s.initial_sub_state.empty() || s.has_history || s.has_deep_history ||
            (s.do_activity.has_value() && !s.do_activity->empty()) ||
            (s.time_invariant.has_value() && !s.time_invariant->empty())) {
            out << "-- @fsm:state name=" << sanitize_smv_ident(s.name);
            if (!s.parent_state.empty()) {
                out << " parent=" << sanitize_smv_ident(s.parent_state);
            }
            if (s.kind == StateKind::Parallel) {
                out << " kind=parallel";
            }
            if (s.is_composite) {
                out << " composite=true";
            }
            if (!s.initial_sub_state.empty()) {
                out << " initial=" << sanitize_smv_ident(s.initial_sub_state);
            }
            if (s.has_deep_history) {
                out << " history=deep";
            } else if (s.has_history) {
                out << " history=shallow";
            }
            if (s.do_activity.has_value() && !s.do_activity->empty()) {
                out << " do_activity=\"" << *s.do_activity << "\"";
            }
            if (s.time_invariant.has_value() && !s.time_invariant->empty()) {
                out << " invariant=\"" << *s.time_invariant << "\"";
            }
            out << "\n";
        }
        for (const auto& req : s.traceability_reqs) {
            if (!req.empty()) {
                out << "-- @fsm:req state=" << sanitize_smv_ident(s.name) << " req=\"" << req << "\"\n";
            }
        }
        for (const auto& ea : s.entry_actions) {
            std::string act_str = format_lifecycle_action(ea);
            if (!act_str.empty()) {
                out << "-- @fsm:entry state=" << sanitize_smv_ident(s.name) << " action=\"" << act_str << "\"\n";
            }
        }
        for (const auto& xa : s.exit_actions) {
            std::string act_str = format_lifecycle_action(xa);
            if (!act_str.empty()) {
                out << "-- @fsm:exit state=" << sanitize_smv_ident(s.name) << " action=\"" << act_str << "\"\n";
            }
        }
        for (const auto& dev : s.deferred_events) {
            if (!dev.empty()) {
                out << "-- @fsm:defer state=" << sanitize_smv_ident(s.name) << " event=" << sanitize_smv_ident(dev)
                    << "\n";
            }
        }
    }

    return out.str();
}

}  // namespace fsm::backend::formal
