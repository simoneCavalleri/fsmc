#include "fsm/middleend/passes/orthogonal_product_pass.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "fsm/ir/identifier_utils.hpp"

namespace fsm::middleend::passes {

using namespace fsm::ir;
using namespace fsm::diagnostic;

bool OrthogonalProductPass::run(FsmIr& ir, DiagnosticEngine& diag) {
    bool modified = false;

    // Iterate over states looking for parallel / orthogonal regions
    std::vector<std::string> parallel_state_names;
    for (const auto& s : ir.states) {
        if (s.kind == StateKind::Parallel || !s.orthogonal_regions.empty()) {
            parallel_state_names.push_back(s.name);
        }
    }

    for (const auto& p_name : parallel_state_names) {
        const auto* parent = ir.find_state(p_name);
        if (parent == nullptr) {
            continue;
        }

        if (parent->orthogonal_regions.size() < 2) {
            if (parent->kind == StateKind::Parallel) {
                diag.report(Diagnostic::error(
                    "EORTHO001", "parallel state '" + parent->name + "' requires at least two orthogonal regions"));
            }
            continue;
        }

        if (expand_parallel_state(ir, p_name, diag)) {
            modified = true;
        }
    }

    if (modified) {
        ir.normalize_hierarchy();
        ir.canonicalize();
    }

    return modified;
}

bool OrthogonalProductPass::expand_parallel_state(FsmIr& ir, const std::string& parent_name, DiagnosticEngine& diag) {
    const auto* initial_parent = ir.find_state(parent_name);
    if (initial_parent == nullptr) {
        return false;
    }
    const auto declared_regions = initial_parent->orthogonal_regions;
    std::vector<RegionInfo> regions;
    std::unordered_set<std::string> all_sub_state_names;

    for (const auto& reg : declared_regions) {
        RegionInfo rinfo;
        rinfo.region_id = reg.name.empty() ? reg.id : reg.name;

        // 1. Discover member states
        for (const auto& sid : reg.state_ids) {
            const auto* st = ir.find_state(sid);
            if (st != nullptr) {
                rinfo.states.push_back(st->name);
            } else {
                rinfo.states.push_back(sid);
            }
        }

        // Also check states whose parent is this region or parent
        if (rinfo.states.empty()) {
            for (const auto& s : ir.states) {
                if (s.parent_state == reg.id || s.parent_state == reg.name) {
                    rinfo.states.push_back(s.name);
                }
            }
        }

        // Fallback: if region itself is a state node with children
        if (rinfo.states.empty()) {
            const auto* reg_node = ir.find_state(reg.id);
            if (reg_node != nullptr && !reg_node->children_ids.empty()) {
                for (const auto& cid : reg_node->children_ids) {
                    const auto* ch = ir.find_state_by_id(cid);
                    if (ch != nullptr) {
                        rinfo.states.push_back(ch->name);
                    }
                }
            }
        }

        // If still empty, use region itself as atomic state
        if (rinfo.states.empty()) {
            rinfo.states.push_back(reg.id.empty() ? reg.name : reg.id);
        }

        // Deduplicate states in region
        std::vector<std::string> unique_states;
        for (const auto& sn : rinfo.states) {
            if (std::find(unique_states.begin(), unique_states.end(), sn) == unique_states.end()) {
                unique_states.push_back(sn);
                all_sub_state_names.insert(sn);
            }
        }
        rinfo.states = std::move(unique_states);

        // Determine initial state
        if (!reg.initial_state_id.empty() &&
            std::find(rinfo.states.begin(), rinfo.states.end(), reg.initial_state_id) != rinfo.states.end()) {
            rinfo.initial_state = reg.initial_state_id;
        } else if (!rinfo.states.empty()) {
            rinfo.initial_state = rinfo.states.front();
        }

        regions.push_back(std::move(rinfo));
    }

    if (regions.size() < 2) {
        return false;
    }

    // Check product state space explosion bound (overflow-safe pre-multiplication check)
    std::size_t total_product_states = 1;
    for (const auto& reg : regions) {
        if (reg.states.empty()) {
            diag.report(Diagnostic::error(
                "EORTHO001", "region '" + reg.region_id + "' in parallel state '" + parent_name + "' has no states"));
            return false;
        }
        if (reg.states.size() > max_product_states / total_product_states) {
            diag.report(Diagnostic::error("EORTHO003", "parallel state '" + parent_name +
                                                           "' Cartesian product state space exceeds bound (" +
                                                           std::to_string(max_product_states) + ")"));
            return false;
        }
        total_product_states *= reg.states.size();
    }

    // 2. Cartesian product calculation
    std::vector<std::vector<std::string>> product_tuples;
    std::vector<std::string> current_tuple(regions.size());

    std::function<void(std::size_t)> generate_cartesian = [&](std::size_t reg_idx) {
        if (reg_idx == regions.size()) {
            product_tuples.push_back(current_tuple);
            return;
        }
        for (const auto& st : regions[reg_idx].states) {
            current_tuple[reg_idx] = st;
            generate_cartesian(reg_idx + 1);
        }
    };
    generate_cartesian(0);

    auto tuple_to_name = [&](const std::vector<std::string>& tup) -> std::string {
        std::string name = parent_name + "_";
        for (std::size_t i = 0; i < tup.size(); ++i) {
            if (i > 0)
                name += "_";
            name += tup[i];
        }
        return name;
    };

    // Determine initial product tuple
    std::vector<std::string> init_tuple;
    for (const auto& reg : regions) {
        init_tuple.push_back(reg.initial_state);
    }
    std::string initial_product_state_name = tuple_to_name(init_tuple);

    // 3. Create product state nodes
    std::vector<StateNode> new_product_states;
    std::unordered_map<std::string, std::string> state_to_first_product;
    std::unordered_map<std::string, std::vector<std::string>> state_to_all_products;

    for (const auto& tup : product_tuples) {
        std::string s_name = tuple_to_name(tup);
        StateNode node(s_name, "Cartesian product state of " + parent_name, parent_name);
        node.kind = StateKind::Atomic;
        // Mark this state so that normalize_hierarchy does not clear its
        // parent_state — the hierarchical relationship with the Parallel parent
        // is required for the runtime is_substate_of check.
        node.pinned_parent = true;

        // Record active orthogonal component states & region names for ModelChecker/runtime membership queries
        for (std::size_t r_idx = 0; r_idx < tup.size(); ++r_idx) {
            const std::string& member = tup[r_idx];
            if (std::find(node.orthogonal_components.begin(), node.orthogonal_components.end(), member) ==
                node.orthogonal_components.end()) {
                node.orthogonal_components.push_back(member);
            }
            if (r_idx < regions.size() && !regions[r_idx].region_id.empty() &&
                std::find(node.orthogonal_components.begin(), node.orthogonal_components.end(),
                          regions[r_idx].region_id) == node.orthogonal_components.end()) {
                node.orthogonal_components.push_back(regions[r_idx].region_id);
            }
        }

        // Combine entry and exit actions from active member states (deduplicated by full signature)
        for (const auto& member : tup) {
            const auto* m_node = ir.find_state(member);
            if (m_node != nullptr) {
                if (m_node->time_invariant.has_value() && !m_node->time_invariant->empty()) {
                    if (!node.time_invariant.has_value() || node.time_invariant->empty() ||
                        m_node->time_invariant->duration_in_ms() < node.time_invariant->duration_in_ms()) {
                        node.time_invariant = m_node->time_invariant;
                    }
                }
                for (const auto& act : m_node->entry_actions) {
                    if (std::none_of(node.entry_actions.begin(), node.entry_actions.end(),
                                     [&](const auto& existing) { return existing == act; })) {
                        node.entry_actions.push_back(act);
                    }
                }
                for (const auto& act : m_node->exit_actions) {
                    if (std::none_of(node.exit_actions.begin(), node.exit_actions.end(),
                                     [&](const auto& existing) { return existing == act; })) {
                        node.exit_actions.push_back(act);
                    }
                }
                for (const auto& dev : m_node->deferred_events) {
                    if (std::find(node.deferred_events.begin(), node.deferred_events.end(), dev) ==
                        node.deferred_events.end()) {
                        node.deferred_events.push_back(dev);
                    }
                }
                for (const auto& req : m_node->traceability_reqs) {
                    if (std::find(node.traceability_reqs.begin(), node.traceability_reqs.end(), req) ==
                        node.traceability_reqs.end()) {
                        node.traceability_reqs.push_back(req);
                    }
                }
                if (m_node->do_activity_action.has_value() && (!m_node->do_activity_action->assignments.empty() ||
                                                               !m_node->do_activity_action->instructions.empty())) {
                    if (!node.do_activity_action.has_value()) {
                        node.do_activity_action = *m_node->do_activity_action;
                    } else {
                        if (!m_node->do_activity_action->name.empty()) {
                            if (!node.do_activity_action->name.empty()) {
                                node.do_activity_action->name += "_and_" + m_node->do_activity_action->name;
                            } else {
                                node.do_activity_action->name = m_node->do_activity_action->name;
                            }
                        }
                        for (const auto& a : m_node->do_activity_action->assignments) {
                            node.do_activity_action->assignments.push_back(a);
                        }
                        for (const auto& inst : m_node->do_activity_action->instructions) {
                            node.do_activity_action->instructions.push_back(inst);
                        }
                    }
                    node.do_activity = node.do_activity_action->name;
                } else if (m_node->do_activity.has_value() && !m_node->do_activity->empty() &&
                           !node.do_activity_action.has_value()) {
                    if (!node.do_activity.has_value() || node.do_activity->empty()) {
                        node.do_activity = m_node->do_activity;
                    } else {
                        *node.do_activity += "_and_" + *m_node->do_activity;
                    }
                }
            }
        }

        new_product_states.push_back(std::move(node));

        for (const auto& member : tup) {
            state_to_all_products[member].push_back(s_name);
            if (state_to_first_product.find(member) == state_to_first_product.end()) {
                state_to_first_product[member] = s_name;
            }
        }
    }

    // 4. Synthesize transitions between product states
    std::vector<TransitionEdge> new_product_transitions;

    // Collect all intra-region transitions
    std::vector<TransitionEdge> intra_transitions;
    for (const auto& t : ir.transitions) {
        if (all_sub_state_names.count(t.source) > 0 && all_sub_state_names.count(t.target) > 0) {
            intra_transitions.push_back(t);
        }
    }

    // Distinct events occurring within regions
    std::set<std::string> region_events;
    for (const auto& t : intra_transitions) {
        if (!t.event.empty()) {
            region_events.insert(t.event);
        }
    }

    for (const auto& tup : product_tuples) {
        std::string src_product = tuple_to_name(tup);

        for (const auto& ev : region_events) {
            std::vector<std::vector<const TransitionEdge*>> matching_per_region(regions.size());
            bool any_transitioned = false;
            for (std::size_t r = 0; r < regions.size(); ++r) {
                const std::string& current_state = tup[r];
                for (const auto& t : intra_transitions) {
                    if (t.source == current_state && t.event == ev) {
                        matching_per_region[r].push_back(&t);
                        any_transitioned = true;
                    }
                }
            }

            if (!any_transitioned) {
                continue;
            }

            std::vector<const TransitionEdge*> chosen_transitions(regions.size(), nullptr);
            std::function<void(std::size_t)> build_combinations = [&](std::size_t r) {
                if (r == regions.size()) {
                    std::vector<std::string> next_tup = tup;
                    std::vector<std::string> guards;
                    std::vector<std::string> actions;
                    std::vector<std::string> external_action_calls;
                    std::vector<ActionAssignment> assignments;
                    std::vector<ActionAstNode> instructions;
                    std::optional<ActionSignature> cond_action;
                    std::vector<std::string> clock_resets;
                    std::uint32_t priority = 0;
                    bool any_chosen = false;
                    bool all_internal = true;
                    std::optional<TriggerVariant> preserved_trigger;

                    for (std::size_t idx = 0; idx < regions.size(); ++idx) {
                        const auto* t = chosen_transitions[idx];
                        if (t == nullptr) {
                            continue;
                        }
                        any_chosen = true;
                        if (!preserved_trigger.has_value() && (std::holds_alternative<TimeTrigger>(t->trigger) ||
                                                               std::holds_alternative<ChangeTrigger>(t->trigger))) {
                            preserved_trigger = t->trigger;
                        }
                        if (t->kind != TransitionEdgeKind::Internal) {
                            all_internal = false;
                        }
                        next_tup[idx] = t->target;
                        if (t->guard.has_value() && !t->guard->empty()) {
                            guards.push_back(*t->guard);
                        }
                        if (t->transition_action.has_value()) {
                            if (!t->transition_action->name.empty()) {
                                actions.push_back(t->transition_action->name);
                                if (t->transition_action->assignments.empty() &&
                                    t->transition_action->instructions.empty()) {
                                    external_action_calls.push_back(t->transition_action->name);
                                }
                            }
                            for (const auto& a : t->transition_action->assignments) {
                                assignments.push_back(a);
                            }
                            for (const auto& inst : t->transition_action->instructions) {
                                instructions.push_back(inst);
                            }
                        }
                        if (t->condition_action.has_value()) {
                            if (!cond_action.has_value()) {
                                cond_action = t->condition_action;
                            } else {
                                if (!t->condition_action->name.empty()) {
                                    if (!cond_action->name.empty()) {
                                        cond_action->name += "_and_" + t->condition_action->name;
                                    } else {
                                        cond_action->name = t->condition_action->name;
                                    }
                                }
                                for (const auto& a : t->condition_action->assignments) {
                                    cond_action->assignments.push_back(a);
                                }
                                for (const auto& inst : t->condition_action->instructions) {
                                    cond_action->instructions.push_back(inst);
                                }
                            }
                        }
                        for (const auto& cr : t->clock_resets) {
                            clock_resets.push_back(cr);
                        }
                        if (priority == 0 && t->priority != 0) {
                            priority = t->priority;
                        }
                    }

                    std::string dst_product = tuple_to_name(next_tup);
                    std::vector<std::string> skip_exit;
                    std::vector<std::string> skip_entry;
                    if (src_product != dst_product) {
                        for (std::size_t idx = 0; idx < regions.size(); ++idx) {
                            if (tup[idx] == next_tup[idx]) {
                                if (const auto* m_node = ir.find_state(tup[idx])) {
                                    for (const auto& act : m_node->exit_actions) {
                                        if (!act.name.empty()) {
                                            skip_exit.push_back(act.name);
                                        }
                                    }
                                    for (const auto& act : m_node->entry_actions) {
                                        if (!act.name.empty()) {
                                            skip_entry.push_back(act.name);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    TransitionEdge pt;
                    pt.source = src_product;
                    pt.source_id = compute_deterministic_id(src_product);
                    pt.target = dst_product;
                    pt.target_id = compute_deterministic_id(dst_product);
                    pt.event = ev;
                    pt.trigger = preserved_trigger.has_value() ? *preserved_trigger : TriggerVariant(SignalTrigger(ev));
                    pt.kind = (any_chosen && all_internal && src_product == dst_product) ? TransitionEdgeKind::Internal
                                                                                         : TransitionEdgeKind::External;
                    pt.priority = priority;
                    pt.clock_resets = std::move(clock_resets);
                    pt.condition_action = std::move(cond_action);
                    pt.skip_exit_actions = std::move(skip_exit);
                    pt.skip_entry_actions = std::move(skip_entry);
                    for (std::size_t idx = 0; idx < regions.size(); ++idx) {
                        const auto* t = chosen_transitions[idx];
                        if (t != nullptr) {
                            for (const auto& req : t->traceability_reqs) {
                                if (std::find(pt.traceability_reqs.begin(), pt.traceability_reqs.end(), req) ==
                                    pt.traceability_reqs.end()) {
                                    pt.traceability_reqs.push_back(req);
                                }
                            }
                        }
                    }

                    if (!guards.empty()) {
                        if (guards.size() == 1) {
                            pt.set_guard(guards[0]);
                        } else {
                            std::string combined_guard;
                            for (std::size_t i = 0; i < guards.size(); ++i) {
                                if (i > 0)
                                    combined_guard += " && ";
                                combined_guard += "(" + guards[i] + ")";
                            }
                            pt.set_guard(combined_guard);
                        }
                    }
                    if (!assignments.empty() || !actions.empty() || !instructions.empty()) {
                        std::string combined_act;
                        for (std::size_t i = 0; i < actions.size(); ++i) {
                            if (i > 0)
                                combined_act += "_and_";
                            combined_act += sanitize_identifier(actions[i]);
                        }
                        if (actions.size() > 1 && !external_action_calls.empty()) {
                            for (const auto& act_name : external_action_calls) {
                                ActionCallOp call_op;
                                call_op.function_name = act_name;
                                instructions.emplace_back(std::move(call_op));
                            }
                        }
                        ActionSignature sig;
                        sig.name = combined_act.empty() ? ("act_" + src_product + "_" + dst_product) : combined_act;
                        sig.assignments = std::move(assignments);
                        sig.instructions = std::move(instructions);
                        pt.transition_action = std::move(sig);
                    }
                    new_product_transitions.push_back(std::move(pt));
                    return;
                }

                if (matching_per_region[r].empty()) {
                    chosen_transitions[r] = nullptr;
                    build_combinations(r + 1);
                } else {
                    for (const auto* t : matching_per_region[r]) {
                        chosen_transitions[r] = t;
                        build_combinations(r + 1);
                    }
                }
            };
            build_combinations(0);
        }

        // Also synthesize intra-region eventless/anonymous/timed/change transitions (t.event.empty())
        for (std::size_t r = 0; r < regions.size(); ++r) {
            const std::string& current_state = tup[r];
            for (const auto& t : intra_transitions) {
                if (t.event.empty() && t.source == current_state) {
                    std::vector<std::string> next_tup = tup;
                    next_tup[r] = t.target;
                    std::string dst_product = tuple_to_name(next_tup);

                    TransitionEdge pt = t;
                    pt.source = src_product;
                    pt.source_id = compute_deterministic_id(src_product);
                    pt.target = dst_product;
                    pt.target_id = compute_deterministic_id(dst_product);
                    pt.source_ids = {src_product};
                    pt.multi_source_ids = {pt.source_id};
                    pt.target_ids = {dst_product};
                    pt.multi_target_ids = {pt.target_id};
                    pt.id = compute_deterministic_id(pt.source + "->" + pt.target + ":" + pt.get_trigger_name());
                    if (src_product != dst_product) {
                        for (std::size_t idx = 0; idx < regions.size(); ++idx) {
                            if (tup[idx] == next_tup[idx]) {
                                if (const auto* m_node = ir.find_state(tup[idx])) {
                                    for (const auto& act : m_node->exit_actions) {
                                        if (!act.name.empty()) {
                                            pt.skip_exit_actions.push_back(act.name);
                                        }
                                    }
                                    for (const auto& act : m_node->entry_actions) {
                                        if (!act.name.empty()) {
                                            pt.skip_entry_actions.push_back(act.name);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    new_product_transitions.push_back(std::move(pt));
                }
            }
        }
    }

    // 5. Remap external transitions
    // A. Remap incoming transitions originating outside and targeting parent or sub-states (including multi-target from
    // Fork)
    for (auto& t : ir.transitions) {
        if (all_sub_state_names.count(t.source) > 0) {
            continue;
        }

        if (t.target_ids.size() > 1) {
            bool targets_region = false;
            for (const auto& tid : t.target_ids) {
                if (all_sub_state_names.count(tid) > 0 || tid == parent_name) {
                    targets_region = true;
                    break;
                }
            }
            if (targets_region) {
                std::vector<std::string> resolved_tup(regions.size());
                for (std::size_t r = 0; r < regions.size(); ++r) {
                    resolved_tup[r] = regions[r].initial_state;
                    for (const auto& tid : t.target_ids) {
                        for (const auto& st : regions[r].states) {
                            if (st == tid) {
                                resolved_tup[r] = st;
                                break;
                            }
                        }
                    }
                }
                t.target = tuple_to_name(resolved_tup);
                t.target_id = compute_deterministic_id(t.target);
                t.target_ids.clear();
                t.multi_target_ids.clear();
            }
        } else if (t.target == parent_name) {
            t.target = initial_product_state_name;
            t.target_id = compute_deterministic_id(t.target);
            if (!t.target_ids.empty()) {
                t.target_ids = {t.target};
                t.multi_target_ids = {t.target_id};
            }
        } else if (all_sub_state_names.count(t.target) > 0) {
            std::vector<std::string> resolved_tup(regions.size());
            for (std::size_t r = 0; r < regions.size(); ++r) {
                resolved_tup[r] = regions[r].initial_state;
                for (const auto& st : regions[r].states) {
                    if (st == t.target) {
                        resolved_tup[r] = st;
                        break;
                    }
                }
            }
            t.target = tuple_to_name(resolved_tup);
            t.target_id = compute_deterministic_id(t.target);
            if (!t.target_ids.empty()) {
                t.target_ids = {t.target};
                t.multi_target_ids = {t.target_id};
            }
        }
    }

    // B. Remap outgoing transitions exiting parent or sub-states towards the outside (including multi-source from Join)
    for (auto& t : ir.transitions) {
        if (all_sub_state_names.count(t.target) > 0 || t.target == parent_name) {
            continue;
        }

        if (t.source_ids.size() > 1) {
            bool sources_from_region = false;
            for (const auto& sid : t.source_ids) {
                if (all_sub_state_names.count(sid) > 0) {
                    sources_from_region = true;
                    break;
                }
            }
            if (sources_from_region) {
                std::vector<std::vector<std::string>> allowed_per_region(regions.size());
                for (std::size_t r = 0; r < regions.size(); ++r) {
                    for (const auto& sid : t.source_ids) {
                        for (const auto& st : regions[r].states) {
                            if (st == sid) {
                                allowed_per_region[r].push_back(st);
                                break;
                            }
                        }
                    }
                    if (allowed_per_region[r].empty()) {
                        allowed_per_region[r] = regions[r].states;
                    }
                }

                std::vector<std::string> join_source_products;
                std::vector<std::string> cur_join_tup(regions.size());
                std::function<void(std::size_t)> expand_join = [&](std::size_t r) {
                    if (r == regions.size()) {
                        join_source_products.push_back(tuple_to_name(cur_join_tup));
                        return;
                    }
                    for (const auto& st : allowed_per_region[r]) {
                        cur_join_tup[r] = st;
                        expand_join(r + 1);
                    }
                };
                expand_join(0);

                if (!join_source_products.empty()) {
                    t.source = join_source_products[0];
                    t.source_id = compute_deterministic_id(t.source);
                    t.source_ids.clear();
                    t.multi_source_ids.clear();
                    for (std::size_t i = 1; i < join_source_products.size(); ++i) {
                        TransitionEdge clone = t;
                        clone.source = join_source_products[i];
                        clone.source_id = compute_deterministic_id(clone.source);
                        new_product_transitions.push_back(std::move(clone));
                    }
                }
            }
        } else if (all_sub_state_names.count(t.source) > 0) {
            auto it = state_to_all_products.find(t.source);
            if (it != state_to_all_products.end() && !it->second.empty()) {
                t.source = it->second[0];
                t.source_id = compute_deterministic_id(t.source);
                if (!t.source_ids.empty()) {
                    t.source_ids = {t.source};
                    t.multi_source_ids = {t.source_id};
                }
                for (std::size_t i = 1; i < it->second.size(); ++i) {
                    TransitionEdge clone = t;
                    clone.source = it->second[i];
                    clone.source_id = compute_deterministic_id(clone.source);
                    if (!clone.source_ids.empty()) {
                        clone.source_ids = {clone.source};
                        clone.multi_source_ids = {clone.source_id};
                    }
                    new_product_transitions.push_back(std::move(clone));
                }
            }
        }
    }

    // 6. Purge old member states and intra-transitions
    ir.states.erase(std::remove_if(ir.states.begin(), ir.states.end(),
                                   [&](const StateNode& s) {
                                       // Also purge region container states
                                       for (const auto& reg : declared_regions) {
                                           if (s.name == reg.id || s.name == reg.name)
                                               return true;
                                       }
                                       return all_sub_state_names.count(s.name) > 0;
                                   }),
                    ir.states.end());

    ir.transitions.erase(
        std::remove_if(ir.transitions.begin(), ir.transitions.end(),
                       [&](const TransitionEdge& t) { return all_sub_state_names.count(t.source) > 0; }),
        ir.transitions.end());

    // 7. Inject new product states and transitions
    for (auto& ns : new_product_states) {
        ir.add_state(std::move(ns));
    }
    for (auto& nt : new_product_transitions) {
        ir.add_transition(std::move(nt));
    }

    // 8. Reclassify parent as Composite after vector mutations have completed.
    auto* updated_parent = ir.find_state_mut(parent_name);
    if (updated_parent == nullptr) {
        diag.report(
            Diagnostic::error("EORTHO002", "parallel parent state '" + parent_name + "' disappeared during lowering"));
        return false;
    }
    updated_parent->kind = StateKind::Composite;
    updated_parent->is_composite = true;
    updated_parent->initial_sub_state = initial_product_state_name;
    updated_parent->orthogonal_regions.clear();

    diag.report(Diagnostic::info("I_ORTHO_PRODUCT", "Expanded orthogonal parallel state '" + parent_name + "' (" +
                                                        std::to_string(regions.size()) + " regions) into " +
                                                        std::to_string(new_product_states.size()) +
                                                        " sequential product states."));

    return true;
}

}  // namespace fsm::middleend::passes
