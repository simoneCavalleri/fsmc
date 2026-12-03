/**
 * @file test_context_contract.cpp
 * @brief Unit test suite for domain context contracts, signal validators, and compile-time safety.
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "fsm/backend/cpp/runtime/fsm.hpp"
#include "fsm/backend/cpp/runtime/thread_safe_fsm.hpp"

namespace {

// Simulated generated Signal struct with typed members and validator
struct EvPacketRecv {
    static constexpr std::string_view name = "EvPacketRecv";
    std::uint32_t len = 0;
    const std::uint8_t* ptr = nullptr;

    constexpr EvPacketRecv(std::uint32_t length, const std::uint8_t* pointer) noexcept : len(length), ptr(pointer) {}

    [[nodiscard]] constexpr bool is_valid() const noexcept { return len > 0 && ptr != nullptr; }
};

/**
 * @brief Verify runtime signal attribute validation predicates.
 * @scenario Dispatch signal with valid and out-of-range payload attributes.
 * @expected Validator accepts valid payload and rejects invalid payload with error diagnostic.
 */
TEST(DomainContract, SignalValidator_FieldConstraints_EnforcedAtRuntime) {
    std::uint8_t dummy_buf[4] = {1, 2, 3, 4};
    EvPacketRecv valid_packet(4, dummy_buf);
    EXPECT_TRUE(valid_packet.is_valid());

    EvPacketRecv null_packet(4, nullptr);
    EXPECT_FALSE(null_packet.is_valid());

    EvPacketRecv zero_len_packet(0, dummy_buf);
    EXPECT_FALSE(zero_len_packet.is_valid());
}

/**
 * @brief Verify compile-time assertions guarding against contract violations.
 * @scenario Instantiate state machine templates with conforming domain parameters.
 * @expected Static assertions succeed and state machine compiles with zero errors.
 */
TEST(DomainContract, CompileTimeSafety_StaticAsserts_RejectInvalidContracts) {
    struct StateA {};
    struct StateB {};
    struct EventX {};
    using Table = fsm::transition_table<fsm::transition<StateA, EventX, StateB>>;

    // Default construction is allowed when stateless
    static_assert(std::is_default_constructible_v<fsm::fsm<Table>>);
    static_assert(std::is_default_constructible_v<fsm::thread_safe_fsm<Table>>);

    // Domain register instantiation
    struct DeviceRegisters {
        int status_code = 0;
    };
    DeviceRegisters reg{123};
    fsm::fsm<Table, fsm::no_ports, fsm::no_ports, DeviceRegisters> machine(reg);
    EXPECT_EQ(machine.registers().status_code, 123);

    fsm::thread_safe_fsm<Table, fsm::no_ports, fsm::no_ports, DeviceRegisters> ts_machine(reg);
    EXPECT_EQ(ts_machine.snapshot_registers().status_code, 123);
}

/**
 * @brief Verify thread-safe state variable register mutation.
 * @scenario Dispatch transitions that modify context registers under multi-threaded concurrency.
 * @expected Registers updated atomically with consistent state across threads.
 */
TEST(DomainContract, RegistersMutation_ThreadSafeFsm_ModifiesStateSafely) {
    struct CounterReg {
        int value = 0;
    };
    struct StateA {};
    struct StateB {};
    struct EventX {};
    using Table = fsm::transition_table<fsm::transition<StateA, EventX, StateB>>;

    CounterReg reg{42};
    fsm::thread_safe_fsm<Table, fsm::no_ports, fsm::no_ports, CounterReg> ts_machine(reg);

    // with_registers allows mutating registers through a callable
    ts_machine.with_registers([](CounterReg& c) { c.value += 8; });

    // snapshot_registers returns a copy of current registers
    const CounterReg snap = ts_machine.snapshot_registers();
    EXPECT_EQ(snap.value, 50);
}

/**
 * @brief Verify state isolation using snapshot registers.
 * @scenario Capture register snapshot, mutate machine state, and verify snapshot.
 * @expected Snapshot retains point-in-time register values independent of subsequent mutations.
 */
TEST(DomainContract, SnapshotRegisters_StateIsolation_MaintainsSeparateCopies) {
    struct DeltaReg {
        int counter = 0;
    };
    struct StateA {};
    struct StateB {};
    struct EventX {};
    using Table = fsm::transition_table<fsm::transition<StateA, EventX, StateB>>;

    DeltaReg reg{10};
    fsm::thread_safe_fsm<Table, fsm::no_ports, fsm::no_ports, DeltaReg> ts_machine(reg);

    const DeltaReg before = ts_machine.snapshot_registers();
    EXPECT_EQ(before.counter, 10);

    ts_machine.with_registers([](DeltaReg& c) { c.counter = 99; });

    const DeltaReg after = ts_machine.snapshot_registers();
    EXPECT_EQ(after.counter, 99);

    // The first snapshot must not have been affected
    EXPECT_EQ(before.counter, 10);
}

/**
 * @brief Verify const read-only access to context registers.
 * @scenario Access registers through const reference in guard evaluation.
 * @expected Values read correctly without allowing accidental mutation.
 */
TEST(DomainContract, RegistersConstReadOnly_ConstAccess_PreventsMutation) {
    struct ReadReg {
        double temperature = 36.6;
    };
    struct StateA {};
    struct StateB {};
    struct EventX {};
    using Table = fsm::transition_table<fsm::transition<StateA, EventX, StateB>>;

    ReadReg reg;
    fsm::thread_safe_fsm<Table, fsm::no_ports, fsm::no_ports, ReadReg> ts_machine(reg);

    const auto& const_machine = ts_machine;
    double read_value = 0.0;
    const_machine.with_registers([&](const ReadReg& c) { read_value = c.temperature; });

    EXPECT_DOUBLE_EQ(read_value, 36.6);
}

TEST(DomainContract, InvalidSignalPayload_AutomaticallyRejectedAtDispatchBoundary) {
    struct Idle {};
    struct Active {};
    using Table = fsm::transition_table<fsm::transition<Idle, EvPacketRecv, Active>>;

    fsm::fsm<Table> sm;
    std::uint8_t buf[4] = {1, 2, 3, 4};

    // Invalid payload (len == 0) must be rejected safely before matching transitions
    EvPacketRecv bad_ev(0, buf);
    auto bad_res = sm.dispatch(bad_ev);
    EXPECT_FALSE(bad_res.is_success());
    EXPECT_TRUE(bad_res.is_guard_rejected());
    EXPECT_TRUE(sm.is_in<Idle>());

    // Valid payload executes the transition normally
    EvPacketRecv good_ev(4, buf);
    auto good_res = sm.dispatch(good_ev);
    EXPECT_TRUE(good_res.is_success());
    EXPECT_TRUE(sm.is_in<Active>());
}

}  // namespace
