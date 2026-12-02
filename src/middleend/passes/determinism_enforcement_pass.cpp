#include "fsm/middleend/passes/determinism_enforcement_pass.hpp"

#include <algorithm>
#include <limits>
#include <map>

namespace fsm::middleend::passes {

using namespace fsm::ir;
using namespace fsm::diagnostic;

bool DeterminismEnforcementPass::run(FsmIr& ir, DiagnosticEngine& diag) {
    // Group transitions by (source, canonical_trigger_key)
    std::map<std::pair<std::string, std::string>, std::vector<TransitionEdge*>> groups;
    for (auto& t : ir.transitions) {
        std::string src = t.source;
        groups[{src, t.canonical_trigger_key()}].push_back(&t);
    }

    for (const auto& [key, trans_list] : groups) {
        const auto& [src, evt] = key;
        if (trans_list.size() <= 1)
            continue;
        if (const auto* src_node = ir.find_state(src); src_node != nullptr && src_node->kind == StateKind::Fork) {
            continue;
        }

        // Count unconditional transitions (no guard)
        std::size_t unconditional_count = 0;
        std::map<std::uint32_t, std::size_t> priority_counts;

        for (const auto* t : trans_list) {
            if (!t->guard.has_value() || t->guard->empty()) {
                ++unconditional_count;
            }
            ++priority_counts[t->priority];
        }

        // If multiple unconditional transitions share the same priority -> non-deterministic collision!
        if (unconditional_count > 1) {
            bool has_priority_tie = false;
            for (const auto& [prio, cnt] : priority_counts) {
                if (cnt > 1) {
                    has_priority_tie = true;
                    break;
                }
            }
            if (has_priority_tie) {
                diag.report(Diagnostic::safety_critical(
                    "W_NONDETERMINISTIC_CONFLICT",
                    "State '" + src + "' has multiple non-deterministic outgoing transitions for event '" + evt +
                        "' with identical priority levels."));
            }
        }
    }

    auto is_else_guard = [](const std::optional<std::string>& g) -> bool {
        return g.has_value() && (*g == "else" || *g == "otherwise" || *g == "default");
    };

    // Sort entire transition table canonically: (source, event, priority, non-else before else, target)
    std::stable_sort(ir.transitions.begin(), ir.transitions.end(),
                     [&](const TransitionEdge& a, const TransitionEdge& b) {
                         if (a.source != b.source)
                             return a.source < b.source;
                         if (a.event != b.event)
                             return a.event < b.event;
                         auto pa = (a.priority == 0) ? std::numeric_limits<std::uint32_t>::max() : a.priority;
                         auto pb = (b.priority == 0) ? std::numeric_limits<std::uint32_t>::max() : b.priority;
                         if (pa != pb)
                             return pa < pb;  // Canonical precedence: lower non-zero number = higher priority
                         const bool a_else = is_else_guard(a.guard);
                         const bool b_else = is_else_guard(b.guard);
                         if (a_else != b_else)
                             return !a_else;  // Guarded branches must always evaluate before [else] fallbacks
                         return a.target < b.target;
                     });

    return true;
}

}  // namespace fsm::middleend::passes
