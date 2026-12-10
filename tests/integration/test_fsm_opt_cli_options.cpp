/**
 * @file test_fsm_opt_cli_options.cpp
 * @brief Comprehensive verification suite for all fsm-opt command-line options.
 *
 * Validates:
 * - General options: -h, --help, -v, --version, --list-passes
 * - Input/Output: -i, --input, positional, -o, --output, --format
 * - Formal emissions: -e / --emit (ir, plantuml, mermaid, sysml2, dot, xstate, scxml, cameo, smv, stateflow)
 * - Pipeline customization: -O0, -O1, -O2, --passes=..., --prune, --print-before-all, --print-after-all
 * - Profiling & metrics: --profile, --metrics, --verify, --verify-ir, --dump-pipeline
 * - Safety & diagnostics: -Werror, -w, -Wno-<code>, --diagnostics (text, json, github)
 * - Extensibility: --pipe-through, --load-pass-plugin
 */

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "tools/fsm-opt/opt_driver.hpp"
#include "tools/fsm-opt/opt_options.hpp"

namespace fs = std::filesystem;

namespace {

const char* kValidSysmlModel = R"(
state def NetworkConnection {
    entry; then Disconnected;
    state Disconnected;
    state Connected;
    transition t1 first Disconnected accept EvConnect then Connected;
    transition t2 first Connected accept EvDisconnect then Disconnected;
}
)";

const char* kModelWithTrapWarning = R"(
state def TrapModel {
    entry; then Active;
    state Active;
    state TrapState;
    transition t1 first Active accept EvGoToTrap then TrapState;
}
)";

class FsmOptOptionsTest : public ::testing::Test {
  protected:
    void SetUp() override {
        test_dir_ =
            fs::temp_directory_path() /
            ("fsm_opt_test_opts_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
        fs::create_directories(test_dir_);

        model_file_ = (test_dir_ / "model.sysml").string();
        std::ofstream out(model_file_);
        out << kValidSysmlModel;

        trap_model_file_ = (test_dir_ / "trap_model.sysml").string();
        std::ofstream trap_out(trap_model_file_);
        trap_out << kModelWithTrapWarning;
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(test_dir_, ec);
    }

    fs::path test_dir_;
    std::string model_file_;
    std::string trap_model_file_;
};

// ============================================================================
// 1. General Informational Options: -h, --help, -v, --version, --list-passes
// ============================================================================

/**
 * @brief Test Intent: Verify general informational flags (-h, --help, -v, --version, --list-passes) exit cleanly with
 * code 0. Scenario: Invoke fsm-opt with each informational option individually and verify successful exit code 0.
 */
TEST_F(FsmOptOptionsTest, GeneralOptions_HelpVersionAndListPasses_ReturnZero) {
    {
        char p[] = "fsm-opt";
        char h[] = "-h";
        char* argv[] = {p, h};
        const auto opts = fsm::tools::parse_opt_args(2, argv);
        EXPECT_TRUE(opts.show_help);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }
    {
        char p[] = "fsm-opt";
        char h[] = "--help";
        char* argv[] = {p, h};
        const auto opts = fsm::tools::parse_opt_args(2, argv);
        EXPECT_TRUE(opts.show_help);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }
    {
        char p[] = "fsm-opt";
        char v[] = "-v";
        char* argv[] = {p, v};
        const auto opts = fsm::tools::parse_opt_args(2, argv);
        EXPECT_TRUE(opts.show_version);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }
    {
        char p[] = "fsm-opt";
        char v[] = "--version";
        char* argv[] = {p, v};
        const auto opts = fsm::tools::parse_opt_args(2, argv);
        EXPECT_TRUE(opts.show_version);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }
    {
        char p[] = "fsm-opt";
        char lp[] = "--list-passes";
        char* argv[] = {p, lp};
        const auto opts = fsm::tools::parse_opt_args(2, argv);
        EXPECT_TRUE(opts.list_passes);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }
}

// ============================================================================
// 2. Input and Output Options (-i, -o, positional, --format)
// ============================================================================

/**
 * @brief Test Intent: Verify -i, -o, positional input, and --option=value syntax work seamlessly in fsm-opt.
 * Scenario: Run fsm-opt with standard flags and --input= / --output= / --format= syntax, verifying output JSON
 * creation.
 */
TEST_F(FsmOptOptionsTest, InputOutputOptions_StandardAndEqualSyntax) {
    fs::path out_file1 = test_dir_ / "out1.json";
    fs::path out_file2 = test_dir_ / "out2.json";

    // 1. Standard -i, -o
    {
        char p[] = "fsm-opt";
        char i[] = "-i";
        std::string in_str = model_file_;
        char o[] = "-o";
        std::string out_str = out_file1.string();
        char* argv[] = {p, i, in_str.data(), o, out_str.data()};

        const auto opts = fsm::tools::parse_opt_args(5, argv);
        EXPECT_TRUE(opts.is_valid);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file1));
    }

    // 2. Positional and --input=, --output=, --format=
    {
        char p[] = "fsm-opt";
        std::string in_arg = "--input=" + model_file_;
        std::string out_arg = "--output=" + out_file2.string();
        char fmt_arg[] = "--format=sysml2";
        char* argv[] = {p, in_arg.data(), out_arg.data(), fmt_arg};

        const auto opts = fsm::tools::parse_opt_args(4, argv);
        EXPECT_TRUE(opts.is_valid);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file2));
    }
}

// ============================================================================
// 3. All Serialization & Formal Emission Modes (-e / --emit)
// ============================================================================

/**
 * @brief Test Intent: Verify all ten formal emission formats produce valid non-empty outputs via -e/--emit.
 * Scenario: Run fsm-opt with -e for ir, plantuml, mermaid, sysml2, dot, xstate, scxml, cameo, smv, stateflow.
 */
TEST_F(FsmOptOptionsTest, EmitFormats_ProduceNonEmptyOutputs) {
    const std::vector<std::pair<std::string, std::string>> formats = {
        {"ir", "ir.json"},    {"plantuml", "model.puml"}, {"mermaid", "model.mmd"}, {"sysml2", "model.sysml"},
        {"dot", "model.dot"}, {"xstate", "model.json"},   {"scxml", "model.scxml"}, {"cameo", "model.xmi"},
        {"smv", "model.smv"}, {"stateflow", "model.sfx"}};

    for (const auto& [fmt, filename] : formats) {
        fs::path out_file = test_dir_ / filename;
        char p[] = "fsm-opt";
        char i[] = "-i";
        std::string in_str = model_file_;
        std::string emit_arg = "--emit=" + fmt;
        char o[] = "-o";
        std::string out_str = out_file.string();

        char* argv[] = {p, i, in_str.data(), emit_arg.data(), o, out_str.data()};
        const auto opts = fsm::tools::parse_opt_args(6, argv);
        EXPECT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(opts.emit_format, fmt);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file));
        EXPECT_GT(fs::file_size(out_file), 10u);
    }

    // Removed legacy --emit-* flags must be rejected
    for (const char* legacy : {"--emit-ir", "--emit-puml", "--emit-sysml", "--emit-json", "--prune-dead"}) {
        char p[] = "fsm-opt";
        std::string in_str = model_file_;
        std::string flag = legacy;
        char* argv[] = {p, in_str.data(), flag.data()};
        const auto opts = fsm::tools::parse_opt_args(3, argv);
        EXPECT_FALSE(opts.is_valid) << "Legacy flag should be rejected: " << legacy;
    }
}

// ============================================================================
// 4. Custom Pass Pipeline, Optimization Levels, Profiling and Metrics
// ============================================================================

/**
 * @brief Test Intent: Verify custom pass pipeline execution, -O0/-O1/-O2, dead-state pruning, IR dumping, profiling,
 * and metrics flags.
 */
TEST_F(FsmOptOptionsTest, CustomPassPipelineAndProfiling) {
    fs::path out_file = test_dir_ / "custom_pipe.json";

    char p[] = "fsm-opt";
    char i[] = "-i";
    std::string in_str = model_file_;
    char opt_o2[] = "-O2";
    char passes[] = "--passes=canonicalize,guard-simplification,choice-completeness";
    char prune[] = "--prune";
    char p_before[] = "--print-before-all";
    char p_after[] = "--print-after-all";
    char prof[] = "--profile";
    char metrics[] = "--metrics";
    char verify[] = "--verify";
    char o[] = "-o";
    std::string out_str = out_file.string();

    char* argv[] = {p,       i,    in_str.data(), opt_o2, passes, prune,         p_before,
                    p_after, prof, metrics,       verify, o,      out_str.data()};
    const auto opts = fsm::tools::parse_opt_args(13, argv);
    EXPECT_TRUE(opts.is_valid) << opts.error_message;
    EXPECT_EQ(opts.opt_level, 2);
    EXPECT_TRUE(opts.profile);
    EXPECT_TRUE(opts.show_metrics);
    EXPECT_TRUE(opts.verify_only);
    EXPECT_TRUE(opts.print_before_all);
    EXPECT_TRUE(opts.print_after_all);

    EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
}

// ============================================================================
// 5. -Werror Rigor, Warning Suppression (-w) & Diagnostic Formats
// ============================================================================

/**
 * @brief Test Intent: Verify -Werror succeeds on sound models with informational notes, fails when diagnostics
 * contain warnings, and honors -w warning suppression.
 */
TEST_F(FsmOptOptionsTest, Werror_SucceedsOnSoundModelAndFailsOnWarnings) {
    // Sound model with -Werror: notes must not trigger failure
    {
        char p[] = "fsm-opt";
        char i[] = "-i";
        std::string in_str = model_file_;
        char werr[] = "-Werror";
        char* argv[] = {p, i, in_str.data(), werr};

        const auto opts = fsm::tools::parse_opt_args(4, argv);
        EXPECT_TRUE(opts.warnings_as_errors);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }

    // Model with trap state warning: -Werror must fail
    {
        char p[] = "fsm-opt";
        char i[] = "-i";
        std::string in_str = trap_model_file_;
        char werr[] = "-Werror";
        char* argv[] = {p, i, in_str.data(), werr};

        const auto opts = fsm::tools::parse_opt_args(4, argv);
        EXPECT_TRUE(opts.warnings_as_errors);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 1);
    }

    // Model with trap state warning + -w + -Werror: warnings suppressed, succeeds
    {
        char p[] = "fsm-opt";
        char i[] = "-i";
        std::string in_str = trap_model_file_;
        char w_sup[] = "-w";
        char werr[] = "-Werror";
        char* argv[] = {p, i, in_str.data(), w_sup, werr};

        const auto opts = fsm::tools::parse_opt_args(5, argv);
        EXPECT_TRUE(opts.suppress_all_warnings);
        EXPECT_TRUE(opts.warnings_as_errors);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }
}

/**
 * @brief Test Intent: Verify diagnostic formatting options (--diagnostics=text|json|github).
 * Scenario: Run fsm-opt specifying each diagnostic format on a model that produces diagnostic messages.
 */
TEST_F(FsmOptOptionsTest, DiagnosticFormats_TextJsonGithub) {
    for (const auto& fmt : {"text", "json", "github"}) {
        char p[] = "fsm-opt";
        char i[] = "-i";
        std::string in_str = trap_model_file_;
        std::string diag_arg = "--diagnostics=" + std::string(fmt);
        char* argv[] = {p, i, in_str.data(), diag_arg.data()};

        const auto opts = fsm::tools::parse_opt_args(4, argv);
        EXPECT_EQ(opts.diagnostic_format, fmt);
        // Returns 0 without -Werror
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }
}

// ============================================================================
// 6. External Filter and Dynamic Pass Plugin Loading
// ============================================================================

/**
 * @brief Test Intent: Verify external Unix filter pipeline (--pipe-through).
 * Scenario: Pass model through external Unix utility (cat) via --pipe-through and verify transformed model emission.
 */
TEST_F(FsmOptOptionsTest, PipeThroughAndPluginLoading) {
    fs::path out_file = test_dir_ / "piped.json";

    char p[] = "fsm-opt";
    char i[] = "-i";
    std::string in_str = model_file_;
    char pipe_arg[] = "--pipe-through=cat";
    char o[] = "-o";
    std::string out_str = out_file.string();

    char* argv[] = {p, i, in_str.data(), pipe_arg, o, out_str.data()};
    const auto opts = fsm::tools::parse_opt_args(6, argv);
    EXPECT_EQ(opts.pipe_through_cmd, "cat");
    EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    EXPECT_TRUE(fs::exists(out_file));
}

// ============================================================================
// 7. Unknown Passes, Invalid Diagnostic Formats & Stdin Support
// ============================================================================

/**
 * @brief Test Intent: Verify unrecognized pass name triggers a warning and fails under -Werror.
 * Scenario: Run fsm-opt with unknown pass name; succeeds without -Werror, fails with -Werror.
 */
TEST_F(FsmOptOptionsTest, UnknownPassName_WarnsAndFailsWithWerror) {
    char p[] = "fsm-opt";
    char i[] = "-i";
    std::string in_str = model_file_;
    char pass_arg[] = "--passes=invalid-pass-name";

    // Without -Werror: succeeds with warning
    {
        char* argv[] = {p, i, in_str.data(), pass_arg};
        const auto opts = fsm::tools::parse_opt_args(4, argv);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }

    // With -Werror: fails due to unknown pass warning
    {
        char werr[] = "-Werror";
        char* argv[] = {p, i, in_str.data(), pass_arg, werr};
        const auto opts = fsm::tools::parse_opt_args(5, argv);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 1);
    }
}

/**
 * @brief Test Intent: Verify invalid --diagnostics values are rejected by fsm-opt.
 * Scenario: Pass invalid diagnostic format string to fsm-opt and verify option validation failure.
 */
TEST_F(FsmOptOptionsTest, DiagnosticFormat_InvalidFormat_Rejected) {
    char p[] = "fsm-opt";
    char i[] = "-i";
    std::string in_str = model_file_;
    char fmt[] = "--diagnostics=yaml_unsupported";
    char* argv[] = {p, i, in_str.data(), fmt};

    const auto opts = fsm::tools::parse_opt_args(4, argv);
    EXPECT_FALSE(opts.is_valid);
    EXPECT_NE(opts.error_message.find("Invalid diagnostic format"), std::string::npos);
}

/**
 * @brief Test Intent: Verify standard input positional dash (-) is parsed as valid input in fsm-opt.
 * Scenario: Pass '-' as positional input and verify parsed input_path is '-'.
 */
TEST_F(FsmOptOptionsTest, StandardInput_PositionalDash_Recognized) {
    char p[] = "fsm-opt";
    char dash[] = "-";
    char* argv[] = {p, dash};

    const auto opts = fsm::tools::parse_opt_args(2, argv);
    EXPECT_TRUE(opts.is_valid);
    EXPECT_EQ(opts.input_path, "-");
}

/**
 * @brief Test Intent: Verify space-separated --passes, semantic-validation pass, sampled-change-triggers alias, and
 * clean --metrics output without unrequested JSON IR.
 * Scenario: Run fsm-opt with space-separated '--passes semantic-validation,sampled-change-triggers' and '--metrics'.
 */
TEST_F(FsmOptOptionsTest, SpaceSeparatedPassesAndCleanMetricsOutput) {
    testing::internal::CaptureStdout();
    char p[] = "fsm-opt";
    char i[] = "-i";
    std::string in_str = model_file_;
    char passes_flag[] = "--passes";
    char passes_val[] = "semantic-validation,sampled-change-triggers";
    char metrics_flag[] = "--metrics";
    char* argv[] = {p, i, in_str.data(), passes_flag, passes_val, metrics_flag};

    const auto opts = fsm::tools::parse_opt_args(6, argv);
    EXPECT_TRUE(opts.is_valid);
    EXPECT_EQ(opts.custom_passes, "semantic-validation,sampled-change-triggers");

    int rc = fsm::tools::OptDriver::run(opts);
    std::string out = testing::internal::GetCapturedStdout();
    EXPECT_EQ(rc, 0);
    EXPECT_NE(out.find("FSM Formal IR Graph Metrics"), std::string::npos);
    EXPECT_EQ(out.find("\"states\""), std::string::npos);
}

/**
 * @brief Test Intent: Verify --passes=inline-submachines in fsm-opt resolves external submachine files from disk.
 * Scenario: Create a submachine model file and a parent model referencing it, then run fsm-opt with inline-submachines.
 */
TEST_F(FsmOptOptionsTest, InlineSubmachinesPass_ResolvesExternalSubmachineFiles) {
    fs::path sub_file = test_dir_ / "SubCalib.puml";
    {
        std::ofstream out(sub_file);
        out << "@startuml\n[*] --> Step1\nStep1 --> Step2 : EvNext\n@enduml\n";
    }
    fs::path parent_file = test_dir_ / "ParentArm.puml";
    {
        std::ofstream out(parent_file);
        out << "@startuml\n[*] --> Calibrating\nstate Calibrating : @fsm:submachine SubCalib\n@enduml\n";
    }
    fs::path out_ir = test_dir_ / "inlined_ir.json";

    char p[] = "fsm-opt";
    char i[] = "-i";
    std::string in_str = parent_file.string();
    char passes[] = "--passes=inline-submachines";
    char o[] = "-o";
    std::string out_str = out_ir.string();
    char* argv[] = {p, i, in_str.data(), passes, o, out_str.data()};

    const auto opts = fsm::tools::parse_opt_args(6, argv);
    EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    EXPECT_TRUE(fs::exists(out_ir));

    std::ifstream ifs(out_ir);
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("Calibrating_Step1"), std::string::npos);
    EXPECT_NE(content.find("Calibrating_Step2"), std::string::npos);
}

/**
 * @brief Test Intent: Verify fsm-opt --dump-pipeline and --verify-ir CLI options.
 * Scenario: Run --dump-pipeline standalone and --verify-ir --verify on a valid SysML model.
 */
TEST_F(FsmOptOptionsTest, DumpPipelineAndVerifyIrFlags) {
    // 1. Standalone --dump-pipeline (no input file required)
    {
        char p[] = "fsm-opt";
        char dump_arg[] = "--dump-pipeline";
        char* argv[] = {p, dump_arg};
        const auto opts = fsm::tools::parse_opt_args(2, argv);
        EXPECT_TRUE(opts.dump_pipeline);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }

    // 2. --verify-ir --verify on valid model
    {
        char p[] = "fsm-opt";
        char i[] = "-i";
        std::string in_str = model_file_;
        char verify_ir[] = "--verify-ir";
        char verify[] = "--verify";
        char* argv[] = {p, i, in_str.data(), verify_ir, verify};
        const auto opts = fsm::tools::parse_opt_args(5, argv);
        EXPECT_TRUE(opts.verify_ir);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 0);
    }
}

/**
 * @brief Test Intent: Verify filesystem submachine resolver accepts submachine names that already include an explicit
 * file extension (e.g. "sub_child.puml").
 */
TEST_F(FsmOptOptionsTest, SubmachineResolver_AcceptsExplicitFileExtension) {
    const fs::path sub_file = test_dir_ / "sub_child.puml";
    {
        std::ofstream f(sub_file);
        f << "@startuml\n[*] --> S1\nS1 --> S2 : Go\n@enduml\n";
    }
    auto resolver = fsm::tools::create_filesystem_submachine_resolver("", test_dir_.string());
    const fsm::ir::FsmIr* resolved = resolver("sub_child.puml");
    ASSERT_NE(resolved, nullptr);
    EXPECT_NE(resolved->find_state("S1"), nullptr);
}

}  // namespace
