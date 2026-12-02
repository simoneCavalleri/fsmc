#include "fsm/middleend/passes/wcet_analysis_pass.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <unordered_map>
#include <vector>

namespace fsm::middleend::passes {

using namespace fsm::ir;
using namespace fsm::diagnostic;

bool WcetAnalysisPass::run(FsmIr& ir, DiagnosticEngine& diag) {
    has_zeno_cycle_ = false;
    max_micro_steps_ = 0;

    // Build directed adjacency list of eventless / micro-step transitions (ordered map for deterministic diagnostics)
    std::map<std::string, std::vector<std::string>> adj;
    for (const auto& s : ir.states) {
        adj[s.name] = {};
    }
    for (const auto& c : ir.choice_nodes) {
        adj[c.name] = {};
    }

    auto is_microstep_transition = [&](const TransitionEdge& t) {
        // Sampled change-trigger edge detectors & shadow-register resets are evaluated once per
        // discrete sampling cycle and cannot spin in zero-time Zeno cycles.
        if (t.guard.has_value() && t.guard->find("__change_") != std::string::npos) {
            return false;
        }
        return ir.is_choice_node(t.source) || t.is_zero_time_eventless();
    };

    for (const auto& t : ir.transitions) {
        if (is_microstep_transition(t)) {
            if (!t.target.empty() && t.source != t.target) {
                adj[t.source].push_back(t.target);
            } else if (t.source == t.target && !t.source.empty()) {
                // Direct self-loop on eventless transition is an immediate Zeno cycle
                has_zeno_cycle_ = true;
                diag.report(Diagnostic::error("E_ZENO_CYCLE", "Direct eventless self-loop on state '" + t.source +
                                                                  "' constitutes an infinite Zeno-cycle."));
            }
        }
    }

    // Detect cycles in micro-step DAG using DFS (white-gray-black coloring)
    // 0: Unvisited, 1: Visiting (in current stack), 2: Visited
    std::unordered_map<std::string, int> color;
    std::vector<std::string> path_stack;

    std::function<void(const std::string&)> dfs_cycle = [&](const std::string& u) {
        color[u] = 1;
        path_stack.push_back(u);

        if (auto it = adj.find(u); it != adj.end()) {
            for (const auto& v : it->second) {
                if (color[v] == 1) {
                    has_zeno_cycle_ = true;
                    std::string cycle_str;
                    bool in_cycle = false;
                    for (const auto& node : path_stack) {
                        if (node == v)
                            in_cycle = true;
                        if (in_cycle) {
                            if (!cycle_str.empty())
                                cycle_str += " -> ";
                            cycle_str += node;
                        }
                    }
                    cycle_str += " -> " + v;
                    diag.report(Diagnostic::error(
                        "E_ZENO_CYCLE",
                        "Detected Zeno-cycle (infinite micro-step loop without time advance): " + cycle_str));
                } else if (color[v] == 0) {
                    dfs_cycle(v);
                }
            }
        }

        path_stack.pop_back();
        color[u] = 2;
    };

    for (const auto& [node, _] : adj) {
        if (color[node] == 0) {
            dfs_cycle(node);
        }
    }

    // If no cycles, compute longest path (WCET micro-step bound) via dynamic programming
    if (!has_zeno_cycle_) {
        std::unordered_map<std::string, std::size_t> memo;
        std::function<std::size_t(const std::string&)> get_longest = [&](const std::string& u) -> std::size_t {
            if (auto mit = memo.find(u); mit != memo.end()) {
                return mit->second;
            }
            std::size_t max_child = 0;
            if (auto it = adj.find(u); it != adj.end()) {
                for (const auto& v : it->second) {
                    max_child = std::max(max_child, 1 + get_longest(v));
                }
            }
            memo[u] = max_child;
            return max_child;
        };

        for (const auto& [node, _] : adj) {
            max_micro_steps_ = std::max(max_micro_steps_, get_longest(node));
        }

        if (max_micro_steps_ > threshold_) {
            diag.report(Diagnostic::warning("W_WCET_HIGH_MICROSTEPS",
                                            "Longest chained micro-step sequence (" + std::to_string(max_micro_steps_) +
                                                ") exceeds configured real-time latency threshold (" +
                                                std::to_string(threshold_) + ")."));
        } else {
            diag.report(Diagnostic::info("I_WCET_BOUND", "Certified maximum micro-step bound per macro-step: " +
                                                             std::to_string(max_micro_steps_) + " steps."));
        }
    }

    return !has_zeno_cycle_;
}

}  // namespace fsm::middleend::passes
