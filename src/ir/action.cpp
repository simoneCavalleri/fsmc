#include "fsm/ir/action.hpp"

#include <cctype>
#include <regex>
#include <sstream>

namespace fsm::ir {

std::string LValueTarget::full_path() const {
    std::string res = name;
    for (const auto& member : member_path) {
        res += "." + member;
    }
    if (constant_index.has_value()) {
        res += "[" + std::to_string(*constant_index) + "]";
    }
    return res;
}

std::string LValueTarget::scoped_path() const {
    std::string prefix;
    if (scope == LValueScope::Register) {
        prefix = "reg.";
    } else if (scope == LValueScope::OutPort) {
        prefix = "out.";
    } else if (scope == LValueScope::Local) {
        prefix = "local.";
    }
    return prefix + full_path();
}

bool LValueTarget::operator==(const char* str) const noexcept {
    return str != nullptr && (full_path() == str || scoped_path() == str || name == str);
}

bool LValueTarget::operator==(const std::string& str) const noexcept {
    return full_path() == str || scoped_path() == str || name == str;
}

bool LValueTarget::operator==(std::string_view str) const noexcept {
    return full_path() == str || scoped_path() == str || name == str;
}

void LValueTarget::parse_from_string(std::string_view str) {
    while (!str.empty() && std::isspace(static_cast<unsigned char>(str.front())) != 0)
        str.remove_prefix(1);
    while (!str.empty() && std::isspace(static_cast<unsigned char>(str.back())) != 0)
        str.remove_suffix(1);
    if (str.empty())
        return;

    if (str.starts_with("out.")) {
        scope = LValueScope::OutPort;
        str.remove_prefix(4);
    } else if (str.starts_with("reg.")) {
        scope = LValueScope::Register;
        str.remove_prefix(4);
    } else if (str.starts_with("local.")) {
        scope = LValueScope::Local;
        str.remove_prefix(6);
    }

    auto bracket_pos = str.find('[');
    if (bracket_pos != std::string_view::npos) {
        auto close_pos = str.find(']', bracket_pos);
        if (close_pos != std::string_view::npos) {
            std::string_view idx_str = str.substr(bracket_pos + 1, close_pos - bracket_pos - 1);
            try {
                constant_index = static_cast<std::uint32_t>(std::stoul(std::string(idx_str)));
            } catch (...) {
            }
            str = str.substr(0, bracket_pos);
        }
    }

    size_t dot_pos = str.find('.');
    if (dot_pos == std::string_view::npos) {
        name = std::string(str);
    } else {
        name = std::string(str.substr(0, dot_pos));
        std::string_view rest = str.substr(dot_pos + 1);
        while (!rest.empty()) {
            size_t next_dot = rest.find('.');
            if (next_dot == std::string_view::npos) {
                member_path.emplace_back(rest);
                break;
            }
            member_path.emplace_back(rest.substr(0, next_dot));
            rest.remove_prefix(next_dot + 1);
        }
    }
}

ActionAssignment::ActionAssignment(LValueTarget tgt, std::string expr, AssignmentOp assign_op)
    : target(std::move(tgt)), op(assign_op), expression(std::move(expr)) {
    if (!expression.empty()) {
        expr_ast = ExpressionAstNode::parse(expression);
    }
}

ActionAssignment::ActionAssignment(LValueTarget tgt, AssignmentOp assign_op, ExpressionAstNode ast)
    : target(std::move(tgt)), op(assign_op), expression(ast.to_string()), expr_ast(std::move(ast)) {}

ActionAssignment::ActionAssignment(LValueTarget tgt, ExpressionAstNode ast)
    : ActionAssignment(std::move(tgt), AssignmentOp::Assign, std::move(ast)) {}

ActionAssignment ActionAssignment::parse(std::string_view statement) {
    // Find operator: =, +=, -=, *=, /=, %=, <<=, >>=, &=, |=, ^=
    const std::pair<std::string_view, AssignmentOp> ops[] = {
        {"<<=", AssignmentOp::ShlAssign}, {">>=", AssignmentOp::ShrAssign}, {"+=", AssignmentOp::AddAssign},
        {"-=", AssignmentOp::SubAssign},  {"*=", AssignmentOp::MulAssign},  {"/=", AssignmentOp::DivAssign},
        {"%=", AssignmentOp::ModAssign},  {"&=", AssignmentOp::AndAssign},  {"|=", AssignmentOp::OrAssign},
        {"^=", AssignmentOp::XorAssign},  {"=", AssignmentOp::Assign}};

    for (const auto& [op_str, op_kind] : ops) {
        size_t pos = statement.find(op_str);
        while (pos != std::string_view::npos && op_str == "=") {
            bool prev_is_rel = (pos > 0) && (statement[pos - 1] == '<' || statement[pos - 1] == '>' ||
                                             statement[pos - 1] == '!' || statement[pos - 1] == '=');
            bool next_is_eq = (pos + 1 < statement.size()) && (statement[pos + 1] == '=');
            if (!prev_is_rel && !next_is_eq) {
                break;
            }
            pos = statement.find(op_str, pos + 1);
        }
        if (pos != std::string_view::npos) {
            std::string_view lhs = statement.substr(0, pos);
            std::string_view rhs = statement.substr(pos + op_str.size());

            // Trim lhs
            while (!lhs.empty() && std::isspace(static_cast<unsigned char>(lhs.front())) != 0)
                lhs.remove_prefix(1);
            while (!lhs.empty() && std::isspace(static_cast<unsigned char>(lhs.back())) != 0)
                lhs.remove_suffix(1);

            // Trim rhs
            while (!rhs.empty() && std::isspace(static_cast<unsigned char>(rhs.front())) != 0)
                rhs.remove_prefix(1);
            while (!rhs.empty() && (std::isspace(static_cast<unsigned char>(rhs.back())) != 0 || rhs.back() == ';'))
                rhs.remove_suffix(1);

            return ActionAssignment(LValueTarget(lhs), std::string(rhs), op_kind);
        }
    }
    return ActionAssignment(LValueTarget(statement), "");
}

std::optional<ActionSignature> try_parse_assignment_action(std::string_view raw_action,
                                                           const std::string& fallback_prefix) {
    static const std::regex assign_regex(
        R"(^((?:(?:out|in|reg|local)\.)?)?(?:(?:service|context)\.)?([A-Za-z_][A-Za-z0-9_]*(?:\.[A-Za-z_][A-Za-z0-9_]*)*)\s*(=|\+=|-=|\*=|\/=)\s*(.+)$)",
        std::regex::optimize);
    static const std::regex inc_regex(
        R"(^((?:(?:out|in|reg|local)\.)?)?(?:(?:service|context)\.)?([A-Za-z_][A-Za-z0-9_]*(?:\.[A-Za-z_][A-Za-z0-9_]*)*)\s*(\+\+|--)$)",
        std::regex::optimize);
    static const std::regex send_regex(
        R"(^send\s+(?:new\s+)?([A-Za-z_][A-Za-z0-9_]*)(?:\s*\(([^)]*)\))?(?:\s+via\s+([A-Za-z_][A-Za-z0-9_]*))?$)",
        std::regex::optimize);

    std::vector<ActionAssignment> assignments;
    std::vector<ActionAstNode> instructions;
    std::string raw_str(raw_action);
    std::stringstream ss(raw_str);
    std::string stmt;
    while (std::getline(ss, stmt, ';')) {
        size_t first = stmt.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            continue;
        }
        size_t last = stmt.find_last_not_of(" \t\r\n");
        std::string trimmed = stmt.substr(first, last - first + 1);
        std::smatch m;
        if (std::regex_match(trimmed, m, assign_regex)) {
            std::string scope_prefix = m[1].str();
            std::string var_path = m[2].str();
            std::string op = m[3].str();
            std::string rhs = m[4].str();
            size_t rfirst = rhs.find_first_not_of(" \t\r\n");
            size_t rlast = rhs.find_last_not_of(" \t\r\n");
            if (rfirst != std::string::npos) {
                rhs = rhs.substr(rfirst, rlast - rfirst + 1);
            }
            LValueTarget tgt(scope_prefix + var_path);
            std::string resolved_rhs = rhs;
            if (op == "+=") {
                resolved_rhs = var_path + " + " + rhs;
            } else if (op == "-=") {
                resolved_rhs = var_path + " - " + rhs;
            } else if (op == "*=") {
                resolved_rhs = var_path + " * (" + rhs + ")";
            } else if (op == "/=") {
                resolved_rhs = var_path + " / (" + rhs + ")";
            }
            assignments.push_back({tgt, resolved_rhs});
            instructions.emplace_back(StoreOp{tgt, AssignmentOp::Assign, resolved_rhs, std::nullopt});
        } else if (std::regex_match(trimmed, m, inc_regex)) {
            std::string scope_prefix = m[1].str();
            std::string var_path = m[2].str();
            std::string op = m[3].str();
            LValueTarget tgt(scope_prefix + var_path);
            std::string resolved_rhs = (op == "++") ? (var_path + " + 1") : (var_path + " - 1");
            assignments.push_back({tgt, resolved_rhs});
            instructions.emplace_back(StoreOp{tgt, AssignmentOp::Assign, resolved_rhs, std::nullopt});
        } else if (std::regex_match(trimmed, m, send_regex)) {
            SignalEmitOp emit_op;
            emit_op.signal_name = m[1].str();
            if (m[2].matched) {
                std::stringstream arg_ss(m[2].str());
                std::string arg;
                while (std::getline(arg_ss, arg, ',')) {
                    size_t af = arg.find_first_not_of(" \t\r\n");
                    if (af != std::string::npos) {
                        size_t al = arg.find_last_not_of(" \t\r\n");
                        emit_op.arguments.push_back(arg.substr(af, al - af + 1));
                    }
                }
            }
            if (m[3].matched && !m[3].str().empty()) {
                emit_op.target_port = m[3].str();
            }
            instructions.emplace_back(std::move(emit_op));
        }
    }

    if (assignments.empty() && instructions.empty()) {
        return std::nullopt;
    }
    std::string target_id;
    if (!assignments.empty()) {
        target_id = assignments.front().target.name;
    } else if (const auto* se = std::get_if<SignalEmitOp>(&instructions.front().op)) {
        target_id = "send_" + se->signal_name;
    } else {
        target_id = "act";
    }
    for (char& ch : target_id) {
        if (std::isalnum(static_cast<unsigned char>(ch)) == 0 && ch != '_') {
            ch = '_';
        }
    }
    ActionSignature sig(fallback_prefix + "_" + target_id);
    sig.assignments = std::move(assignments);
    const bool has_non_store_inst = std::any_of(instructions.begin(), instructions.end(), [](const ActionAstNode& i) {
        return !std::holds_alternative<StoreOp>(i.op);
    });
    if (has_non_store_inst) {
        sig.instructions = std::move(instructions);
    }
    return sig;
}

std::string format_action_expression(const ActionSignature& act) {
    std::vector<std::string> parts;
    bool has_inst_writes = false;
    for (const auto& inst : act.instructions) {
        if (std::holds_alternative<StoreOp>(inst.op) || std::holds_alternative<PortWriteOp>(inst.op)) {
            has_inst_writes = true;
            break;
        }
    }
    if (!has_inst_writes) {
        for (const auto& a : act.assignments) {
            parts.push_back(a.target.full_path() + " " + std::string(assignment_op_to_string(a.op)) + " " +
                            a.expression);
        }
    }
    for (const auto& inst : act.instructions) {
        if (const auto* st = std::get_if<StoreOp>(&inst.op)) {
            parts.push_back(st->target.full_path() + " " + std::string(assignment_op_to_string(st->op)) + " " +
                            st->expression);
        } else if (const auto* pw = std::get_if<PortWriteOp>(&inst.op)) {
            parts.push_back(pw->port_name + " = " + pw->expression);
        } else if (const auto* se = std::get_if<SignalEmitOp>(&inst.op)) {
            std::string s = "send " + se->signal_name;
            if (!se->arguments.empty()) {
                s += "(";
                for (std::size_t i = 0; i < se->arguments.size(); ++i) {
                    if (i > 0) {
                        s += ", ";
                    }
                    s += se->arguments[i];
                }
                s += ")";
            }
            if (se->target_port.has_value() && !se->target_port->empty()) {
                s += " via " + *se->target_port;
            }
            parts.push_back(std::move(s));
        } else if (const auto* call = std::get_if<ActionCallOp>(&inst.op)) {
            std::string s;
            const bool has_res = call->result_target.has_value() && !call->result_target->name.empty();
            if (has_res) {
                s += call->result_target->full_path() + " = ";
            }
            s += call->function_name;
            if (has_res || !call->arguments.empty()) {
                s += "(";
                for (std::size_t i = 0; i < call->arguments.size(); ++i) {
                    if (i > 0) {
                        s += ", ";
                    }
                    s += call->arguments[i];
                }
                s += ")";
            }
            parts.push_back(std::move(s));
        }
    }
    if (!parts.empty()) {
        std::string expr;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (i > 0) {
                expr += "; ";
            }
            expr += parts[i];
        }
        return expr;
    }
    return act.name;
}

}  // namespace fsm::ir
