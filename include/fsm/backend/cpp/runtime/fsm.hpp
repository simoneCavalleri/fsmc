#pragma once

#include <chrono>
#if !defined(FSMC_FREESTANDING)
#include <functional>
#endif
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

#include "fsm/backend/cpp/runtime/config.hpp"
#include "fsm/backend/cpp/runtime/detail/deferred_manager.hpp"
#include "fsm/backend/cpp/runtime/detail/history_manager.hpp"
#include "fsm/backend/cpp/runtime/detail/invariant_manager.hpp"
#include "fsm/backend/cpp/runtime/detail/transition_executor.hpp"
#include "fsm/backend/cpp/runtime/deterministic_timer.hpp"
#include "fsm/backend/cpp/runtime/flight_recorder.hpp"
#include "fsm/backend/cpp/runtime/serialization.hpp"
#include "fsm/backend/cpp/runtime/static_vector.hpp"
#include "fsm/backend/cpp/runtime/transition_table.hpp"

namespace fsm {

namespace detail {
template <typename T, typename = void>
struct has_is_valid : std::false_type {};

template <typename T>
struct has_is_valid<T, std::void_t<decltype(std::declval<const T&>().is_valid())>> : std::true_type {};

template <typename T>
inline constexpr bool has_is_valid_v = has_is_valid<std::decay_t<T>>::value;
}  // namespace detail

/**
 * @brief Core Compile-Time Finite State Machine Engine (Model-Based Systems Engineering Partitioned Domain
 * Architecture).
 *
 * `fsm::fsm` executes statecharts defined via a compile-time static transition table `Table`.
 * It provides strict separation of memory concerns across 4 orthogonal domain interfaces:
 * - `InPorts`: Read-only inputs representing continuous sensor or bus data (with formal min/max range contracts).
 * - `OutPorts`: Actuator and signal output ports updated during state execution.
 * - `Registers`: Internal discrete datapath state variables with single-cycle delay ($z^{-1}$) semantics.
 * - `Services`: External OS/driver service interfaces (e.g. timers, logging, network sockets).
 *
 * ### Execution Paradigms:
 * 1. **Sampled Periodic Step (`step()`):** Executes sampled/continuous transitions evaluated on cyclic clock ticks
 * (PLC/IEC 61131-3 / SCADE style).
 * 2. **Reactive Event Dispatch (`dispatch(event)`):** Evaluates event-triggered transitions in response to external
 * signals or messages.
 *
 * ### Exception safety
 * This class is NOT thread-safe by itself (see thread_safe_fsm / spsc_fsm for
 * concurrent use). Regarding exceptions thrown by user-supplied hooks during
 * an *external* transition, the exact sequence executed is:
 *
 *   1. on_exit(src_state)         — src_state is still the active state
 *   2. action(...)                — dst_state exists only as a local; if this
 *                                    throws, `current_state_` has NOT been
 *                                    reassigned yet, so the FSM is still
 *                                    reported as being in `src_state`, even
 *                                    though on_exit already ran. Only the
 *                                    "basic" exception guarantee is offered:
 *                                    the FSM remains in a valid-but-possibly-
 *                                    inconsistent state (on_exit ran without
 *                                    a matching on_enter) and must not be
 *                                    used again without inspection/reset by
 *                                    the caller.
 *   3. current_state_ = dst_state — reassignment (noexcept as long as the
 *                                    state types' move-assignment is)
 *   4. on_enter(dst_state)        — if this throws, `current_state_` HAS
 *                                    already been reassigned to the new
 *                                    state, so the FSM reports being in
 *                                    `dst_state` even though entry did not
 *                                    finish. Again: basic guarantee only.
 *
 * If your State types can throw from on_enter/on_exit or your Action can
 * throw, wrap the call to dispatch()/step() in a try/catch and treat any
 * caught exception as "FSM state is now suspect" — do not keep dispatching
 * without explicit recovery logic.
 *
 * @tparam Table The static transition table type (`::fsm::transition_table<Rows...>`).
 * @tparam InPorts Struct defining input ports (defaults to `fsm::no_ports`).
 * @tparam OutPorts Struct defining output ports (defaults to `fsm::no_ports`).
 * @tparam Registers Struct defining internal discrete state variables (defaults to `fsm::no_registers`).
 * @tparam Services Class or struct defining external hardware/OS service hooks (defaults to `fsm::no_services`).
 * @tparam InitialState The initial state type to enter on instantiation (defaults to `Table::initial_state`).
 * @tparam Observer Diagnostic telemetry callback observer (defaults to `fsm::no_observer`).
 * @tparam DeferredCapacity Maximum number of simultaneously deferred events
 *         (configurable parameter; only relevant if at least one state declares `deferred_events`).
 *
 * @note Zero-Heap: Operates 100% without dynamic memory allocations (0 bytes heap) across all features, including
 * History states and Deferred Event queues.
 * @note Zero-VTable: Employs static C++ template metaprogramming for deterministic execution times.
 */
namespace detail {
template <typename Out, typename Fsm, typename In, typename Srv, typename = void>
struct has_drain_internal_events : std::false_type {};

template <typename Out, typename Fsm, typename In, typename Srv>
struct has_drain_internal_events<
    Out, Fsm, In, Srv,
    std::void_t<decltype(fsm_drain_internal_events(std::declval<Fsm&>(), std::declval<const In&>(),
                                                   std::declval<Out&>(), std::declval<Srv&>()))>> : std::true_type {};
}  // namespace detail

template <typename Table, typename InPorts = no_ports, typename OutPorts = no_ports, typename Registers = no_registers,
          typename Services = no_services, typename InitialState = typename Table::initial_state,
          typename Observer = no_observer, std::size_t DeferredCapacity = 16,
          std::size_t TimerCapacity =
              (detail::table_timed_events_count_v<Table> > 0
                   ? (detail::table_timed_events_count_v<Table> > 4 ? detail::table_timed_events_count_v<Table> : 4)
                   : 0)>
class fsm {
  public:
    using table_type = Table;
    using in_ports_type = InPorts;
    using out_ports_type = OutPorts;
    using registers_type = Registers;
    using services_type = Services;
    using initial_state_type = InitialState;
    using observer_type = Observer;
    using all_states = type_list_unique_t<type_list_cat_t<typename Table::states, type_list<InitialState>>>;
    using state_variant = to_variant_t<all_states>;

    static constexpr bool has_history = any_state_has_history<all_states>::value;
    static constexpr bool has_deferred = any_state_has_deferred<all_states>::value;
    static constexpr bool has_observer = !std::is_same_v<observer_type, no_observer>;
    static constexpr bool has_invariants = detail::any_state_has_time_invariant<all_states>::value;

    using history_entry = ::fsm::history_entry;

    // Static compile-time introspection
    static constexpr std::size_t state_count = all_states::size;
    static constexpr std::size_t transition_count = Table::transition_count;
    static constexpr std::size_t event_count = Table::event_count;

    static constexpr std::size_t max_history_capacity =
        detail::history_manager<Table, has_history>::max_history_capacity;
    static constexpr std::size_t max_deferred_capacity = DeferredCapacity;

    template <typename State>
    static constexpr bool has_state = type_list_contains_v<State, all_states>;

    template <typename Event>
    static constexpr bool has_event = Table::template has_event<Event>;

    // ========================================================================
    // Constructors
    // ========================================================================

    template <typename Srv = services_type, typename = std::enable_if_t<std::is_default_constructible_v<Srv>>>
    constexpr fsm() : current_state_(initial_state_type{}), table_(), registers_{}, services_(nullptr) {
        enter_initial_state();
    }

    constexpr explicit fsm(services_type& srv, Table table = Table{})
        : current_state_(initial_state_type{}), table_(std::move(table)), registers_{}, services_(&srv) {
        enter_initial_state();
    }

    template <typename Srv = services_type, typename = std::enable_if_t<std::is_default_constructible_v<Srv>>>
    constexpr explicit fsm(registers_type reg, Table table = Table{})
        : current_state_(initial_state_type{}),
          table_(std::move(table)),
          registers_(std::move(reg)),
          services_(nullptr) {
        enter_initial_state();
    }

    constexpr explicit fsm(registers_type reg, services_type& srv, Table table = Table{})
        : current_state_(initial_state_type{}), table_(std::move(table)), registers_(std::move(reg)), services_(&srv) {
        enter_initial_state();
    }

    template <typename InitState,
              typename = std::enable_if_t<Table::template has_state<std::decay_t<InitState>> &&
                                          !std::is_same_v<std::decay_t<InitState>, registers_type> &&
                                          std::is_default_constructible_v<services_type>>>
    constexpr explicit fsm(InitState&& initial, Table table = Table{})
        : current_state_(std::forward<InitState>(initial)), table_(std::move(table)), registers_{}, services_(nullptr) {
        enter_initial_state();
    }

    template <typename InitState, typename = std::enable_if_t<Table::template has_state<std::decay_t<InitState>>>>
    constexpr explicit fsm(InitState&& initial, services_type& srv, Table table = Table{})
        : current_state_(std::forward<InitState>(initial)), table_(std::move(table)), registers_{}, services_(&srv) {
        enter_initial_state();
    }

    // ========================================================================
    // Dual-Mode Execution APIs (Sampled Control Loop & Event-Driven Reactive)
    // ========================================================================

    step_result step(const in_ports_type& in, out_ports_type& out, services_type& srv) {
        std::visit(
            [this, &in, &out, &srv](auto& st) { call_do_activity_hierarchy(st, in, out, this->registers_, srv); },
            current_state_);
        auto res = dispatch_direct_ports(anonymous_event{}, in, out, srv);
        if constexpr (has_deferred) {
            if (res.is_success()) {
                process_deferred_queue_ports(in, out, srv);
            }
        }
        if (res.is_success()) {
            return step_result{step_status::transitioned, res.trace};
        }
        return step_result{step_status::steady, res.trace};
    }

    template <typename DurationRep>
    step_result step(DurationRep dt, const in_ports_type& in, out_ports_type& out, services_type& srv) {
        std::uint64_t delta_ms = 0;
        if constexpr (std::is_integral_v<DurationRep>) {
            delta_ms = static_cast<std::uint64_t>(dt);
        } else {
            delta_ms = duration_to_ms(dt);
        }
        if constexpr (has_advance_tick_v<observer_type>) {
            observer_.advance_tick(delta_ms);
        }
        invariant_mgr_.advance_time(delta_ms, current_state_);
        std::visit(
            [this, &in, &out, &srv](auto& st) { call_do_activity_hierarchy(st, in, out, this->registers_, srv); },
            current_state_);
        std::optional<dispatch_result> timed_res = std::nullopt;
        timer_mgr_.tick(delta_ms, [this, &in, &out, &srv, &timed_res](std::uint32_t timer_id) {
            auto r = dispatch_timed_timer(timer_id, in, out, srv);
            if (r.has_value() && (r->is_success() || !timed_res.has_value())) {
                timed_res = r;
            }
        });
        invariant_mgr_.check_invariants(current_state_);
        auto res = dispatch_direct_ports(anonymous_event{}, in, out, srv);
        if constexpr (has_deferred) {
            if (res.is_success()) {
                process_deferred_queue_ports(in, out, srv);
            }
        }
        if (res.is_success()) {
            return step_result{step_status::transitioned, res.trace};
        }
        if (timed_res.has_value() && timed_res->is_success()) {
            return step_result{step_status::transitioned, timed_res->trace};
        }
        return step_result{step_status::steady, res.trace};
    }

    step_result step(const in_ports_type& in, out_ports_type& out) { return step(in, out, resolve_services()); }

    template <typename DurationRep>
    step_result step(DurationRep dt, const in_ports_type& in, out_ports_type& out) {
        return step(dt, in, out, resolve_services());
    }

    step_result step() {
        in_ports_type dummy_in{};
        out_ports_type dummy_out{};
        return step(dummy_in, dummy_out);
    }

    template <typename DurationRep>
    step_result step(DurationRep dt) {
        in_ports_type dummy_in{};
        out_ports_type dummy_out{};
        return step(dt, dummy_in, dummy_out);
    }

    template <typename Event>
    dispatch_result dispatch(const Event& event, const in_ports_type& in, out_ports_type& out, services_type& srv) {
        if constexpr (detail::has_is_valid_v<Event>) {
            if (!event.is_valid()) {
                if constexpr (has_observer) {
                    observer_(transition_info{current_state_name(),
                                              {},
                                              get_event_name(event),
                                              dispatch_status::guard_rejected,
                                              transition_kind::external});
                }
                return dispatch_result{dispatch_status::guard_rejected, std::nullopt};
            }
        }
        auto res = dispatch_direct_ports(event, in, out, srv);
        if (res.is_unhandled()) {
            bool was_deferred = false;
            if constexpr (has_deferred) {
                was_deferred = std::visit(
                    [this, &event](const auto& st) -> bool {
                        using StateType = std::decay_t<decltype(st)>;
                        if constexpr (is_deferred_event_v<StateType, Event>) {
                            return this->defer_event(event);
                        }
                        return false;
                    },
                    current_state_);
            }
            if (was_deferred) {
                if constexpr (has_observer) {
                    observer_(transition_info{current_state_name(),
                                              {},
                                              get_event_name(event),
                                              dispatch_status::deferred,
                                              transition_kind::external});
                }
                return dispatch_result{dispatch_status::deferred, res.trace};
            }
            if constexpr (has_observer) {
                observer_(transition_info{current_state_name(),
                                          {},
                                          get_event_name(event),
                                          dispatch_status::unhandled,
                                          transition_kind::external});
            }
            std::visit([this, &event](const auto& st) { this->on_unhandled_event(event, st); }, current_state_);
        } else if (res.is_guard_rejected()) {
            if constexpr (has_observer) {
                observer_(transition_info{current_state_name(), res.trace ? res.trace->target : std::string_view{},
                                          get_event_name(event), dispatch_status::guard_rejected,
                                          res.trace ? res.trace->kind : transition_kind::external});
            }
        } else if (res.is_success()) {
            if constexpr (!std::is_same_v<std::decay_t<Event>, anonymous_event>) {
                for (std::size_t comp_step = 0; comp_step < 64U; ++comp_step) {
                    const std::size_t before_idx = current_state_.index();
                    auto comp_res = dispatch_direct_ports(anonymous_event{}, in, out, srv);
                    if (!comp_res.is_success() || current_state_.index() == before_idx) {
                        break;
                    }
                }
            }
            if constexpr (detail::has_drain_internal_events<out_ports_type, fsm, in_ports_type, services_type>::value) {
                fsm_drain_internal_events(*this, in, out, srv);
            }
            if constexpr (has_deferred) {
                process_deferred_queue_ports(in, out, srv);
            }
        }
        return res;
    }

    template <typename Event>
    dispatch_result dispatch(const Event& event, const in_ports_type& in, out_ports_type& out) {
        return dispatch(event, in, out, resolve_services());
    }

    template <typename Event>
    dispatch_result dispatch(const Event& event) {
        in_ports_type dummy_in{};
        out_ports_type dummy_out{};
        return dispatch(event, dummy_in, dummy_out);
    }

    template <typename Event>
    dispatch_result dispatch_direct_ports(const Event& event, const in_ports_type& in, out_ports_type& out,
                                          services_type& srv) {
        return std::visit(
            [this, &event, &in, &out, &srv](auto& src_state) -> dispatch_result {
                using CurrentSrc = std::decay_t<decltype(src_state)>;
                auto record_fn = [this](std::string_view p, std::string_view s) {
                    this->history_mgr_.record_history(p, s);
                };
                return detail::execute_transition_from_ports<Table, CurrentSrc>(
                    src_state, event, in, out, this->registers_, &srv, *this, this->observer_, record_fn,
                    typename Table::transitions_list{});
            },
            current_state_);
    }

    template <typename Event>
    dispatch_result dispatch_direct(const Event& event) {
        in_ports_type dummy_in{};
        out_ports_type dummy_out{};
        return dispatch_direct_ports(event, dummy_in, dummy_out, resolve_services());
    }

    // Deferred events management
    template <typename Event>
    bool defer_event(const Event& event) {
        return deferred_mgr_.defer_event(event);
    }

    template <bool D = has_deferred>
    void process_deferred_queue() {
        in_ports_type dummy_in{};
        out_ports_type dummy_out{};
        process_deferred_queue_ports(dummy_in, dummy_out, resolve_services());
    }

    template <bool D = has_deferred>
    void process_deferred_queue_ports(const in_ports_type& in, out_ports_type& out, services_type& srv) {
        if constexpr (D) {
            deferred_mgr_.process_deferred_queue(
                [this, &in, &out, &srv](const auto& ev) { return this->dispatch_direct_ports(ev, in, out, srv); });
        }
    }

    template <bool D = has_deferred>
    [[nodiscard]] std::size_t deferred_count() const noexcept {
        return deferred_mgr_.deferred_count();
    }

    template <bool D = has_deferred>
    void clear_deferred_events() noexcept {
        deferred_mgr_.clear_deferred_events();
    }

    // ========================================================================
    // Domain State & Register Accessors
    // ========================================================================

    [[nodiscard]] registers_type& registers() noexcept { return registers_; }
    [[nodiscard]] const registers_type& registers() const noexcept { return registers_; }
    [[nodiscard]] registers_type get_registers() const noexcept { return registers_; }
    void set_registers(registers_type reg) noexcept { registers_ = std::move(reg); }

    void set_services(services_type& srv) noexcept { services_ = &srv; }
    [[nodiscard]] services_type* get_services() noexcept { return services_; }
    [[nodiscard]] const services_type* get_services() const noexcept { return services_; }

    // Observer management
    template <typename Callback>
    void set_observer(Callback observer) {
#if !defined(FSMC_FREESTANDING)
        if constexpr (std::is_same_v<observer_type, dynamic_observer>) {
            observer_.callback = std::move(observer);
        } else
#endif
            if constexpr (!std::is_same_v<observer_type, no_observer>) {
            observer_ = std::move(observer);
        }
    }

    void clear_observer() noexcept {
#if !defined(FSMC_FREESTANDING)
        if constexpr (std::is_same_v<observer_type, dynamic_observer>) {
            observer_.callback = nullptr;
        }
#endif
    }

    [[nodiscard]] const observer_type& observer() const noexcept { return observer_; }
    [[nodiscard]] observer_type& observer() noexcept { return observer_; }

    // History state management
    template <bool H = has_history>
    void record_history(std::string_view parent, std::string_view substate) {
        history_mgr_.record_history(parent, substate);
    }

    template <bool H = has_history>
    [[nodiscard]] std::string_view get_history(std::string_view parent) const noexcept {
        return history_mgr_.get_history(parent);
    }

    template <typename ParentState, bool H = has_history>
    [[nodiscard]] std::string_view get_history() const noexcept {
        return get_history<H>(get_state_name_static<ParentState>());
    }

    void clear_history() noexcept {
        if constexpr (has_history) {
            history_mgr_.clear_history();
        }
    }

    void clear_deferred() noexcept {
        if constexpr (has_deferred) {
            deferred_mgr_.clear_deferred_events();
        }
    }

    void clear_deferred_events() noexcept { clear_deferred(); }

    /**
     * @brief Resets the state machine to its initial state, clearing active history,
     * deferred queues, timers, and invariants, and invoking initial on_enter hooks.
     */
    void reset() {
        if constexpr (has_history) {
            history_mgr_.clear_history();
        }
        if constexpr (has_deferred) {
            deferred_mgr_.clear_deferred_events();
        }
        if constexpr (std::is_default_constructible_v<registers_type>) {
            registers_ = registers_type{};
        }
        current_state_ = initial_state_type{};
        enter_initial_state();
    }

    void reset(registers_type initial_registers) {
        if constexpr (has_history) {
            history_mgr_.clear_history();
        }
        if constexpr (has_deferred) {
            deferred_mgr_.clear_deferred_events();
        }
        registers_ = std::move(initial_registers);
        current_state_ = initial_state_type{};
        enter_initial_state();
    }

    // State Inspection & Mutation
    template <typename State>
    [[nodiscard]] bool is_in_state() const noexcept {
        if constexpr (has_state<State>) {
            return std::holds_alternative<State>(current_state_);
        } else {
            return false;
        }
    }

    template <typename State>
    [[nodiscard]] bool is_in() const noexcept {
        return std::visit(
            [](const auto& current) -> bool {
                using current_t = std::decay_t<decltype(current)>;
                return is_substate_of_v<current_t, State>;
            },
            current_state_);
    }

    [[nodiscard]] bool is_in(std::string_view target_name) const noexcept {
        return std::visit(
            [target_name](const auto& current) -> bool {
                return ::fsm::state_is_or_descendant_of(current, target_name);
            },
            current_state_);
    }

    template <typename State>
    [[nodiscard]] const State* get_state() const noexcept {
        if constexpr (has_state<State>) {
            return std::get_if<State>(&current_state_);
        } else {
            return nullptr;
        }
    }

    template <typename State>
    [[nodiscard]] State* get_state() noexcept {
        if constexpr (has_state<State>) {
            return std::get_if<State>(&current_state_);
        } else {
            return nullptr;
        }
    }

    template <typename Callable>
    auto with_state(Callable&& fn) const {
        return std::visit([&fn](const auto& s) { return fn(s); }, current_state_);
    }

    template <typename Callable>
    auto with_state(Callable&& fn) {
        return std::visit([&fn](auto& s) { return fn(s); }, current_state_);
    }

    [[nodiscard]] const state_variant& get_current_state_variant() const noexcept { return current_state_; }
    [[nodiscard]] state_variant& get_current_state_variant() noexcept { return current_state_; }

    template <typename StateType>
    void set_current_state_variant(StateType&& new_state) {
        current_state_ = std::forward<StateType>(new_state);
        invariant_mgr_.reset();
        refresh_timers_for_current_state();
    }

    template <typename CurrentSrc, typename TransSrc, bool IsLocal, typename StateType>
    void set_current_state_variant_from(StateType&& new_state) {
        using TransDst = std::decay_t<StateType>;
        current_state_ = std::forward<StateType>(new_state);
        invariant_mgr_.template on_transition<CurrentSrc, TransSrc, TransDst, IsLocal>();
        refresh_timers_for_transition<CurrentSrc, TransSrc, TransDst, IsLocal>(
            std::make_index_sequence<std::tuple_size_v<decltype(Table::rows)>>{});
    }

    [[nodiscard]] std::string_view current_state_name() const {
        return std::visit([](const auto& state) -> std::string_view { return ::fsm::get_state_name(state); },
                          current_state_);
    }

    [[nodiscard]] constexpr deterministic_timer_manager<TimerCapacity>& timer_manager() noexcept { return timer_mgr_; }
    [[nodiscard]] constexpr const deterministic_timer_manager<TimerCapacity>& timer_manager() const noexcept {
        return timer_mgr_;
    }

    [[nodiscard]] std::uint64_t state_residence_time() const noexcept { return invariant_mgr_.state_residence_time(); }

    [[nodiscard]] bool has_invariant_violation() const noexcept { return invariant_mgr_.has_invariant_violation(); }

    [[nodiscard]] bool is_invariant_satisfied() const noexcept { return invariant_mgr_.is_invariant_satisfied(); }

    [[nodiscard]] const std::optional<invariant_violation_info>& last_invariant_violation() const noexcept {
        return invariant_mgr_.last_invariant_violation();
    }

    void clear_invariant_violation() noexcept { invariant_mgr_.clear_invariant_violation(); }

#if !defined(FSMC_FREESTANDING)
    void set_invariant_violation_handler(std::function<void(const invariant_violation_info&)> handler) {
        invariant_mgr_.set_invariant_violation_handler(std::move(handler));
    }
#endif

    void set_invariant_violation_handler(void (*handler)(const invariant_violation_info&)) noexcept {
        invariant_mgr_.set_violation_handler(handler);
    }

    void set_invariant_violation_handler(void (*handler)(void*, const invariant_violation_info&), void* ctx) noexcept {
        invariant_mgr_.set_invariant_violation_handler(handler, ctx);
    }

    template <typename Callable,
              std::enable_if_t<std::is_convertible_v<Callable, void (*)(const invariant_violation_info&)> &&
                                   !std::is_same_v<std::decay_t<Callable>, void (*)(const invariant_violation_info&)>,
                               int> = 0>
    void set_invariant_violation_handler(Callable&& handler) noexcept {
        invariant_mgr_.set_violation_handler(
            static_cast<void (*)(const invariant_violation_info&)>(std::forward<Callable>(handler)));
    }

    bool check_invariants() { return invariant_mgr_.check_invariants(current_state_); }

    /**
     * @brief Advances deterministic real-time clocks by delta_ms and invokes on_expired on expired timers.
     * Also automatically advances observer tick timestamp if the observer supports advance_tick.
     * Evaluates state time permanence invariants at the end of the tick.
     * @param delta_ms Elapsed milliseconds in hard real-time cycle.
     * @param on_expired Functor called for each expired timer.
     * @return Number of timers that expired during this tick.
     */
    template <typename Callback>
    std::size_t tick(std::uint64_t delta_ms, Callback on_expired) {
        if constexpr (has_advance_tick_v<observer_type>) {
            observer_.advance_tick(delta_ms);
        }
        invariant_mgr_.advance_time(delta_ms, current_state_);
        std::visit(
            [this](auto& st) {
                in_ports_type dummy_in{};
                out_ports_type dummy_out{};
                call_do_activity_hierarchy(st, dummy_in, dummy_out, this->registers_, this->resolve_services());
            },
            current_state_);
        auto expired = timer_mgr_.tick(delta_ms, [this, &on_expired](std::uint32_t timer_id) {
            dispatch_timed_timer(timer_id);
            on_expired(timer_id);
        });
        invariant_mgr_.check_invariants(current_state_);
        return expired;
    }

    std::size_t tick(std::uint64_t delta_ms) {
        return tick(delta_ms, [](std::uint32_t /*timer_id*/) {});
    }

    template <typename Rep, typename Period, typename Callback>
    std::size_t tick(std::chrono::duration<Rep, Period> dt, Callback on_expired) {
        return tick(duration_to_ms(dt), on_expired);
    }

    template <typename Rep, typename Period>
    std::size_t tick(std::chrono::duration<Rep, Period> dt) {
        return tick(dt, [](std::uint32_t /*timer_id*/) {});
    }

    /**
     * @brief Dynamically updates the interval duration of an active timer.
     */
    bool set_timer_duration(std::uint32_t timer_id, std::uint64_t duration_ms) noexcept {
        return timer_mgr_.set_timer_duration(timer_id, duration_ms);
    }

    // ========================================================================
    // State Snapshot Serialization & Deserialization (Zero-Heap / RTOS-Safe)
    // ========================================================================

    static constexpr std::uint32_t SNAPSHOT_FLAG_HAS_DEFERRED = 1U;
    static constexpr std::uint32_t SNAPSHOT_FLAG_INVARIANT_VIOLATED = 2U;
    static constexpr std::uint32_t SNAPSHOT_FLAG_HAS_ANCESTOR_INV = 4U;

    [[nodiscard]] std::size_t serialized_size() const noexcept {
        std::size_t sz = sizeof(snapshot_header);
        for (std::size_t i = 0; i < history_mgr_.size(); ++i) {
            const auto& h = history_mgr_[i];
            sz += sizeof(std::uint16_t) + h.parent.size();
            sz += sizeof(std::uint16_t) + h.substate.size();
        }
        sz += timer_mgr_.active_count() * sizeof(snapshot_timer_entry);
        if constexpr (!std::is_same_v<registers_type, no_registers> && std::is_trivially_copyable_v<registers_type>) {
            sz += sizeof(registers_type);
        }
        sz += deferred_mgr_.serialized_payload_size();
        sz += invariant_mgr_.serialized_ancestors_size();
        return sz;
    }

    bool serialize(std::uint8_t* dest, std::size_t capacity, std::size_t& bytes_written) const noexcept {
        bytes_written = 0;
        if (dest == nullptr) {
            return false;
        }
        const std::size_t total_needed = serialized_size();
        if (capacity < total_needed) {
            return false;
        }

        snapshot_header header{};
        header.magic = SNAPSHOT_MAGIC;
        header.version = SNAPSHOT_VERSION;
        header.flags = ((deferred_mgr_.deferred_count() > 0U) ? SNAPSHOT_FLAG_HAS_DEFERRED : 0U) |
                       (invariant_mgr_.has_invariant_violation() ? SNAPSHOT_FLAG_INVARIANT_VIOLATED : 0U) |
                       (invariant_mgr_.has_ancestor_entries() ? SNAPSHOT_FLAG_HAS_ANCESTOR_INV : 0U);
        header.state_index = static_cast<std::uint32_t>(current_state_.index());
        header.history_count = static_cast<std::uint32_t>(history_mgr_.size());
        header.timer_count = static_cast<std::uint32_t>(timer_mgr_.active_count());
        header.residence_time_ms = invariant_mgr_.state_residence_time();
        if constexpr (!std::is_same_v<registers_type, no_registers> && std::is_trivially_copyable_v<registers_type>) {
            header.registers_size = static_cast<std::uint32_t>(sizeof(registers_type));
        } else {
            header.registers_size = 0;
        }

        std::uint8_t* payload_start = dest + sizeof(snapshot_header);
        std::uint8_t* curr = payload_start;

        for (std::size_t i = 0; i < history_mgr_.size(); ++i) {
            const auto& h = history_mgr_[i];
            auto plen = static_cast<std::uint16_t>(h.parent.size());
            std::memcpy(curr, &plen, sizeof(plen));
            curr += sizeof(plen);
            if (plen > 0) {
                std::memcpy(curr, h.parent.data(), plen);
                curr += plen;
            }
            auto slen = static_cast<std::uint16_t>(h.substate.size());
            std::memcpy(curr, &slen, sizeof(slen));
            curr += sizeof(slen);
            if (slen > 0) {
                std::memcpy(curr, h.substate.data(), slen);
                curr += slen;
            }
        }

        for (const auto& entry : timer_mgr_.entries()) {
            if (entry.active) {
                snapshot_timer_entry te{};
                te.timer_id = entry.timer_id;
                te.interval_ms = entry.interval_ms;
                te.elapsed_ms = entry.elapsed_ms;
                te.periodic = entry.periodic ? 1 : 0;
                std::memcpy(curr, &te, sizeof(te));
                curr += sizeof(te);
            }
        }

        if constexpr (!std::is_same_v<registers_type, no_registers> && std::is_trivially_copyable_v<registers_type>) {
            std::memcpy(curr, &registers_, sizeof(registers_type));
            curr += sizeof(registers_type);
        }

        if (deferred_mgr_.deferred_count() > 0U) {
            curr += deferred_mgr_.serialize_payload(curr);
        }

        if (invariant_mgr_.has_ancestor_entries()) {
            curr += invariant_mgr_.serialize_ancestors(curr);
        }

        auto payload_len = static_cast<std::size_t>(curr - payload_start);
        header.payload_checksum = compute_checksum(payload_start, payload_len);

        std::memcpy(dest, &header, sizeof(snapshot_header));
        bytes_written = total_needed;
        return true;
    }

    bool deserialize(const std::uint8_t* src, std::size_t size, std::size_t& bytes_read) noexcept {
        bytes_read = 0;
        if (src == nullptr || size < sizeof(snapshot_header)) {
            return false;
        }

        snapshot_header header{};
        std::memcpy(&header, src, sizeof(snapshot_header));

        if (header.magic != SNAPSHOT_MAGIC || header.version != SNAPSHOT_VERSION) {
            return false;
        }
        if (header.state_index >= std::variant_size_v<state_variant>) {
            return false;
        }
        if (header.history_count > max_history_capacity) {
            return false;
        }
        if (header.timer_count > TimerCapacity) {
            return false;
        }

        constexpr std::uint32_t expected_reg_sz =
            (!std::is_same_v<registers_type, no_registers> && std::is_trivially_copyable_v<registers_type>)
                ? static_cast<std::uint32_t>(sizeof(registers_type))
                : 0;
        if (header.registers_size != expected_reg_sz) {
            return false;
        }

        const std::uint8_t* payload_start = src + sizeof(snapshot_header);
        const std::uint8_t* curr = payload_start;
        const std::uint8_t* end = src + size;

        std::size_t hist_count = header.history_count;
        for (std::size_t i = 0; i < hist_count; ++i) {
            if (static_cast<std::size_t>(end - curr) < sizeof(std::uint16_t)) {
                return false;
            }
            std::uint16_t plen = 0;
            std::memcpy(&plen, curr, sizeof(plen));
            curr += sizeof(plen);
            if (static_cast<std::size_t>(end - curr) < plen) {
                return false;
            }
            std::string_view parent_sv(static_cast<const char*>(static_cast<const void*>(curr)), plen);
            if (!resolve_static_state_name(parent_sv).has_value()) {
                return false;
            }
            curr += plen;

            if (static_cast<std::size_t>(end - curr) < sizeof(std::uint16_t)) {
                return false;
            }
            std::uint16_t slen = 0;
            std::memcpy(&slen, curr, sizeof(slen));
            curr += sizeof(slen);
            if (static_cast<std::size_t>(end - curr) < slen) {
                return false;
            }
            std::string_view substate_sv(static_cast<const char*>(static_cast<const void*>(curr)), slen);
            if (!resolve_static_state_name(substate_sv).has_value()) {
                return false;
            }
            curr += slen;
        }

        if (header.timer_count > static_cast<std::size_t>(end - curr) / sizeof(snapshot_timer_entry)) {
            return false;
        }
        std::size_t timer_bytes = static_cast<std::size_t>(header.timer_count) * sizeof(snapshot_timer_entry);
        curr += timer_bytes;

        if (static_cast<std::size_t>(end - curr) < header.registers_size) {
            return false;
        }
        curr += header.registers_size;

        const bool has_deferred_payload = ((header.flags & SNAPSHOT_FLAG_HAS_DEFERRED) != 0U);
        if (has_deferred_payload) {
            if (!deferred_mgr_.validate_payload(curr, end)) {
                return false;
            }
        }

        const bool has_ancestor_inv_payload = ((header.flags & SNAPSHOT_FLAG_HAS_ANCESTOR_INV) != 0U);
        if (has_ancestor_inv_payload) {
            if (!invariant_mgr_.validate_ancestors(curr, end,
                                                   [](std::string_view sv) { return resolve_static_state_name(sv); })) {
                return false;
            }
        }

        auto payload_len = static_cast<std::size_t>(curr - payload_start);
        if (compute_checksum(payload_start, payload_len) != header.payload_checksum) {
            return false;
        }

        if (!detail::set_variant_index(current_state_, header.state_index)) {
            return false;
        }

        history_mgr_.clear_history();
        curr = payload_start;
        for (std::size_t i = 0; i < hist_count; ++i) {
            std::uint16_t plen = 0;
            std::memcpy(&plen, curr, sizeof(plen));
            curr += sizeof(plen);
            std::string_view parent_sv(static_cast<const char*>(static_cast<const void*>(curr)), plen);
            curr += plen;

            std::uint16_t slen = 0;
            std::memcpy(&slen, curr, sizeof(slen));
            curr += sizeof(slen);
            std::string_view substate_sv(static_cast<const char*>(static_cast<const void*>(curr)), slen);
            curr += slen;

            auto static_parent = resolve_static_state_name(parent_sv);
            auto static_substate = resolve_static_state_name(substate_sv);
            if (static_parent.has_value() && static_substate.has_value()) {
                history_mgr_.record_history(*static_parent, *static_substate);
            }
        }

        timer_mgr_.reset();
        for (std::size_t i = 0; i < header.timer_count; ++i) {
            snapshot_timer_entry te{};
            std::memcpy(&te, curr, sizeof(te));
            curr += sizeof(te);
            timer_mgr_.restore_timer(te.timer_id, te.interval_ms, te.elapsed_ms, te.periodic != 0);
        }

        invariant_mgr_.reset();
        invariant_mgr_.set_residence_time(header.residence_time_ms);

        if (header.registers_size > 0) {
            std::memcpy(&registers_, curr, header.registers_size);
            curr += header.registers_size;
        }

        deferred_mgr_.clear_deferred_events();
        if (has_deferred_payload) {
            if (!deferred_mgr_.deserialize_payload(curr, end)) {
                return false;
            }
        }

        if (has_ancestor_inv_payload) {
            invariant_mgr_.deserialize_ancestors(curr,
                                                 [](std::string_view sv) { return resolve_static_state_name(sv); });
        }

        if ((header.flags & SNAPSHOT_FLAG_INVARIANT_VIOLATED) != 0U) {
            invariant_mgr_.restore_violation(current_state_);
        } else {
            invariant_mgr_.clear_invariant_violation();
        }

        bytes_read = static_cast<std::size_t>(curr - src);
        return true;
    }

#if !defined(FSMC_CPP17_RUNTIME) && (__cplusplus >= 202002L || (defined(__cpp_lib_span) && __cpp_lib_span >= 202002L))
    bool serialize(std::span<std::uint8_t> buffer, std::size_t& bytes_written) const noexcept {
        return serialize(buffer.data(), buffer.size(), bytes_written);
    }
    bool serialize(std::span<std::uint8_t> buffer) const noexcept {
        std::size_t written = 0;
        return serialize(buffer.data(), buffer.size(), written);
    }
    bool deserialize(std::span<const std::uint8_t> buffer, std::size_t& bytes_read) noexcept {
        return deserialize(buffer.data(), buffer.size(), bytes_read);
    }
    bool deserialize(std::span<const std::uint8_t> buffer) noexcept {
        std::size_t read = 0;
        return deserialize(buffer.data(), buffer.size(), read);
    }
#endif
    template <typename Event, typename State>
    void on_unhandled_event(const Event& /*event*/, const State& /*src*/) {
        // Default: no-op
    }

    [[nodiscard]] services_type& resolve_services() const {
        if (services_ != nullptr) {
            return *services_;
        }
        if constexpr (std::is_default_constructible_v<services_type>) {
            return default_services_;
        } else {
            std::terminate();
        }
    }

  private:
    template <typename State>
    static constexpr void call_do_activity_hierarchy(State& st, const in_ports_type& in, out_ports_type& out,
                                                     registers_type& reg, services_type& srv) {
        if constexpr (detail::has_parent_type<State>::value) {
            typename State::parent_type parent_st{};
            call_do_activity_hierarchy(parent_st, in, out, reg, srv);
        }
        call_do_activity(st, in, out, reg, srv);
    }
    template <typename Rep, typename Period>
    static constexpr std::uint64_t duration_to_ms(std::chrono::duration<Rep, Period> dt) noexcept {
        using Duration = std::chrono::duration<Rep, Period>;
        if (dt <= Duration::zero()) {
            return 0;
        }
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(dt).count();
        return static_cast<std::uint64_t>(ms > 0 ? ms : 1);
    }

    template <typename State>
    static constexpr std::optional<std::string_view> match_state_or_ancestor_name(std::string_view sv) noexcept {
        constexpr std::string_view sname = get_state_name_static<State>();
        if (sv == sname) {
            return sname;
        }
        if constexpr (detail::has_parent_name<State>::value) {
            if constexpr (!State::parent.empty()) {
                if (sv == State::parent) {
                    return State::parent;
                }
            }
        }
        if constexpr (detail::has_parent_type<State>::value) {
            return match_state_or_ancestor_name<typename State::parent_type>(sv);
        }
        return std::nullopt;
    }

    template <typename... States>
    static constexpr std::optional<std::string_view> resolve_static_state_name_from_list(
        std::string_view sv, type_list<States...>) noexcept {
        std::optional<std::string_view> result = std::nullopt;
        ((result.has_value() ? false : (result = match_state_or_ancestor_name<States>(sv)).has_value()) || ...);
        return result;
    }

    static constexpr std::optional<std::string_view> resolve_static_state_name(std::string_view sv) noexcept {
        return resolve_static_state_name_from_list(sv, all_states{});
    }

    template <typename S, typename = void>
    struct is_choice_pseudostate_state : std::false_type {};

    template <typename S>
    struct is_choice_pseudostate_state<S, std::void_t<decltype(S::is_choice_pseudostate)>>
        : std::bool_constant<S::is_choice_pseudostate> {};

    void enter_initial_state() {
        in_ports_type dummy_in{};
        out_ports_type dummy_out{};
        std::visit(
            [this, &dummy_in, &dummy_out](auto& state) {
                detail::call_initial_hierarchical_on_enter(state, dummy_in, dummy_out, registers_, resolve_services());
            },
            current_state_);
        invariant_mgr_.reset();
        refresh_timers_for_current_state();
        if constexpr (is_choice_pseudostate_state<initial_state_type>::value) {
            for (std::size_t hops = 0; hops < 8U; ++hops) {
                const bool still_choice = std::visit(
                    [](const auto& st) -> bool {
                        return is_choice_pseudostate_state<std::decay_t<decltype(st)>>::value;
                    },
                    current_state_);
                if (!still_choice) {
                    break;
                }
                auto res = dispatch_direct_ports(anonymous_event{}, dummy_in, dummy_out, resolve_services());
                if (!res.is_success()) {
                    break;
                }
            }
        }
    }

    template <typename State, std::size_t Index>
    void arm_timer_for_row() {
        using row_type = std::tuple_element_t<Index, decltype(Table::rows)>;
        using event_type = typename row_type::event;
        if constexpr (is_timed_event_v<event_type> && static_timed_event_traits<event_type>::supported &&
                      (std::is_same_v<State, typename row_type::source> ||
                       is_substate_of_v<State, typename row_type::source>)) {
            timer_mgr_.start_timer(static_cast<std::uint32_t>(Index + 1),
                                   static_timed_event_traits<event_type>::duration_ms,
                                   static_timed_event_traits<event_type>::periodic);
        }
    }

    template <typename State, std::size_t... Indices>
    void arm_timers_for_state(std::index_sequence<Indices...>) {
        (arm_timer_for_row<State, Indices>(), ...);
    }

    void refresh_timers_for_current_state() {
        timer_mgr_.reset();
        std::visit(
            [this](const auto& state) {
                using state_type = std::decay_t<decltype(state)>;
                this->arm_timers_for_state<state_type>(
                    std::make_index_sequence<std::tuple_size_v<decltype(Table::rows)>>{});
            },
            current_state_);
    }

    template <typename S, typename = void>
    struct is_orthogonal_product_state : std::false_type {};

    template <typename S>
    struct is_orthogonal_product_state<S, std::void_t<decltype(S::is_orthogonal_product)>>
        : std::bool_constant<S::is_orthogonal_product> {};

    template <typename A, typename B>
    static constexpr bool same_orthogonal_parent() noexcept {
        if constexpr (is_orthogonal_product_state<A>::value && is_orthogonal_product_state<B>::value &&
                      detail::has_parent_type<A>::value && detail::has_parent_type<B>::value) {
            return std::is_same_v<typename A::parent_type, typename B::parent_type>;
        } else {
            return false;
        }
    }

    struct saved_ortho_timer {
        std::uint64_t interval_ms{0};
        std::uint64_t elapsed_ms{0};
        bool periodic{false};
        bool used{false};
    };

    template <typename CurrentSrc, typename TransSrc, typename TransDst, bool IsLocal, std::size_t Index>
    void update_timer_for_transition_row(saved_ortho_timer* saved, std::size_t saved_count) {
        using row_type = std::tuple_element_t<Index, decltype(Table::rows)>;
        using event_type = typename row_type::event;
        using row_src = typename row_type::source;
        if constexpr (is_timed_event_v<event_type> && static_timed_event_traits<event_type>::supported) {
            constexpr std::uint32_t tid = static_cast<std::uint32_t>(Index + 1);
            constexpr std::uint64_t dur_ms = static_timed_event_traits<event_type>::duration_ms;
            constexpr bool is_per = static_timed_event_traits<event_type>::periodic;
            constexpr bool active_in_dst = std::is_same_v<TransDst, row_src> || is_substate_of_v<TransDst, row_src>;
            constexpr bool preserved_ancestor =
                active_in_dst && detail::is_lca_or_above_v<row_src, TransSrc, TransDst, IsLocal>;
            if constexpr (!active_in_dst) {
                timer_mgr_.cancel_timer(tid);
            } else if constexpr (!preserved_ancestor) {
                std::uint64_t carry_elapsed = 0;
                if (saved != nullptr && saved_count > 0U && std::is_same_v<TransDst, row_src>) {
                    for (std::size_t i = 0; i < saved_count; ++i) {
                        if (!saved[i].used && saved[i].interval_ms == dur_ms && saved[i].periodic == is_per) {
                            carry_elapsed = saved[i].elapsed_ms;
                            saved[i].used = true;
                            break;
                        }
                    }
                }
                if (carry_elapsed > 0U) {
                    timer_mgr_.restore_timer(tid, dur_ms, carry_elapsed, is_per);
                } else {
                    timer_mgr_.start_timer(tid, dur_ms, is_per);
                }
            } else {
                if (!timer_mgr_.is_active(tid)) {
                    timer_mgr_.start_timer(tid, dur_ms, is_per);
                }
            }
        }
    }

    template <typename CurrentSrc, typename TransSrc, typename TransDst, bool IsLocal, std::size_t... Indices>
    void refresh_timers_for_transition(std::index_sequence<Indices...>) {
        if constexpr (TimerCapacity > 0 && same_orthogonal_parent<CurrentSrc, TransDst>()) {
            std::array<saved_ortho_timer, TimerCapacity> saved{};
            std::size_t saved_count = 0;
            for (const auto& entry : timer_mgr_.entries()) {
                if (entry.active && entry.elapsed_ms > 0U && entry.elapsed_ms < entry.interval_ms &&
                    saved_count < TimerCapacity) {
                    saved[saved_count++] =
                        saved_ortho_timer{entry.interval_ms, entry.elapsed_ms, entry.periodic, false};
                }
            }
            (update_timer_for_transition_row<CurrentSrc, TransSrc, TransDst, IsLocal, Indices>(saved.data(),
                                                                                               saved_count),
             ...);
        } else {
            (update_timer_for_transition_row<CurrentSrc, TransSrc, TransDst, IsLocal, Indices>(nullptr, 0U), ...);
        }
    }

    template <std::size_t Index>
    void dispatch_timed_timer_at_index(std::uint32_t timer_id, const in_ports_type& in, out_ports_type& out,
                                       services_type& srv, std::optional<dispatch_result>& last_timed_res) {
        using row_type = std::tuple_element_t<Index, decltype(Table::rows)>;
        using event_type = typename row_type::event;
        if constexpr (is_timed_event_v<event_type> && static_timed_event_traits<event_type>::supported) {
            if (timer_id == static_cast<std::uint32_t>(Index + 1)) {
                auto r = dispatch(event_type{}, in, out, srv);
                if (r.is_success() || !last_timed_res.has_value()) {
                    last_timed_res = r;
                }
            }
        }
    }

    template <std::size_t... Indices>
    std::optional<dispatch_result> dispatch_timed_timer_impl(std::uint32_t timer_id, const in_ports_type& in,
                                                             out_ports_type& out, services_type& srv,
                                                             std::index_sequence<Indices...>) {
        (void)timer_id;
        (void)in;
        (void)out;
        (void)srv;
        std::optional<dispatch_result> last_timed_res = std::nullopt;
        (dispatch_timed_timer_at_index<Indices>(timer_id, in, out, srv, last_timed_res), ...);
        return last_timed_res;
    }

    std::optional<dispatch_result> dispatch_timed_timer(std::uint32_t timer_id, const in_ports_type& in,
                                                        out_ports_type& out, services_type& srv) {
        return dispatch_timed_timer_impl(timer_id, in, out, srv,
                                         std::make_index_sequence<std::tuple_size_v<decltype(Table::rows)>>{});
    }

    void dispatch_timed_timer(std::uint32_t timer_id) {
        in_ports_type dummy_in{};
        out_ports_type dummy_out{};
        (void)dispatch_timed_timer(timer_id, dummy_in, dummy_out, resolve_services());
    }

    state_variant current_state_;
    FSMC_NO_UNIQUE_ADDRESS Table table_{};
    FSMC_NO_UNIQUE_ADDRESS registers_type registers_{};
    services_type* services_{nullptr};
    FSMC_NO_UNIQUE_ADDRESS mutable std::conditional_t<std::is_default_constructible_v<services_type>, services_type,
                                                      empty_storage>
        default_services_{};
    FSMC_NO_UNIQUE_ADDRESS observer_type observer_{};
    FSMC_NO_UNIQUE_ADDRESS detail::history_manager<Table, has_history> history_mgr_{};
    FSMC_NO_UNIQUE_ADDRESS detail::deferred_manager<Table, DeferredCapacity, has_deferred> deferred_mgr_{};
    FSMC_NO_UNIQUE_ADDRESS deterministic_timer_manager<TimerCapacity> timer_mgr_{};
    FSMC_NO_UNIQUE_ADDRESS detail::invariant_manager<Table, has_invariants> invariant_mgr_{};
};

#if !defined(FSMC_FREESTANDING)
template <typename Table, typename InPorts = no_ports, typename OutPorts = no_ports, typename Registers = no_registers,
          typename Services = no_services, typename InitialState = typename Table::initial_state,
          std::size_t DeferredCapacity = 16,
          std::size_t TimerCapacity =
              (detail::table_timed_events_count_v<Table> > 0
                   ? (detail::table_timed_events_count_v<Table> > 4 ? detail::table_timed_events_count_v<Table> : 4)
                   : 0)>
using dynamic_fsm =
    fsm<Table, InPorts, OutPorts, Registers, Services, InitialState, dynamic_observer, DeferredCapacity, TimerCapacity>;
#endif

template <typename Table, std::size_t MaxTimers = 8>
using timed_fsm = fsm<Table, no_ports, no_ports, no_registers, no_services, typename Table::initial_state, no_observer,
                      16, MaxTimers>;

}  // namespace fsm

#include "fsm/backend/cpp/runtime/detail/fsm_policy_adapter.hpp"
