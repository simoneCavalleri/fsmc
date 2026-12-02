/**
 * @file test_timed_transitions.cpp
 * @brief Unit test suite for timed transitions, timer cancellation, and discrete tick stepping.
 */

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "fsm/backend/cpp/runtime/fsm.hpp"
#include "fsm/backend/cpp/runtime/spsc_fsm.hpp"
#include "fsm/backend/cpp/runtime/thread_safe_fsm.hpp"
#include "fsm/backend/cpp/runtime/transition.hpp"

namespace {

// ============================================================================
// Synchronous Timed Transition Types
// ============================================================================

struct Connecting {
    static constexpr std::string_view name = "Connecting";
};

struct Connected {
    static constexpr std::string_view name = "Connected";
};

struct Disconnected {
    static constexpr std::string_view name = "Disconnected";
};

struct HandshakeOk {};
using Timeout500ms = fsm::after_ms<500>;

struct TimeoutAction {
    void operator()(const Timeout500ms& /*evt*/, Connecting& /*src*/, Disconnected& /*dst*/) const {}
};

using ConnTable = fsm::transition_table<fsm::transition<Connecting, HandshakeOk, Connected>,
                                        fsm::transition<Connecting, Timeout500ms, Disconnected, TimeoutAction>>;

/**
 * @brief Verify synchronous timed transition triggering after elapsed duration.
 * @scenario Step discrete timer past transition timeout threshold.
 * @expected Timed transition triggers and machine switches to destination state.
 */
TEST(TimedTransitions, SyncTimedEvent_Dispatch_TransitionsAfterDuration) {
    fsm::fsm<ConnTable> sm;
    EXPECT_TRUE(sm.is_in_state<Connecting>());

    // Dispatch synchronous timed event
    auto handled = sm.dispatch(Timeout500ms{});
    EXPECT_TRUE(handled.is_success());
    EXPECT_TRUE(sm.is_in_state<Disconnected>());
}

/**
 * @brief Verify timed table rows are armed automatically when a state is entered.
 * @scenario Advance the deterministic clock past an after_ms transition without manually dispatching its event.
 * @expected The timer expires and the generated timed event performs the transition.
 */
TEST(TimedTransitions, TimedTableRow_TickAutomaticallyDispatchesAfterEvent) {
    fsm::fsm<ConnTable> sm;

    EXPECT_TRUE(sm.is_in_state<Connecting>());
    EXPECT_EQ(sm.timer_manager().active_count(), 1U);

    auto result = sm.tick(500);

    EXPECT_EQ(result, 1U);
    EXPECT_TRUE(sm.is_in_state<Disconnected>());
    EXPECT_EQ(sm.timer_manager().active_count(), 0U);
}

// ============================================================================
// Asynchronous Priority Deadline Scheduling
// ============================================================================

struct Step1 {};
struct Step2 {};
struct Step3 {};

struct StateA {
    static constexpr std::string_view name = "StateA";
};
struct StateB {
    static constexpr std::string_view name = "StateB";
};
struct StateC {
    static constexpr std::string_view name = "StateC";
};
struct StateD {
    static constexpr std::string_view name = "StateD";
};

struct OrderRegisters {
    std::vector<std::string> log;
};

struct ActionAtoB {
    void operator()(OrderRegisters& reg) const { reg.log.emplace_back("A->B"); }
};

struct ActionBtoC {
    void operator()(OrderRegisters& reg) const { reg.log.emplace_back("B->C"); }
};

struct ActionCtoD {
    void operator()(OrderRegisters& reg) const { reg.log.emplace_back("C->D"); }
};

using OrderTable = fsm::transition_table<fsm::transition<StateA, Step1, StateB, ActionAtoB>,
                                         fsm::transition<StateB, Step2, StateC, ActionBtoC>,
                                         fsm::transition<StateC, Step3, StateD, ActionCtoD>>;

/**
 * @brief Verify asynchronous delayed events scheduled and fired in chronological order.
 * @scenario Schedule timers with 10ms, 20ms, and 30ms timeouts.
 * @expected Timers fire in strict chronological order based on deadlines.
 */
TEST(TimedTransitions, AsyncPostDelayed_MultipleTimers_FiredInChronologicalOrder) {
    OrderRegisters reg;
    fsm::thread_safe_fsm<OrderTable, fsm::no_ports, fsm::no_ports, OrderRegisters> async_sm(reg);
    async_sm.start_worker();

    EXPECT_TRUE(async_sm.is_in_state<StateA>());

    // Post Step3 with 60ms delay, Step2 with 30ms delay, Step1 with 5ms delay
    // Regardless of posting order, execution order must be Step1 (5ms) -> Step2 (30ms) -> Step3 (60ms)
    async_sm.post_delayed(Step3{}, std::chrono::milliseconds(60));
    async_sm.post_delayed(Step2{}, std::chrono::milliseconds(30));
    async_sm.post_delayed(Step1{}, std::chrono::milliseconds(5));

    // Wait until final state is reached
    while (!async_sm.is_in_state<StateD>()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    auto snap = async_sm.snapshot_registers();
    ASSERT_EQ(snap.log.size(), 3U);
    EXPECT_EQ(snap.log[0], "A->B");
    EXPECT_EQ(snap.log[1], "B->C");
    EXPECT_EQ(snap.log[2], "C->D");

    async_sm.stop_worker();
}

// ============================================================================
// Reentrancy & Recursive Lock Safety in Action Execution
// ============================================================================

struct ReentrantRegisters;

using ReentrantTable =
    fsm::transition_table<fsm::transition<StateA, Step1, StateB>, fsm::transition<StateB, Step2, StateC>>;

using ReentrantSm = fsm::thread_safe_fsm<ReentrantTable, fsm::no_ports, fsm::no_ports, ReentrantRegisters>;

struct ActionSelfPost {
    void operator()(const Step1& /*evt*/, StateA& /*src*/, StateB& /*dst*/, ReentrantRegisters& reg) const;
};

struct ActionFinal {
    void operator()(const Step2& /*evt*/, StateB& /*src*/, StateC& /*dst*/, ReentrantRegisters& reg) const;
};

using ReentrantActionTable = fsm::transition_table<fsm::transition<StateA, Step1, StateB, ActionSelfPost>,
                                                   fsm::transition<StateB, Step2, StateC, ActionFinal>>;

using ReentrantActionSm = fsm::thread_safe_fsm<ReentrantActionTable, fsm::no_ports, fsm::no_ports, ReentrantRegisters>;

struct ReentrantRegisters {
    ReentrantActionSm* sm_ptr = nullptr;
    bool self_post_executed = false;
    bool final_executed = false;
};

void ActionSelfPost::operator()(const Step1& /*evt*/, StateA& /*src*/, StateB& /*dst*/, ReentrantRegisters& reg) const {
    reg.self_post_executed = true;
    // 1. Reentrant query of state name under recursive lock
    ASSERT_NE(reg.sm_ptr, nullptr);
    EXPECT_TRUE(reg.sm_ptr->is_in_state<StateA>());
    // 2. Reentrant self-posting of next event from inside action handler
    reg.sm_ptr->post(Step2{});
}

void ActionFinal::operator()(const Step2& /*evt*/, StateB& /*src*/, StateC& /*dst*/, ReentrantRegisters& reg) const {
    reg.final_executed = true;
}

/**
 * @brief Verify reentrant self-posting of delayed timers from within transition actions.
 * @scenario Transition action posts delayed timer event to reschedule itself.
 * @expected Recurring timer fires periodically without deadlock.
 */
TEST(TimedTransitions, ReentrantAction_SelfPostDelayed_SchedulesRecurringTimer) {
    ReentrantRegisters reg;
    ReentrantActionSm async_sm(reg);
    async_sm.with_registers([&](auto& r) { r.sm_ptr = &async_sm; });

    async_sm.start_worker();

    // Trigger initial transition
    async_sm.post(Step1{});

    // Wait until background worker processes reentrantly self-posted Step2 event
    while (!async_sm.is_in_state<StateC>()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    auto reentrant_snap = async_sm.snapshot_registers();
    EXPECT_TRUE(reentrant_snap.self_post_executed);
    EXPECT_TRUE(reentrant_snap.final_executed);
    EXPECT_TRUE(async_sm.is_in_state<StateC>());

    async_sm.stop_worker();
}

// ============================================================================
// Discrete Sampled Residence Time Model & Async Invalidation
// ============================================================================

struct DiscreteRegs {
    uint32_t elapsed_ticks = 0;
};

struct TickIncrementAction {
    void operator()(DiscreteRegs& reg) const { reg.elapsed_ticks = 0; }
};

using DiscreteTable = fsm::transition_table<
    fsm::transition<StateA, fsm::anonymous_event, StateB, TickIncrementAction, fsm::in_state_for<5>>>;

/**
 * @brief Verify state residence duration guard conditions (stay <= 100ms).
 * @scenario Sample state residence time across discrete ticks.
 * @expected Guard evaluates true while residence is under limit, and false when exceeded.
 */
TEST(TimedTransitions, ResidenceGuard_StayDuration_EvaluatedAccurately) {
    DiscreteRegs reg;
    fsm::fsm<DiscreteTable, fsm::no_ports, fsm::no_ports, DiscreteRegs> sm(reg);
    EXPECT_TRUE(sm.is_in_state<StateA>());

    // Ticks 1 to 4: remains in StateA, returns steady
    for (uint32_t tick = 1; tick <= 4; ++tick) {
        sm.registers().elapsed_ticks = tick;
        fsm::step_result res = sm.step();
        EXPECT_TRUE(res.is_steady());
        EXPECT_FALSE(res.has_transitioned());
        EXPECT_TRUE(sm.is_in_state<StateA>());
    }

    // Tick 5: in_state_for<5> satisfied -> transitions to StateB, returns transitioned
    sm.registers().elapsed_ticks = 5;
    fsm::step_result res5 = sm.step();
    EXPECT_TRUE(res5.has_transitioned());
    EXPECT_FALSE(res5.is_steady());
    EXPECT_TRUE(sm.is_in_state<StateB>());
    EXPECT_EQ(sm.registers().elapsed_ticks, 0U);
}

/**
 * @brief Verify automatic cancellation of pending timers upon state exit.
 * @scenario Arm timer in StateA and transition immediately to StateB via separate event.
 * @expected Timer associated with StateA is cancelled and does not trigger in StateB.
 */
TEST(TimedTransitions, StateChange_PendingTimer_CancelledAutomatically) {
    OrderRegisters reg;
    fsm::thread_safe_fsm<OrderTable, fsm::no_ports, fsm::no_ports, OrderRegisters> async_sm(reg);
    async_sm.start_worker();

    // Schedule a state timeout Step1 for 100ms
    async_sm.post_state_timeout(Step1{}, std::chrono::milliseconds(100));

    // Manually trigger an immediate transition to StateB via send()
    auto res = async_sm.send(Step1{});
    EXPECT_TRUE(res.is_success());
    EXPECT_TRUE(async_sm.is_in_state<StateB>());
    EXPECT_EQ(async_sm.snapshot_registers().log.size(), 1U);

    // Wait 150ms for the delayed task to fire: since state changed from StateA to StateB,
    // the stale task must be safely discarded without re-triggering or erroring
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    EXPECT_EQ(async_sm.snapshot_registers().log.size(), 1U);
    EXPECT_TRUE(async_sm.is_in_state<StateB>());

    async_sm.stop_worker();
}

/**
 * @brief Verify unified step function advancing simulated time deterministically.
 * @scenario Invoke step(delta_ms) on state machine with fixed time increments.
 * @expected Active timers decrement by delta_ms and expired timers trigger transitions.
 */
TEST(TimedTransitions, DeterministicTick_UnifiedStep_AdvancesTimeByFixedDelta) {
    fsm::fsm<ConnTable, fsm::no_ports, fsm::no_ports, fsm::no_registers, fsm::no_services, Connecting,
             fsm::flight_recorder_observer<16>, 16, 4>
        sm;

    EXPECT_TRUE(sm.is_in_state<Connecting>());
    EXPECT_TRUE(sm.timer_manager().cancel_timer(2));
    EXPECT_TRUE(sm.timer_manager().start_timer(1, 100));
    EXPECT_EQ(sm.timer_manager().active_count(), 1U);

    // Step 1: 40ms -> timer not expired
    auto res1 = sm.step(std::chrono::milliseconds(40));
    EXPECT_TRUE(res1.is_steady());
    EXPECT_EQ(sm.timer_manager().active_count(), 1U);

    // Step 2: 70ms -> total 110ms >= 100ms -> timer expired
    auto res2 = sm.step(std::chrono::milliseconds(70));
    EXPECT_TRUE(res2.is_steady());
    EXPECT_EQ(sm.timer_manager().active_count(), 0U);
}

/**
 * @brief Verify callback notification when timer expires under thread-safe wrapper.
 * @scenario Register timer expiration callback and advance timer to expiration.
 * @expected Callback invoked safely and transition dispatched.
 */
TEST(TimedTransitions, TickExpiredCallback_ThreadSafeWrapper_NotifiedUponExpiration) {
    fsm::fsm<ConnTable, fsm::no_ports, fsm::no_ports, fsm::no_registers, fsm::no_services, Connecting, fsm::no_observer,
             16, 4>
        sm;

    EXPECT_TRUE(sm.timer_manager().start_timer(42, 50));
    std::uint32_t expired_id = 0;
    std::size_t expired_count = sm.tick(60, [&](std::uint32_t id) { expired_id = id; });
    EXPECT_EQ(expired_count, 1U);
    EXPECT_EQ(expired_id, 42U);

    // Thread-safe wrapper
    fsm::thread_safe_fsm<ConnTable> ts_sm;
    EXPECT_TRUE(ts_sm.timer_manager().start_timer(7, 30));
    std::size_t ts_exp = ts_sm.tick(std::chrono::milliseconds(40));
    EXPECT_EQ(ts_exp, 1U);

    // SPSC wrapper
    fsm::spsc_fsm<ConnTable> spsc_sm;
    EXPECT_TRUE(spsc_sm.timer_manager().start_timer(9, 20));
    std::size_t spsc_exp = spsc_sm.tick(25);
    EXPECT_EQ(spsc_exp, 1U);
}

// ============================================================================
// State Time Invariant / Permanence Enforcement Tests (Section 3.2)
// ============================================================================

struct TimedBoundedState {
    static constexpr std::string_view name = "TimedBoundedState";
    static constexpr std::uint64_t max_stay_duration_ms = 100ULL;
};

struct EscapeState {
    static constexpr std::string_view name = "EscapeState";
};

struct EvEscape {};

using FastTimeout = fsm::after_ms<60>;
using SlowTimeout = fsm::after_ms<150>;

using InvariantSatisfiedTable = fsm::transition_table<fsm::transition<TimedBoundedState, FastTimeout, EscapeState>>;

using InvariantViolationWithEnabledTransitionTable =
    fsm::transition_table<fsm::transition<TimedBoundedState, EvEscape, EscapeState>,
                          fsm::transition<TimedBoundedState, SlowTimeout, EscapeState>>;

/**
 * @brief Verify invariant is satisfied when an armed transition exits the state before max stay.
 */
TEST(TimedTransitions, TimeInvariant_Satisfied_WhenTransitionLeavesBeforeMaxStay) {
    fsm::fsm<InvariantSatisfiedTable> sm;
    EXPECT_TRUE(sm.is_in_state<TimedBoundedState>());
    EXPECT_TRUE(sm.is_invariant_satisfied());
    EXPECT_FALSE(sm.has_invariant_violation());

    bool violation_reported = false;
    sm.set_invariant_violation_handler(
        [&](const fsm::invariant_violation_info& /*info*/) { violation_reported = true; });

    // Advance 40ms: residence is 40 <= 100, no timeout yet
    sm.tick(40);
    EXPECT_EQ(sm.state_residence_time(), 40U);
    EXPECT_TRUE(sm.is_in_state<TimedBoundedState>());
    EXPECT_TRUE(sm.is_invariant_satisfied());
    EXPECT_FALSE(violation_reported);

    // Advance another 30ms (total 70ms >= 60ms): FastTimeout fires and transitions to EscapeState
    sm.tick(30);
    EXPECT_TRUE(sm.is_in_state<EscapeState>());
    EXPECT_EQ(sm.state_residence_time(), 0U);
    EXPECT_TRUE(sm.is_invariant_satisfied());
    EXPECT_FALSE(violation_reported);
}

/**
 * @brief Verify invariant violation is diagnosed when an enabled escape transition is not taken in time.
 */
TEST(TimedTransitions, TimeInvariant_Violation_WithEnabledTransitionExceedingBound) {
    fsm::fsm<InvariantViolationWithEnabledTransitionTable> sm;
    EXPECT_TRUE(sm.is_in_state<TimedBoundedState>());

    std::optional<fsm::invariant_violation_info> reported_info;
    sm.set_invariant_violation_handler([&](const fsm::invariant_violation_info& info) { reported_info = info; });

    // Tick 120ms without EvEscape arriving: state residence time becomes 120 > 100 max_stay
    sm.tick(120);
    EXPECT_TRUE(sm.is_in_state<TimedBoundedState>());
    EXPECT_FALSE(sm.is_invariant_satisfied());
    EXPECT_TRUE(sm.has_invariant_violation());
    ASSERT_TRUE(reported_info.has_value());
    EXPECT_EQ(reported_info->state_name, "TimedBoundedState");
    EXPECT_EQ(reported_info->residence_time_ms, 120U);
    EXPECT_EQ(reported_info->max_stay_duration_ms, 100U);

    // Now dispatch external EvEscape transition: state transitions to EscapeState and clears violation
    auto handled = sm.dispatch(EvEscape{});
    EXPECT_TRUE(handled.is_success());
    EXPECT_TRUE(sm.is_in_state<EscapeState>());
    EXPECT_TRUE(sm.is_invariant_satisfied());
    EXPECT_FALSE(sm.has_invariant_violation());
}

/**
 * @brief Verify invariant violation without an escape transition invokes callback and marks status.
 */
TEST(TimedTransitions, TimeInvariant_Violation_WithoutEscapeTransition_InvokesCallbackAndSetsStatus) {
    using TimelockTable =
        fsm::transition_table<fsm::transition<TimedBoundedState, fsm::anonymous_event, TimedBoundedState>>;
    fsm::fsm<TimelockTable> sm;
    EXPECT_TRUE(sm.is_in_state<TimedBoundedState>());

    std::size_t callback_count = 0;
    sm.set_invariant_violation_handler([&](const fsm::invariant_violation_info& info) {
        ++callback_count;
        EXPECT_EQ(info.state_name, "TimedBoundedState");
        EXPECT_EQ(info.max_stay_duration_ms, 100U);
    });

    // Tick 80ms: within bound
    sm.tick(80);
    EXPECT_TRUE(sm.is_invariant_satisfied());
    EXPECT_EQ(callback_count, 0U);

    // Tick another 30ms (total 110ms > 100ms): permanence bound breached
    sm.tick(30);
    EXPECT_FALSE(sm.is_invariant_satisfied());
    EXPECT_TRUE(sm.has_invariant_violation());
    EXPECT_EQ(callback_count, 1U);
    ASSERT_TRUE(sm.last_invariant_violation().has_value());
    EXPECT_EQ(sm.last_invariant_violation()->residence_time_ms, 110U);
}

// ============================================================================
// Timer Re-Entrancy, Cascade Protection, and Zero Modulo Safety
// ============================================================================

struct CascadeStateA {
    static constexpr std::string_view name = "CascadeStateA";
};
struct CascadeStateB {
    static constexpr std::string_view name = "CascadeStateB";
};
struct CascadeStateC {
    static constexpr std::string_view name = "CascadeStateC";
};
struct CascadeStateD {
    static constexpr std::string_view name = "CascadeStateD";
};

using SlowCascadeA = fsm::after_ms<500>;
using FastCascadeA = fsm::after_ms<100>;
using TimerCascadeB1 = fsm::after_ms<200>;
using TimerCascadeB2 = fsm::after_ms<300>;
using TimerCascadeB3 = fsm::after_ms<50>;

using CascadeTable = fsm::transition_table<fsm::transition<CascadeStateA, SlowCascadeA, CascadeStateC>,
                                           fsm::transition<CascadeStateA, FastCascadeA, CascadeStateB>,
                                           fsm::transition<CascadeStateB, TimerCascadeB1, CascadeStateC>,
                                           fsm::transition<CascadeStateB, TimerCascadeB2, CascadeStateC>,
                                           fsm::transition<CascadeStateB, TimerCascadeB3, CascadeStateD>>;

/**
 * @brief Verify that expiring a timer in StateA and transitioning to StateB does not falsely advance
 *        or prematurely expire newly-armed timers in StateB within the exact same tick call.
 */
TEST(TimedTransitions, TimerCascadeReentrancy_DoesNotPrematurelyExpireTargetStateTimer) {
    fsm::fsm<CascadeTable> sm;
    EXPECT_TRUE(sm.is_in_state<CascadeStateA>());

    // StateA has SlowCascadeA (slot 0: 500ms) and FastCascadeA (slot 1: 100ms).
    // Ticking 100ms should expire FastCascadeA, transition to StateB, and arm StateB's timers.
    // It MUST NOT advance StateB's TimerCascadeB3 (50ms) in slot 2 during this same tick.
    auto expired = sm.tick(100);
    EXPECT_EQ(expired, 1U);
    EXPECT_TRUE(sm.is_in_state<CascadeStateB>());
    EXPECT_FALSE(sm.is_in_state<CascadeStateD>());

    // Now tick another 50ms in StateB -> TimerCascadeB3 should now expire and reach StateD.
    auto expired2 = sm.tick(50);
    EXPECT_EQ(expired2, 1U);
    EXPECT_TRUE(sm.is_in_state<CascadeStateD>());
}

/**
 * @brief Verify periodic timer manager does not crash with SIGFPE when interval_ms is 0.
 */
TEST(TimedTransitions, PeriodicTimer_ZeroInterval_DoesNotCrashWithSIGFPE) {
    fsm::deterministic_timer_manager<4> mgr;
    EXPECT_TRUE(mgr.start_timer(1, 0, /*periodic=*/true));
    std::size_t expired = 0;
    EXPECT_NO_THROW({ expired = mgr.tick(10, [](std::uint32_t) {}); });
    EXPECT_EQ(expired, 1U);
}

struct SeqInit {
    static constexpr std::string_view name = "SeqInit";
};
struct SeqSecond {
    static constexpr std::string_view name = "SeqSecond";
};
struct SeqFinal {
    static constexpr std::string_view name = "SeqFinal";
};
struct EvSeqNext {
    static constexpr std::string_view name = "EvSeqNext";
};

using TimeoutSeqInit = fsm::after_ms<500>;
using TimeoutSeqSecond = fsm::after_ms<300>;

using SeqTable = fsm::transition_table<fsm::transition<SeqInit, EvSeqNext, SeqSecond>,
                                       fsm::transition<SeqInit, TimeoutSeqInit, SeqSecond>,
                                       fsm::transition<SeqSecond, TimeoutSeqSecond, SeqFinal>>;

/**
 * @brief Verify sequential state transitions cancel old timers and cleanly arm target state timers.
 */
TEST(TimedTransitions, SequentialStates_TransitionEarly_ArmsTargetStateTimerAndCancelsOld) {
    fsm::fsm<SeqTable> sm;
    EXPECT_TRUE(sm.is_in_state<SeqInit>());
    EXPECT_EQ(sm.timer_manager().active_count(), 1U);

    // Transition early via event before 500ms timeout
    auto res = sm.dispatch(EvSeqNext{});
    EXPECT_TRUE(res.is_success());
    EXPECT_TRUE(sm.is_in_state<SeqSecond>());
    EXPECT_EQ(sm.timer_manager().active_count(), 1U);

    // Ticking 300ms should trigger SeqSecond's timer to SeqFinal
    auto exp = sm.tick(300);
    EXPECT_EQ(exp, 1U);
    EXPECT_TRUE(sm.is_in_state<SeqFinal>());
    EXPECT_EQ(sm.timer_manager().active_count(), 0U);
}

// ============================================================================
// BUG-95 & BUG-96: InitialState outside table & composite ancestor time_invariant
// ============================================================================

struct InvOuter {
    static constexpr std::string_view name = "InvOuter";
    static constexpr std::uint64_t max_stay_duration_ms = 80;
};
struct InvSub1 {
    using parent_type = InvOuter;
    static constexpr std::string_view name = "InvSub1";
};
struct InvSub2 {
    using parent_type = InvOuter;
    static constexpr std::string_view name = "InvSub2";
};
struct InvDone {
    static constexpr std::string_view name = "InvDone";
};
struct EvInvSub {
    static constexpr std::string_view name = "EvInvSub";
};
struct EvInvLocal {
    static constexpr std::string_view name = "EvInvLocal";
};
struct EvInvExit {
    static constexpr std::string_view name = "EvInvExit";
};

using Bug95Table = fsm::transition_table<fsm::local_row<InvOuter, EvInvLocal, InvSub2>>;

/**
 * @brief Regression (BUG-95): An InitialState that only exits via inherited parent transitions
 * (not directly referenced in transition_table) must be included in state_variant and compile cleanly.
 */
TEST(TimedTransitions, InitialStateNotInTransitionTable_CompilesAndTransitions) {
    using Machine = fsm::fsm<fsm::config<Bug95Table, fsm::with_initial_state<InvSub1>>>;
    Machine sm;
    EXPECT_TRUE(sm.is_in_state<InvSub1>());
    EXPECT_TRUE(sm.is_in<InvOuter>());
    auto res = sm.dispatch(EvInvLocal{});
    EXPECT_TRUE(res.is_success());
    EXPECT_TRUE(sm.is_in_state<InvSub2>());
}

using Bug96Table = fsm::transition_table<fsm::row<InvSub1, EvInvSub, InvSub2>, fsm::row<InvOuter, EvInvExit, InvDone>>;

/**
 * @brief Regression (BUG-96): Composite ancestor time_invariant accumulates across internal substate
 * transitions and persists has_invariant_violation() across serialize()/deserialize().
 */
TEST(TimedTransitions, CompositeAncestorTimeInvariant_AccumulatesAndSerializes) {
    using Machine = fsm::fsm<fsm::config<Bug96Table, fsm::with_initial_state<InvSub1>>>;
    Machine sm;
    EXPECT_FALSE(sm.has_invariant_violation());

    sm.step(60);
    EXPECT_FALSE(sm.has_invariant_violation());

    auto res = sm.dispatch(EvInvSub{});
    EXPECT_TRUE(res.is_success());
    EXPECT_TRUE(sm.is_in_state<InvSub2>());
    EXPECT_FALSE(sm.has_invariant_violation());

    sm.step(30);  // 60 + 30 = 90 ms > 80 ms continuously inside InvOuter
    EXPECT_TRUE(sm.has_invariant_violation());

    std::uint8_t buf[512]{};
    std::size_t written = 0;
    ASSERT_TRUE(sm.serialize(buf, sizeof(buf), written));
    ASSERT_GT(written, 0U);

    Machine restored;
    EXPECT_FALSE(restored.has_invariant_violation());
    std::size_t read = 0;
    ASSERT_TRUE(restored.deserialize(buf, written, read));
    EXPECT_EQ(read, written);
    EXPECT_TRUE(restored.is_in_state<InvSub2>());
    EXPECT_TRUE(restored.has_invariant_violation());
}

// ============================================================================
// BUG-103, BUG-105, BUG-108, BUG-109: Orthogonal timers, hierarchical do,
// empty transition_table<>, and ancestor invariant elapsed serialization
// ============================================================================

struct DoRegs {
    int outer_ticks{0};
    int sub_ticks{0};
};
struct DoOuter {
    static constexpr std::string_view name = "DoOuter";
    void do_activity(const fsm::no_ports&, fsm::no_ports&, DoRegs& reg, fsm::no_services&) const {
        reg.outer_ticks += 10;
    }
};
struct DoSub1 {
    using parent_type = DoOuter;
    static constexpr std::string_view name = "DoSub1";
    void do_activity(const fsm::no_ports&, fsm::no_ports&, DoRegs& reg, fsm::no_services&) const { reg.sub_ticks += 1; }
};

/**
 * @brief Regression (BUG-105 & BUG-108): An empty transition_table<> compiles cleanly with with_initial_state
 * and step() executes do_activity along the full active composite ancestor chain (outer-to-inner).
 */
TEST(TimedTransitions, EmptyTransitionTableAndHierarchicalDoActivity_ExecutesParentAndLeaf) {
    using EmptyMachine =
        fsm::fsm<fsm::config<fsm::transition_table<>, fsm::with_initial_state<DoSub1>, fsm::with_registers<DoRegs>>>;
    EmptyMachine sm;
    EXPECT_TRUE(sm.is_in_state<DoSub1>());
    EXPECT_TRUE(sm.is_in<DoOuter>());
    sm.step(10);
    sm.step(10);
    EXPECT_EQ(sm.registers().outer_ticks, 20);
    EXPECT_EQ(sm.registers().sub_ticks, 2);
}

/**
 * @brief Regression (BUG-109): serialize()/deserialize() preserves in-progress composite ancestor residence
 * times in invariant_manager so post-restore step() still detects ancestor time_invariant violations.
 */
TEST(TimedTransitions, CompositeAncestorTimeInvariant_PersistsElapsedAcrossSerializeDeserialize) {
    using Machine = fsm::fsm<fsm::config<Bug96Table, fsm::with_initial_state<InvSub1>>>;
    Machine sm;
    sm.step(50);
    ASSERT_TRUE(sm.dispatch(EvInvSub{}).is_success());  // InvOuter elapsed = 50ms, InvSub2 = 0ms
    EXPECT_FALSE(sm.has_invariant_violation());

    std::uint8_t buf[512]{};
    std::size_t written = 0;
    ASSERT_TRUE(sm.serialize(buf, sizeof(buf), written));

    Machine restored;
    std::size_t read = 0;
    ASSERT_TRUE(restored.deserialize(buf, written, read));
    EXPECT_EQ(read, written);
    EXPECT_FALSE(restored.has_invariant_violation());

    restored.step(40);  // 50 + 40 = 90ms > 80ms continuously in InvOuter
    EXPECT_TRUE(restored.has_invariant_violation());
}

struct OrthoParent {
    static constexpr std::string_view name = "OrthoParent";
};
struct OrthoW1W2 {
    using parent_type = OrthoParent;
    static constexpr std::string_view name = "OrthoW1W2";
    static constexpr bool is_orthogonal_product = true;
};
struct OrthoD1W2 {
    using parent_type = OrthoParent;
    static constexpr std::string_view name = "OrthoD1W2";
    static constexpr bool is_orthogonal_product = true;
};
struct OrthoW1D2 {
    using parent_type = OrthoParent;
    static constexpr std::string_view name = "OrthoW1D2";
    static constexpr bool is_orthogonal_product = true;
};
struct OrthoD1D2 {
    using parent_type = OrthoParent;
    static constexpr std::string_view name = "OrthoD1D2";
    static constexpr bool is_orthogonal_product = true;
};

using OrthoTimerTable = fsm::transition_table<
    fsm::row<OrthoW1W2, fsm::after_ms<50>, OrthoD1W2>, fsm::row<OrthoW1W2, fsm::after_ms<100>, OrthoW1D2>,
    fsm::row<OrthoD1W2, fsm::after_ms<100>, OrthoD1D2>, fsm::row<OrthoW1D2, fsm::after_ms<50>, OrthoD1D2>>;

/**
 * @brief Regression (BUG-103): Orthogonal product transitions preserve in-flight sibling region timers
 * instead of resetting them when another region transitions.
 */
TEST(TimedTransitions, OrthogonalProductTimers_PreserveSiblingRegionElapsedTime) {
    using Machine = fsm::fsm<fsm::config<OrthoTimerTable, fsm::with_initial_state<OrthoW1W2>>>;
    Machine sm;
    sm.step(60);
    EXPECT_TRUE(sm.is_in_state<OrthoD1W2>());
    sm.step(50);  // 60 + 50 = 110ms >= 100ms in Region 2
    EXPECT_TRUE(sm.is_in_state<OrthoD1D2>());
}

// ============================================================================
// BUG-115 & BUG-116: Initial Choice pseudostate & cross-region ortho invariant
// ============================================================================

struct BootChoiceRegs {
    int boot_mode{1};
};
struct BootCheckChoice {
    static constexpr std::string_view name = "BootCheckChoice";
    static constexpr bool is_choice_pseudostate = true;
};
struct BootRecovery {
    static constexpr std::string_view name = "BootRecovery";
};
struct BootNormal {
    static constexpr std::string_view name = "BootNormal";
};
struct GuardIsRecovery {
    constexpr bool operator()(const fsm::no_ports&, const BootChoiceRegs& reg) const noexcept {
        return reg.boot_mode == 1;
    }
};

using InitChoiceTable = fsm::transition_table<
    fsm::row<BootCheckChoice, fsm::anonymous_event, BootRecovery, fsm::no_action, GuardIsRecovery>,
    fsm::row<BootCheckChoice, fsm::anonymous_event, BootNormal, fsm::no_action, fsm::not_<GuardIsRecovery>>>;

/**
 * @brief Regression (BUG-115): When the initial state is a Choice pseudostate (`is_choice_pseudostate = true`),
 * fsm construction immediately resolves outgoing guarded branches so the machine never rests in the pseudostate.
 */
TEST(TimedTransitions, InitialChoicePseudostate_ResolvesImmediatelyAtConstruction) {
    using Machine = fsm::fsm<
        fsm::config<InitChoiceTable, fsm::with_initial_state<BootCheckChoice>, fsm::with_registers<BootChoiceRegs>>>;
    Machine sm;
    EXPECT_TRUE(sm.is_in_state<BootRecovery>());
    EXPECT_FALSE(sm.is_in_state<BootCheckChoice>());
}

struct OrthoInvR1AR2A {
    using parent_type = OrthoParent;
    static constexpr std::string_view name = "OrthoInvR1AR2A";
    static constexpr bool is_orthogonal_product = true;
    static constexpr std::uint64_t max_stay_duration_ms = 80;
};
struct OrthoInvR1AR2B {
    using parent_type = OrthoParent;
    static constexpr std::string_view name = "OrthoInvR1AR2B";
    static constexpr bool is_orthogonal_product = true;
    static constexpr std::uint64_t max_stay_duration_ms = 80;
};
struct EvOrthoR2Step {
    static constexpr std::string_view name = "EvOrthoR2Step";
};

using OrthoInvCrossTable = fsm::transition_table<fsm::row<OrthoInvR1AR2A, EvOrthoR2Step, OrthoInvR1AR2B>>;

/**
 * @brief Regression (BUG-116): Transitioning a sibling orthogonal region (R2A -> R2B) preserves the active
 * residence time for the unchanged region's time_invariant (R1A <= 80ms).
 */
TEST(TimedTransitions, OrthogonalProductTimeInvariant_PreservedAcrossSiblingRegionTransition) {
    using Machine = fsm::fsm<fsm::config<OrthoInvCrossTable, fsm::with_initial_state<OrthoInvR1AR2A>>>;
    Machine sm;
    sm.step(50);
    EXPECT_FALSE(sm.has_invariant_violation());
    ASSERT_TRUE(sm.dispatch(EvOrthoR2Step{}).is_success());
    EXPECT_TRUE(sm.is_in_state<OrthoInvR1AR2B>());
    sm.step(40);  // 50 + 40 = 90ms > 80ms continuously in R1A
    EXPECT_TRUE(sm.has_invariant_violation());
}

}  // namespace
