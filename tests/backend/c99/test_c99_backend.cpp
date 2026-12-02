/**
 * @file test_c99_backend.cpp
 * @brief E2E tests for the native Pure-C99 bare-metal backend (--target c99, zero C++ compiler on target).
 */

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "fsm/backend/c99/c99_generator.hpp"
#include "fsm/backend/codegen_backend.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/ir/fsm_ir_serializer.hpp"
#include "fsm/middleend/pass_manager.hpp"

using namespace fsm::ir;
using namespace fsm::backend;
using namespace fsm::backend::c99;

namespace {

std::string find_c_compiler() {
#if defined(_WIN32)
    return "";
#else
    if (std::system("cc --version > /dev/null 2>&1") == 0) {
        return "cc";
    }
    if (std::system("gcc --version > /dev/null 2>&1") == 0) {
        return "gcc";
    }
    if (std::system("clang --version > /dev/null 2>&1") == 0) {
        return "clang";
    }
    return "";
#endif
}

}  // namespace

/**
 * @brief Verify C99CodegenBackend generates pure C99 header/source with zero C++ dependencies and compiles/links
 *        using ONLY a strict C99 compiler (-std=c99 -Wall -Wextra -Werror -pedantic).
 */
TEST(C99Backend, E2E_PureC99CompilesLinksAndRunsWithoutCpp) {
    const std::string cc = find_c_compiler();
    if (cc.empty()) {
        GTEST_SKIP() << "C compiler not found in PATH; skipping Pure-C99 E2E test.";
    }

    FsmIr ir;
    ir.name = "MotorCtrl";
    ir.initial_state = "Stopped";

    TypeDefinition sample_td("SensorSample", TypeKind::Struct);
    sample_td.fields.emplace_back("temp_c", DataType("int32_t"));
    sample_td.fields.emplace_back("ok", DataType("bool"));
    ir.add_type(std::move(sample_td));

    ir.add_service(ServiceMethodSignature("compute_duty", {ServiceParameter("temp", DataType("int32_t"))},
                                          DataType("int32_t"), /*pure=*/true, /*noexcept=*/true, "PID duty"));

    ir.add_state("Stopped");
    ir.add_state("Running");
    ir.add_state("TimedOut");

    ir.add_port(PortDefinition("sensor", "SensorSample", PortDirection::In));
    ir.add_port(PortDefinition("pwm_duty", "int32_t", PortDirection::Out));
    ir.add_variable(VariableDefinition("ticks", "int32_t", "0"));

    SignalDefinition start_sig("Start");
    start_sig.attributes.emplace_back("boost", "int32_t", "0");
    ir.add_signal(std::move(start_sig));
    ir.add_signal(SignalDefinition("Sample"));
    ir.add_signal(SignalDefinition("Stop"));

    ir.add_guard("sensor_ok", "", "sensor.ok && sensor.temp_c < 100", "sensor.ok && sensor.temp_c < 100");

    // Stopped -> Running on Start [sensor_ok] / pwm_duty = ev.boost
    {
        ActionSignature act("start_act");
        act.assignments.emplace_back(LValueTarget("pwm_duty", LValueScope::OutPort), "ev.boost");
        TransitionEdge t("Stopped", "Running", "Start");
        t.set_guard("sensor_ok");
        t.transition_action = std::move(act);
        ir.add_transition(std::move(t));
    }

    // Running -> Running (Internal) on Sample / pwm_duty = compute_duty(sensor.temp_c); ticks += 1;
    {
        ActionSignature act("sample_act");
        ActionCallOp call;
        call.function_name = "compute_duty";
        call.arguments = {"sensor.temp_c"};
        call.result_target = LValueTarget("pwm_duty", LValueScope::OutPort);
        act.instructions.emplace_back(std::move(call), "call compute_duty");
        act.assignments.emplace_back(LValueTarget("ticks", LValueScope::Register), "1", AssignmentOp::AddAssign);

        TransitionEdge t("Running", "Running", "Sample");
        t.kind = TransitionEdgeKind::Internal;
        t.transition_action = std::move(act);
        ir.add_transition(std::move(t));
    }

    // Running -> TimedOut after 50ms
    {
        TransitionEdge t("Running", "TimedOut", "");
        t.trigger = TimeTrigger(50U);
        ir.add_transition(std::move(t));
    }

    // TimedOut -> Stopped on Stop
    ir.add_transition(TransitionEdge("TimedOut", "Stopped", "Stop"));

    C99CodegenBackend backend(C99GeneratorOptions{"motor_ctrl.h"});
    EXPECT_EQ(backend.id(), "c99");
    EXPECT_EQ(backend.capabilities(), TargetCapabilities::c99_baremetal());

    fsm::diagnostic::DiagnosticEngine diag;
    const auto bundle = backend.emit_bundle(ir, diag);
    ASSERT_FALSE(diag.has_errors()) << diag.render_to_string();

    // Verify SHA-256 attestation
    const std::string expected_sha = FsmIrSerializer::compute_sha256(ir);
    EXPECT_NE(bundle.header.find("#define MOTOR_CTRL_IR_SHA256 \"" + expected_sha + "\""), std::string::npos);
    // Zero heap allocations
    EXPECT_EQ(bundle.source.find("malloc"), std::string::npos);
    EXPECT_EQ(bundle.source.find("free("), std::string::npos);

    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "fsmc_pure_c99_backend_test";
    fs::create_directories(tmp_dir);

    {
        std::ofstream f(tmp_dir / "motor_ctrl.h");
        f << bundle.header;
    }
    {
        std::ofstream f(tmp_dir / "motor_ctrl.c");
        f << bundle.source;
    }
    {
        std::ofstream f(tmp_dir / "main.c");
        f << R"c(
#include <assert.h>
#include <string.h>
#include "motor_ctrl.h"

typedef struct {
    int32_t gain;
    int32_t calls;
} pid_ctx_t;

static int32_t my_compute_duty(void* user_data, int32_t temp) {
    pid_ctx_t* ctx = (pid_ctx_t*)user_data;
    ctx->calls += 1;
    return temp * ctx->gain;
}

int main(void) {
    pid_ctx_t ctx = { 3, 0 };
    motor_ctrl_services_t srv = { &ctx, my_compute_duty };
    motor_ctrl_fsm_t fsm;
    motor_ctrl_fsm_t restored;
    motor_ctrl_in_ports_t in_p;
    motor_ctrl_out_ports_t out_p;
    uint8_t snap[128];
    size_t written = 0;
    size_t read_sz = 0;

    memset(&in_p, 0, sizeof(in_p));
    memset(&out_p, 0, sizeof(out_p));

    motor_ctrl_init_with_services(&fsm, &srv);
    assert(motor_ctrl_current_state(&fsm) == MOTOR_CTRL_STATE_STOPPED);
    assert(strcmp(motor_ctrl_state_name(MOTOR_CTRL_STATE_STOPPED), "Stopped") == 0);
    assert(strlen(motor_ctrl_ir_sha256()) == 64);

    /* Guard rejected when sensor.ok == false */
    in_p.sensor.temp_c = 25;
    in_p.sensor.ok = false;
    assert(motor_ctrl_dispatch_start(&fsm, 40, &in_p, &out_p) == MOTOR_CTRL_STATUS_GUARD_REJECTED);
    assert(motor_ctrl_current_state(&fsm) == MOTOR_CTRL_STATE_STOPPED);

    /* Guard passes when sensor.ok == true && temp < 100 */
    in_p.sensor.ok = true;
    assert(motor_ctrl_dispatch_start(&fsm, 40, &in_p, &out_p) == MOTOR_CTRL_STATUS_OK);
    assert(motor_ctrl_current_state(&fsm) == MOTOR_CTRL_STATE_RUNNING);
    assert(out_p.pwm_duty == 40);

    /* Internal transition invokes C service callback & increments register */
    assert(motor_ctrl_dispatch_sample(&fsm, &in_p, &out_p) == MOTOR_CTRL_STATUS_OK);
    assert(ctx.calls == 1);
    assert(out_p.pwm_duty == 75);
    assert(fsm.regs.ticks == 1);

    /* Advance 30ms (still Running) and snapshot */
    assert(motor_ctrl_tick(&fsm, 30, &in_p, &out_p) == MOTOR_CTRL_STATUS_IGNORED);
    assert(motor_ctrl_current_state(&fsm) == MOTOR_CTRL_STATE_RUNNING);
    assert(motor_ctrl_save_snapshot(&fsm, snap, sizeof(snap), &written));
    assert(written == motor_ctrl_snapshot_size(&fsm));

    /* Advance 25ms -> expires 50ms timeout */
    assert(motor_ctrl_tick(&fsm, 25, &in_p, &out_p) == MOTOR_CTRL_STATUS_OK);
    assert(motor_ctrl_current_state(&fsm) == MOTOR_CTRL_STATE_TIMED_OUT);

    /* Corrupted snapshot must fail checksum and leave state intact */
    snap[written - 1] ^= 0xFFU;
    assert(!motor_ctrl_restore_snapshot(&fsm, snap, written, &read_sz));
    assert(motor_ctrl_current_state(&fsm) == MOTOR_CTRL_STATE_TIMED_OUT);
    snap[written - 1] ^= 0xFFU;

    /* Valid restore brings fresh instance back to Running with 30ms elapsed and ticks == 1 */
    motor_ctrl_init_with_services(&restored, &srv);
    assert(motor_ctrl_restore_snapshot(&restored, snap, written, &read_sz));
    assert(read_sz == written);
    assert(motor_ctrl_current_state(&restored) == MOTOR_CTRL_STATE_RUNNING);
    assert(restored.regs.ticks == 1);
    assert(motor_ctrl_tick(&restored, 20, &in_p, &out_p) == MOTOR_CTRL_STATUS_OK);
    assert(motor_ctrl_current_state(&restored) == MOTOR_CTRL_STATE_TIMED_OUT);

    motor_ctrl_destroy(&restored);
    motor_ctrl_destroy(&fsm);
    return 0;
}
)c";
    }

    // Compile and link strictly with the C compiler ONLY (zero C++ involved!)
    const fs::path bin = tmp_dir / "pure_c99_runner";
    const std::string cmd = cc +
                            " -std=c99 -Wall -Wextra -Werror -pedantic -Wstrict-prototypes -Wmissing-prototypes "
                            "-Wshadow -I\"" +
                            tmp_dir.string() + "\" \"" + (tmp_dir / "motor_ctrl.c").string() + "\" \"" +
                            (tmp_dir / "main.c").string() + "\" -o \"" + bin.string() + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << "Pure C99 compilation failed:\n" << cmd;
    ASSERT_EQ(std::system(("\"" + bin.string() + "\"").c_str()), 0) << "Pure C99 runner failed";

    fs::remove_all(tmp_dir);
}

/**
 * @brief Verify external_ref lowers cleanly to #include "<module>.h" and C99 typedef alias.
 */
TEST(C99Backend, LowersExternalTypeRefToC99IncludeAndTypedef) {
    FsmIr ir;
    ir.name = "BusNode";
    ir.initial_state = "Idle";
    ir.add_type(TypeDefinition::make_external("CanFrame", "drivers/can_types.hpp", "drivers.can_frame_t",
                                              TypeKind::Struct, "Shared CAN frame"));
    ir.add_state("Idle");
    ir.add_port(PortDefinition("rx", "CanFrame", PortDirection::In));

    const auto bundle = C99Generator::generate(ir);
    EXPECT_NE(bundle.header.find("#include \"drivers/can_types.h\""), std::string::npos);
    EXPECT_NE(bundle.header.find("typedef can_frame_t bus_node_can_frame_t;"), std::string::npos);
    EXPECT_NE(bundle.header.find("bus_node_can_frame_t rx;"), std::string::npos);
}

/**
 * @brief Verify SignalEmitOp generates a zero-heap static outbox on OutPorts in Pure-C99 and executes cleanly under
 * strict embedded C99 warning flags.
 * @scenario Build an FSM with a SignalEmitOp carrying a typed payload over an output port, generate Pure-C99, compile
 * with -std=c99 -Wall -Wextra -Werror -pedantic -Wstrict-prototypes -Wmissing-prototypes -Wshadow, and verify outbox.
 * @expected Emitted event tag, port name, and payload match in out_ports.outbox and reset cleanly on the next cycle.
 */
TEST(C99Backend, SignalEmitOp_PopulatesStaticOutboxUnderStrictC99) {
    const std::string cc = find_c_compiler();
    if (cc.empty()) {
        GTEST_SKIP() << "No C compiler found on PATH";
    }

    FsmIr ir;
    ir.name = "AlertNode";
    ir.initial_state = "Normal";
    ir.add_state("Normal");
    ir.add_state("Fault");
    ir.add_port(PortDefinition("temp_c", DataType::int32(), PortDirection::In));
    ir.add_signal(SignalDefinition("EvSample"));
    SignalDefinition ev_alert("EvOverTemp");
    ev_alert.attributes.push_back(SignalAttribute{"peak_temp", DataType::int32()});
    ir.add_signal(ev_alert);

    TransitionEdge t("Normal", "Fault", "EvSample");
    t.guard = "temp_c >= 90";
    ActionSignature act("EmitOverTemp");
    SignalEmitOp se;
    se.signal_name = "EvOverTemp";
    se.target_port = "alert_bus";
    se.arguments = {"temp_c"};
    act.instructions.emplace_back(se, "emit overtemp");
    t.transition_action = act;
    ir.add_transition(t);

    const auto bundle = C99Generator::generate(ir);
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "fsmc_test_c99_outbox";
    fs::create_directories(tmp_dir);
    {
        std::ofstream(tmp_dir / "alert_node.h") << bundle.header;
        std::ofstream(tmp_dir / "alert_node.c") << bundle.source;
        std::ofstream(tmp_dir / "main.c") << R"c(
#include <assert.h>
#include <string.h>
#include "alert_node.h"

int main(void) {
    alert_node_fsm_t fsm;
    alert_node_in_ports_t in_p;
    alert_node_out_ports_t out_p;
    alert_node_init(&fsm);

    memset(&in_p, 0, sizeof(in_p));
    memset(&out_p, 0, sizeof(out_p));
    in_p.temp_c = 50;
    assert(alert_node_dispatch_ev_sample(&fsm, &in_p, &out_p) == ALERT_NODE_STATUS_GUARD_REJECTED);
    assert(out_p.outbox_count == 0U);

    in_p.temp_c = 105;
    assert(alert_node_dispatch_ev_sample(&fsm, &in_p, &out_p) == ALERT_NODE_STATUS_OK);
    assert(alert_node_current_state(&fsm) == ALERT_NODE_STATE_FAULT);
    assert(out_p.outbox_count == 1U);
    assert(out_p.outbox[0].tag == ALERT_NODE_OUT_EV_OVER_TEMP);
    assert(strcmp(out_p.outbox[0].port, "alert_bus") == 0);
    assert(out_p.outbox[0].ev_over_temp.peak_temp == 105);

    /* Next cycle resets outbox cleanly */
    assert(alert_node_dispatch_ev_sample(&fsm, &in_p, &out_p) == ALERT_NODE_STATUS_IGNORED);
    assert(out_p.outbox_count == 0U);
    return 0;
}
)c";
    }

    const fs::path bin = tmp_dir / "outbox_runner";
    const std::string cmd = cc +
                            " -std=c99 -Wall -Wextra -Werror -pedantic -Wstrict-prototypes -Wmissing-prototypes "
                            "-Wshadow -I\"" +
                            tmp_dir.string() + "\" \"" + (tmp_dir / "alert_node.c").string() + "\" \"" +
                            (tmp_dir / "main.c").string() + "\" -o \"" + bin.string() + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << "Strict C99 outbox compilation failed:\n" << cmd;
    ASSERT_EQ(std::system(("\"" + bin.string() + "\"").c_str()), 0) << "Strict C99 outbox runner failed";

    fs::remove_all(tmp_dir);
}

/**
 * @brief Verify C99 backend expands compound guards, synthesizes symbolic guard callbacks, runs native zero-heap
 *        deferred event recall, and omits #include "<prefix>.h" in single-TU stdout emit().
 */
TEST(C99Backend, CompoundGuardsDeferredRecallAndSingleTuEmit_StrictC99) {
    FsmIr ir;
    ir.name = "C99AuditFsm";
    ir.initial_state = "Busy";

    ir.add_state("Busy");
    ir.add_state("Ready");
    ir.add_state("Done");
    ir.find_state_mut("Busy")->deferred_events.push_back("Work");

    ir.add_signal(SignalDefinition("Finish"));
    ir.add_signal(SignalDefinition("Work"));
    ir.add_guard("g_ok", "", "", "");
    ir.add_guard("g_safe", "", "", "");

    {
        TransitionEdge t("Busy", "Ready", "Finish");
        t.set_guard("fsm::and_<g_ok, g_safe>");
        ir.add_transition(std::move(t));
    }
    {
        TransitionEdge t("Ready", "Done", "Work");
        ir.add_transition(std::move(t));
    }

    auto pm = fsm::middleend::PassManager::create_lowering_pipeline(TargetCapabilities::c99_baremetal());
    fsm::diagnostic::DiagnosticEngine diag;
    ASSERT_TRUE(pm.run(ir, diag));

    C99CodegenBackend backend;
    const std::string single_tu = backend.emit(ir, diag);
    EXPECT_FALSE(diag.has_errors());
    EXPECT_EQ(single_tu.find("#include \"c99_audit_fsm.h\""), std::string::npos);
    EXPECT_NE(single_tu.find("bool (*g_ok)(void* user_data);"), std::string::npos);
    EXPECT_NE(single_tu.find("bool (*g_safe)(void* user_data);"), std::string::npos);
    EXPECT_EQ(single_tu.find("fsm::and_"), std::string::npos);
    EXPECT_NE(single_tu.find("deferred_queue"), std::string::npos);
    EXPECT_NE(single_tu.find("c99_audit_fsm_recall_deferred"), std::string::npos);

    const std::string cc = find_c_compiler();
    if (cc.empty()) {
        return;
    }

    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "fsmc_c99_guards_deferred_test";
    fs::create_directories(tmp_dir);
    const auto bundle = backend.emit_bundle(ir, diag);
    {
        std::ofstream hf(tmp_dir / "c99_audit_fsm.h");
        hf << bundle.header;
        std::ofstream cf(tmp_dir / "c99_audit_fsm.c");
        cf << bundle.source;
        std::ofstream mf(tmp_dir / "main.c");
        mf << R"c(
#include <assert.h>
#include <stdbool.h>
#include "c99_audit_fsm.h"

static bool cb_ok(void* ud) { (void)ud; return true; }
static bool cb_safe(void* ud) { (void)ud; return true; }

int main(void) {
    c99_audit_fsm_fsm_t fsm;
    c99_audit_fsm_services_t srv = { NULL, cb_ok, cb_safe };
    c99_audit_fsm_init_with_services(&fsm, &srv);
    assert(c99_audit_fsm_current_state(&fsm) == C99_AUDIT_FSM_STATE_BUSY);
    assert(c99_audit_fsm_dispatch_work(&fsm, NULL, NULL) == C99_AUDIT_FSM_STATUS_OK);
    assert(c99_audit_fsm_current_state(&fsm) == C99_AUDIT_FSM_STATE_BUSY);
    assert(c99_audit_fsm_dispatch_finish(&fsm, NULL, NULL) == C99_AUDIT_FSM_STATUS_OK);
    assert(c99_audit_fsm_current_state(&fsm) == C99_AUDIT_FSM_STATE_DONE);
    return 0;
}
)c";
    }

    const fs::path bin = tmp_dir / "deferred_runner";
    const std::string cmd = cc + " -std=c99 -Wall -Wextra -Werror -pedantic -I\"" + tmp_dir.string() + "\" \"" +
                            (tmp_dir / "c99_audit_fsm.c").string() + "\" \"" + (tmp_dir / "main.c").string() +
                            "\" -o \"" + bin.string() + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << "Strict C99 compile failed:\n" << cmd;
    ASSERT_EQ(std::system(("\"" + bin.string() + "\"").c_str()), 0);
    fs::remove_all(tmp_dir);
}

/**
 * @brief Verify C99 backend escapes reserved C99/C++ keywords, translates qualified enum literals (Mode::Off),
 *        and preserves queued deferred events across save/restore snapshots.
 */
TEST(C99Backend, KeywordEscapingQualifiedEnumsAndDeferredSnapshot_StrictC99) {
    FsmIr ir;
    ir.name = "ModeSnap";
    ir.initial_state = "Busy";

    TypeDefinition mode_en("Mode", TypeKind::Enum);
    mode_en.add_literal("Off", 0);
    mode_en.add_literal("Auto", 1);
    ir.add_type(std::move(mode_en));

    ir.add_port(PortDefinition("default", "int32_t", PortDirection::Out));
    ir.add_variable(VariableDefinition("register", "int32_t", "0"));
    ir.add_variable(VariableDefinition("mode", "Mode", "Mode::Off"));

    ir.add_state("Busy");
    ir.find_state_mut("Busy")->deferred_events.push_back("Work");
    ir.add_state("Ready");
    ir.add_state("Done");
    ir.add_signal(SignalDefinition("Finish"));
    ir.add_signal(SignalDefinition("Work"));

    {
        ActionSignature act("set_auto");
        act.assignments.emplace_back(LValueTarget("mode", LValueScope::Register), "Mode::Auto");
        act.assignments.emplace_back(LValueTarget("default", LValueScope::OutPort), "1");
        TransitionEdge t("Busy", "Ready", "Finish");
        t.set_guard("mode == Mode::Off");
        t.transition_action = std::move(act);
        ir.add_transition(std::move(t));
    }
    {
        TransitionEdge t("Ready", "Done", "Work");
        ir.add_transition(std::move(t));
    }

    auto pm = fsm::middleend::PassManager::create_lowering_pipeline(TargetCapabilities::c99_baremetal());
    fsm::diagnostic::DiagnosticEngine diag;
    ASSERT_TRUE(pm.run(ir, diag));

    C99CodegenBackend backend;
    const auto bundle = backend.emit_bundle(ir, diag);
    ASSERT_FALSE(diag.has_errors());
    EXPECT_EQ(bundle.source.find("Mode::"), std::string::npos);
    EXPECT_NE(bundle.header.find("default_"), std::string::npos);
    EXPECT_NE(bundle.header.find("register_"), std::string::npos);

    const std::string cc = find_c_compiler();
    if (cc.empty()) {
        return;
    }

    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "fsmc_c99_kw_enum_snap_test";
    fs::create_directories(tmp_dir);
    {
        std::ofstream hf(tmp_dir / "mode_snap.h");
        hf << bundle.header;
        std::ofstream cf(tmp_dir / "mode_snap.c");
        cf << bundle.source;
        std::ofstream mf(tmp_dir / "main.c");
        mf << R"c(
#include <assert.h>
#include <stdint.h>
#include "mode_snap.h"

int main(void) {
    mode_snap_fsm_t f1, f2;
    uint8_t buf[512];
    size_t w = 0U, r = 0U;
    mode_snap_init(&f1);
    mode_snap_init(&f2);
    assert(f1.regs.mode == MODE_SNAP_MODE_OFF);
    assert(mode_snap_dispatch_work(&f1, NULL, NULL) == MODE_SNAP_STATUS_OK);
    assert(f1.deferred_count == 1U);
    assert(mode_snap_save_snapshot(&f1, buf, sizeof(buf), &w));
    assert(mode_snap_restore_snapshot(&f2, buf, w, &r));
    assert(f2.deferred_count == 1U);
    assert(mode_snap_dispatch_finish(&f2, NULL, NULL) == MODE_SNAP_STATUS_OK);
    assert(mode_snap_current_state(&f2) == MODE_SNAP_STATE_DONE);
    assert(f2.regs.mode == MODE_SNAP_MODE_AUTO);
    return 0;
}
)c";
    }

    const fs::path bin = tmp_dir / "runner";
    const std::string cmd = cc + " -std=c99 -Wall -Wextra -Werror -pedantic -I\"" + tmp_dir.string() + "\" \"" +
                            (tmp_dir / "mode_snap.c").string() + "\" \"" + (tmp_dir / "main.c").string() + "\" -o \"" +
                            bin.string() + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << "Strict C99 compile failed:\n" << cmd;
    ASSERT_EQ(std::system(("\"" + bin.string() + "\"").c_str()), 0);
    fs::remove_all(tmp_dir);
}

/**
 * @brief Regression (BUG-33 & BUG-35): Pure-C99 resolves multi-level composite initial states, runs full
 * ancestor-to-leaf entry/exit LCA cascades, inherits composite outgoing transitions, and supports zero-heap
 * `const char*` String ports/registers with safe `strcmp` comparisons.
 */
TEST(C99BackendTest, MultiLevelHierarchyLcaAndZeroHeapStrings_CompileAndExecute) {
    FsmIr ir;
    ir.name = "HierStrCtrl";
    ir.initial_state = "Outer";
    ir.add_port(PortDefinition("label", DataType::string(), PortDirection::In));
    ir.add_variable(VariableDefinition("x", DataType::uint32(), "0"));
    ir.add_variable(VariableDefinition("saved", DataType::string(), "\"init\""));
    ir.add_event("Go");
    ir.add_event("Abort");

    auto make_add = [](const std::string& name, const std::string& delta) {
        ActionSignature a(name);
        a.assignments.emplace_back(LValueTarget("x", LValueScope::Register), "x + " + delta);
        return a;
    };

    auto& outer = ir.add_state("Outer");
    outer.is_composite = true;
    outer.initial_sub_state = "Mid";
    outer.entry_actions.push_back(make_add("enter_outer", "1"));
    outer.exit_actions.push_back(make_add("exit_outer", "1000"));

    auto& mid = ir.add_state("Mid", "Outer");
    mid.is_composite = true;
    mid.initial_sub_state = "Leaf";
    mid.entry_actions.push_back(make_add("enter_mid", "10"));

    auto& leaf = ir.add_state("Leaf", "Mid");
    leaf.entry_actions.push_back(make_add("enter_leaf", "100"));

    auto& leaf2 = ir.add_state("Leaf2", "Mid");
    leaf2.entry_actions.push_back(make_add("enter_leaf2", "200"));

    ir.add_state("Aborted");

    TransitionEdge go("Leaf", "Leaf2", "Go");
    go.guard = "label == \"go\"";
    ActionSignature save_lbl("save_lbl");
    save_lbl.assignments.emplace_back(LValueTarget("saved", LValueScope::Register), "label");
    go.transition_action = save_lbl;
    ir.add_transition(go);
    ir.add_transition(TransitionEdge("Outer", "Aborted", "Abort"));

    C99GeneratorOptions opts;
    opts.header_include = "hier_str.h";
    C99CodegenBackend backend(opts);
    fsm::diagnostic::DiagnosticEngine diag;
    const auto bundle = backend.emit_bundle(ir, diag);
    ASSERT_FALSE(diag.has_errors()) << diag.render_to_string();
    EXPECT_NE(bundle.header.find("const char* label;"), std::string::npos);
    EXPECT_NE(bundle.source.find("_str_eq("), std::string::npos);

    const std::string cc = find_c_compiler();
    if (cc.empty()) {
        return;
    }

    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "fsmc_c99_hier_str_test";
    fs::create_directories(tmp_dir);
    {
        std::ofstream hf(tmp_dir / "hier_str.h");
        hf << bundle.header;
        std::ofstream cf(tmp_dir / "hier_str.c");
        cf << bundle.source;
        std::ofstream mf(tmp_dir / "main.c");
        mf << R"c(
#include <assert.h>
#include <string.h>
#include "hier_str.h"

int main(void) {
    hier_str_ctrl_fsm_t sm;
    hier_str_ctrl_in_ports_t in_p;
    hier_str_ctrl_init(&sm);
    assert(hier_str_ctrl_current_state(&sm) == HIER_STR_CTRL_STATE_LEAF);
    assert(sm.regs.x == 111U);
    assert(strcmp(sm.regs.saved, "init") == 0);

    in_p.label = "nope";
    assert(hier_str_ctrl_dispatch_go(&sm, &in_p, NULL) == HIER_STR_CTRL_STATUS_GUARD_REJECTED);
    assert(hier_str_ctrl_current_state(&sm) == HIER_STR_CTRL_STATE_LEAF);

    in_p.label = "go";
    assert(hier_str_ctrl_dispatch_go(&sm, &in_p, NULL) == HIER_STR_CTRL_STATUS_OK);
    assert(hier_str_ctrl_current_state(&sm) == HIER_STR_CTRL_STATE_LEAF2);
    assert(sm.regs.x == 311U);
    assert(strcmp(sm.regs.saved, "go") == 0);

    assert(hier_str_ctrl_dispatch_abort(&sm, &in_p, NULL) == HIER_STR_CTRL_STATUS_OK);
    assert(hier_str_ctrl_current_state(&sm) == HIER_STR_CTRL_STATE_ABORTED);
    assert(sm.regs.x == 1311U);
    return 0;
}
)c";
    }

    const fs::path bin = tmp_dir / "runner";
    const std::string cmd = cc + " -std=c99 -Wall -Wextra -Werror -pedantic -I\"" + tmp_dir.string() + "\" \"" +
                            (tmp_dir / "hier_str.c").string() + "\" \"" + (tmp_dir / "main.c").string() + "\" -o \"" +
                            bin.string() + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << "Strict C99 compile failed:\n" << cmd;
    ASSERT_EQ(std::system(("\"" + bin.string() + "\"").c_str()), 0);
    fs::remove_all(tmp_dir);
}

/**
 * @brief Regression (BUG-55 & BUG-57): Pure-C99 expands symbolic guards inside compound boolean expressions
 * inline instead of emitting NULL service callbacks, and executes inline `do_activity_action` in `*_step()`.
 */
TEST(C99BackendTest, CompoundSymbolicGuardsAndInlineDoActivity_CompileAndExecute) {
    FsmIr ir;
    ir.name = "CmpDoCtrl";
    ir.initial_state = "Idle";
    ir.add_port(PortDefinition("x", DataType::int32(), PortDirection::In));
    ir.add_variable(VariableDefinition("y", DataType::int32(), "10"));
    ir.add_variable(VariableDefinition("ticks", DataType::int32(), "0"));
    ir.add_event("EvGo");

    ir.add_guard("x_gt_5", "", std::string("x > 5"), std::string("x > 5"));
    ir.add_guard("y_eq_10", "", std::string("y == 10"), std::string("y == 10"));

    ir.add_state("Idle");
    auto& active = ir.add_state("Active");
    active.do_activity = "Active_do";
    ActionSignature do_sig("Active_do");
    do_sig.assignments.emplace_back(LValueTarget("ticks", LValueScope::Register), "ticks + 1");
    active.do_activity_action = std::move(do_sig);

    TransitionEdge tr("Idle", "Active", "EvGo");
    tr.set_guard("x_gt_5 && y_eq_10");
    ir.add_transition(std::move(tr));

    C99GeneratorOptions opts;
    opts.header_include = "cmp_do.h";
    C99CodegenBackend backend(opts);
    fsm::diagnostic::DiagnosticEngine diag;
    const auto bundle = backend.emit_bundle(ir, diag);
    ASSERT_FALSE(diag.has_errors()) << diag.render_to_string();
    EXPECT_EQ(bundle.source.find("fsm->services.x_gt_5"), std::string::npos);
    EXPECT_NE(bundle.source.find("in_val.x > 5"), std::string::npos);
    EXPECT_NE(bundle.source.find("fsm->regs.y == 10"), std::string::npos);

    const std::string cc = find_c_compiler();
    if (cc.empty()) {
        return;
    }

    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "fsmc_c99_cmp_do_test";
    fs::create_directories(tmp_dir);
    {
        std::ofstream(tmp_dir / "cmp_do.h") << bundle.header;
        std::ofstream(tmp_dir / "cmp_do.c") << bundle.source;
        std::ofstream(tmp_dir / "main.c") << R"c(
#include <assert.h>
#include <string.h>
#include "cmp_do.h"
int main(void) {
    cmp_do_ctrl_fsm_t sm;
    cmp_do_ctrl_in_ports_t in_p;
    memset(&in_p, 0, sizeof(in_p));
    in_p.x = 20;
    cmp_do_ctrl_init(&sm);
    assert(cmp_do_ctrl_dispatch_ev_go(&sm, &in_p, NULL) == CMP_DO_CTRL_STATUS_OK);
    assert(cmp_do_ctrl_current_state(&sm) == CMP_DO_CTRL_STATE_ACTIVE);
    cmp_do_ctrl_step(&sm, &in_p, NULL);
    cmp_do_ctrl_step(&sm, &in_p, NULL);
    assert(sm.regs.ticks == 2);
    return 0;
}
)c";
    }
    const fs::path bin = tmp_dir / "runner";
    const std::string cmd = cc + " -std=c99 -Wall -Wextra -Werror -pedantic -I\"" + tmp_dir.string() + "\" \"" +
                            (tmp_dir / "cmp_do.c").string() + "\" \"" + (tmp_dir / "main.c").string() + "\" -o \"" +
                            bin.string() + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << "Strict C99 compile failed:\n" << cmd;
    ASSERT_EQ(std::system(("\"" + bin.string() + "\"").c_str()), 0);
    fs::remove_all(tmp_dir);
}

/**
 * @brief Regression (BUG-86 & BUG-88): Pure-C99 latches actuator `out_ports` across `tick`/`dispatch`,
 * exposes `_init_with_ports`, and preserves `composite_elapsed_ms` + `invariant_violated` across snapshots.
 */
TEST(C99Backend, OutPortsLatchingInitWithPortsAndCompositeSnapshot_StrictC99) {
    const std::string cc = find_c_compiler();
    if (cc.empty()) {
        GTEST_SKIP() << "No C compiler found on PATH";
    }

    FsmIr ir;
    ir.name = "LatchSnapFsm";
    ir.initial_state = "Active";
    ir.add_port(PortDefinition("pwm", DataType::int32(), PortDirection::Out));
    ir.add_port(PortDefinition("hb", DataType::int32(), PortDirection::Out));
    ir.add_variable(VariableDefinition("ticks", DataType::int32(), "0"));

    auto& active = ir.add_state("Active");
    active.is_composite = true;
    active.initial_sub_state = "S1";
    active.time_invariant = StateTimeInvariant("stay", TimeInvariantOp::LessEqual, 80, TimeUnit::Milliseconds);
    ActionSignature init_act("InitPwm");
    init_act.assignments.emplace_back("pwm", "15");
    active.entry_actions.push_back(init_act);

    auto& s1 = ir.add_state("S1", "Active");
    ActionSignature do_act("S1Do");
    do_act.assignments.emplace_back("ticks", "ticks + 1");
    do_act.assignments.emplace_back("hb", "ticks * 10");
    s1.do_activity = "S1Do";
    s1.do_activity_action = do_act;

    ir.add_state("S2", "Active");
    ir.add_state("TimedOut");
    ir.add_signal(SignalDefinition("EvSub"));
    ir.add_signal(SignalDefinition("EvEscape"));

    TransitionEdge sub_tr("S1", "S2", "EvSub");
    ActionSignature set_pwm("SetPwm");
    set_pwm.assignments.emplace_back("pwm", "80");
    sub_tr.transition_action = set_pwm;
    ir.add_transition(sub_tr);

    ir.add_transition(TransitionEdge("Active", "TimedOut", "EvEscape"));
    TransitionEdge t_to("Active", "TimedOut", "after_100ms");
    t_to.trigger = TimeTrigger(TimeTriggerKind::After, 100, TimeUnit::Milliseconds);
    ir.add_transition(t_to);

    const auto bundle = C99Generator::generate(ir);
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "fsmc_c99_latch_snap_test";
    fs::create_directories(tmp_dir);
    {
        std::ofstream(tmp_dir / "latch_snap_fsm.h") << bundle.header;
        std::ofstream(tmp_dir / "latch_snap_fsm.c") << bundle.source;
        std::ofstream(tmp_dir / "main.c") << R"c(
#include <assert.h>
#include <string.h>
#include "latch_snap_fsm.h"
int main(void) {
    latch_snap_fsm_fsm_t sm, restored;
    latch_snap_fsm_in_ports_t in_p;
    latch_snap_fsm_out_ports_t out_p;
    uint8_t buf[256];
    size_t written = 0U, read_b = 0U;
    memset(&in_p, 0, sizeof(in_p));
    memset(&out_p, 0, sizeof(out_p));
    memset(&restored, 0, sizeof(restored));

    latch_snap_fsm_init_with_ports(&sm, &in_p, &out_p);
    assert(out_p.pwm == 15);
    latch_snap_fsm_tick(&sm, 60U, &in_p, &out_p);
    assert(out_p.pwm == 15 && out_p.hb == 10);

    latch_snap_fsm_dispatch_ev_sub(&sm, &in_p, &out_p);
    assert(out_p.pwm == 80 && out_p.hb == 10);
    latch_snap_fsm_tick(&sm, 30U, &in_p, &out_p);
    assert(out_p.pwm == 80);
    assert(latch_snap_fsm_has_invariant_violation(&sm));

    assert(latch_snap_fsm_save_snapshot(&sm, buf, sizeof(buf), &written));
    assert(latch_snap_fsm_restore_snapshot(&restored, buf, written, &read_b));
    assert(latch_snap_fsm_has_invariant_violation(&restored));
    latch_snap_fsm_tick(&restored, 15U, &in_p, &out_p);
    assert(latch_snap_fsm_current_state(&restored) == LATCH_SNAP_FSM_STATE_TIMED_OUT);
    return 0;
}
)c";
    }
    const fs::path bin = tmp_dir / "runner";
    const std::string cmd = cc + " -std=c99 -Wall -Wextra -Werror -pedantic -I\"" + tmp_dir.string() + "\" \"" +
                            (tmp_dir / "latch_snap_fsm.c").string() + "\" \"" + (tmp_dir / "main.c").string() +
                            "\" -o \"" + bin.string() + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << "Strict C99 compile failed:\n" << cmd;
    ASSERT_EQ(std::system(("\"" + bin.string() + "\"").c_str()), 0);
    fs::remove_all(tmp_dir);
}

/**
 * @brief Regression (BUG-105): Pure-C99 executes do_activity_action along the full active composite
 * ancestor chain (outer-to-inner) on tick/step, not only the leaf state.
 */
TEST(C99BackendTest, HierarchicalDoActivity_ExecutesCompositeAncestorAndSubstate) {
    FsmIr ir;
    ir.name = "HierDoC99";
    ir.initial_state = "Outer";
    ir.add_variable(VariableDefinition("outer_ticks", DataType::int32(), "0"));
    ir.add_variable(VariableDefinition("sub_ticks", DataType::int32(), "0"));

    StateNode outer("Outer");
    outer.is_composite = true;
    outer.initial_sub_state = "Sub1";
    ActionSignature outer_do("Outer_do");
    outer_do.assignments.emplace_back(LValueTarget("outer_ticks", LValueScope::Register), "outer_ticks + 10");
    outer.do_activity = "Outer_do";
    outer.do_activity_action = std::move(outer_do);
    ir.add_state(std::move(outer));

    StateNode sub1("Sub1", "", "Outer");
    ActionSignature sub_do("Sub1_do");
    sub_do.assignments.emplace_back(LValueTarget("sub_ticks", LValueScope::Register), "sub_ticks + 1");
    sub1.do_activity = "Sub1_do";
    sub1.do_activity_action = std::move(sub_do);
    ir.add_state(std::move(sub1));

    const auto out = C99Generator::generate(ir);
    const auto step_pos = out.source.find("hier_do_c99_step(");
    ASSERT_NE(step_pos, std::string::npos);
    const auto case_pos = out.source.find("case HIER_DO_C99_STATE_SUB1:", step_pos);
    ASSERT_NE(case_pos, std::string::npos) << out.source.substr(step_pos);
    const auto break_pos = out.source.find("break;", case_pos);
    ASSERT_NE(break_pos, std::string::npos);
    const std::string sub1_case = out.source.substr(case_pos, break_pos - case_pos);
    EXPECT_NE(sub1_case.find("outer_ticks"), std::string::npos) << sub1_case;
    EXPECT_NE(sub1_case.find("sub_ticks"), std::string::npos) << sub1_case;
}

/**
 * @brief Regression (BUG-114 & BUG-116): Pure-C99 enforces SignalDefinition::validators in event dispatchers
 * and tracks per-region ortho_elapsed_ms[] so sibling region transitions do not starve orthogonal timers.
 */
TEST(C99BackendTest, SignalValidatorsAndOrthogonalTimers_EnforcedInGeneratedC99) {
    FsmIr ir;
    ir.name = "ValOrthoC99";
    ir.initial_state = "Working_W1_W2";
    ir.add_variable(VariableDefinition("cur_rpm", DataType::int32(), "0"));

    SignalDefinition sig("EvSetSpeed");
    sig.attributes.emplace_back("rpm", DataType::int32());
    sig.validators.push_back("rpm >= 0 && rpm <= 5000");
    ir.add_signal(std::move(sig));

    StateNode w1w2("Working_W1_W2");
    w1w2.orthogonal_components = {"W1", "Region1", "W2", "Region2"};
    ir.add_state(std::move(w1w2));
    StateNode d1w2("Working_D1_W2");
    d1w2.orthogonal_components = {"D1", "Region1", "W2", "Region2"};
    ir.add_state(std::move(d1w2));
    StateNode d1d2("Working_D1_D2");
    d1d2.orthogonal_components = {"D1", "Region1", "D2", "Region2"};
    ir.add_state(std::move(d1d2));

    TransitionEdge t1("Working_W1_W2", "Working_D1_W2", "");
    t1.trigger = TimeTrigger(TimeTriggerKind::After, 50, TimeUnit::Milliseconds);
    ir.add_transition(std::move(t1));

    TransitionEdge t2("Working_D1_W2", "Working_D1_D2", "");
    t2.trigger = TimeTrigger(TimeTriggerKind::After, 100, TimeUnit::Milliseconds);
    ir.add_transition(std::move(t2));

    ActionSignature set_rpm("set_rpm");
    set_rpm.assignments.emplace_back(LValueTarget("cur_rpm", LValueScope::Register), "event.rpm");
    ir.add_transition(TransitionEdge("Working_W1_W2", "Working_W1_W2", "EvSetSpeed", std::nullopt, std::move(set_rpm),
                                     "", TransitionEdgeKind::Internal, 0));

    const auto out = C99Generator::generate(ir);
    EXPECT_NE(out.header.find("uint64_t ortho_elapsed_ms["), std::string::npos) << out.header;
    EXPECT_NE(out.source.find("if (!(ev_rpm >= 0 && ev_rpm <= 5000))"), std::string::npos) << out.source;
    EXPECT_NE(out.source.find("return VAL_ORTHO_C99_STATUS_INVALID_ARG;"), std::string::npos) << out.source;
    EXPECT_NE(out.source.find("fsm->ortho_elapsed_ms["), std::string::npos) << out.source;
}

/**
 * @brief Regression (BUG-136): Pure-C99 snapshot serialization (`_snapshot_size`, `_save_snapshot`,
 * `_restore_snapshot`) includes `fsm->ortho_elapsed_ms` so orthogonal region timers survive snapshot roundtrips.
 */
TEST(C99BackendTest, SnapshotSaveAndRestoreIncludesOrthoElapsedMs) {
    FsmIr ir;
    ir.name = "OrthoSnapC99";
    ir.initial_state = "Active_A0_B0";
    StateNode s0("Active_A0_B0");
    s0.orthogonal_components = {"A0", "B0"};
    ir.add_state(s0);
    StateNode s1("Active_A1_B0");
    s1.orthogonal_components = {"A1", "B0"};
    ir.add_state(s1);

    TransitionEdge t("Active_A0_B0", "Active_A1_B0", "");
    TimeTrigger tt;
    tt.duration_value = 100;
    tt.duration_ms = 100;
    tt.unit = TimeUnit::Milliseconds;
    t.trigger = tt;
    t.parent_scope = "A0";
    ir.add_transition(t);

    C99Generator gen;
    const auto out = gen.generate(ir);
    EXPECT_NE(out.source.find("+ sizeof(fsm->ortho_elapsed_ms)"), std::string::npos) << out.source;
    EXPECT_NE(out.source.find("memcpy(out_buf + offset, fsm->ortho_elapsed_ms, sizeof(fsm->ortho_elapsed_ms))"),
              std::string::npos)
        << out.source;
    EXPECT_NE(out.source.find("memcpy(fsm->ortho_elapsed_ms, tmp_ortho_elapsed, sizeof(tmp_ortho_elapsed))"),
              std::string::npos)
        << out.source;
}
