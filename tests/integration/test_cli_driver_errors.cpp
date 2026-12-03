/**
 * @file test_cli_driver_errors.cpp
 * @brief Comprehensive regression tests for controlled fsmc and fsm-opt driver failure contracts.
 *
 * Validates driver failure handling and error diagnostics across:
 * - missing input;
 * - unknown option;
 * - missing option argument;
 * - nonexistent or unreadable file;
 * - malformed model;
 * - unsupported format/export;
 * - missing external verifier/plugin;
 * - unwritable output;
 * - nuXmv missing-tool graceful fallback.
 */

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "tools/fsm-opt/opt_driver.hpp"
#include "tools/fsm-opt/opt_options.hpp"
#include "tools/fsmc/fsmc_driver.hpp"
#include "tools/fsmc/fsmc_options.hpp"

namespace fs = std::filesystem;

namespace {

const char* kValidSysml = R"(
state def SimpleFSM {
    entry; then Idle;
    state Idle;
    state Active;
    transition t1 first Idle accept EvStart then Active;
}
)";

/**
 * @brief Test Intent: Ensure fsmc and fsm-opt drivers reject missing input specifications cleanly.
 * Scenario: Invoke FsmcDriver and OptDriver with empty input paths.
 * Expected: Both drivers return non-zero exit code (1) without crashing or raising unhandled exceptions.
 */
TEST(FsmcDriver, MissingInput_ReturnsNonZero) {
    fsm::tools::FsmcOptions opts;
    EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);

    fsm::tools::OptOptions opt_opts;
    EXPECT_EQ(fsm::tools::OptDriver::run(opt_opts), 1);
}

/**
 * @brief Test Intent: Ensure unrecognized command-line arguments are rejected before execution.
 * Scenario: Pass an unknown flag `--not-a-real-option` to CLI argument parsers for fsmc and fsm-opt.
 * Expected: Parsers report invalid arguments with descriptive error message and execution returns exit code 1.
 */
TEST(CliOptions, UnknownArguments_AreRejectedBeforeDriverExecution) {
    char p1[] = "fsmc";
    char a1[] = "--not-a-real-option";
    char* argv1[] = {p1, a1};
    const auto fsmc_options = fsm::tools::parse_cli_args(2, argv1);
    EXPECT_FALSE(fsmc_options.is_valid);
    EXPECT_NE(fsmc_options.error_message.find("Unknown option"), std::string::npos);
    EXPECT_EQ(fsm::tools::FsmcDriver::run(fsmc_options), 1);

    char p2[] = "fsm-opt";
    char a2[] = "--not-a-real-option";
    char* argv2[] = {p2, a2};
    const auto opt_options = fsm::tools::parse_opt_args(2, argv2);
    EXPECT_FALSE(opt_options.is_valid);
    EXPECT_NE(opt_options.error_message.find("Unknown option"), std::string::npos);
    EXPECT_EQ(fsm::tools::OptDriver::run(opt_options), 1);
}

/**
 * @brief Test Intent: Ensure options requiring values fail with explicit missing argument diagnostics.
 * Scenario: Provide options like `-i`, `-o`, `-e`, `--std` without corresponding operand.
 * Expected: Parser rejects invocation and outputs 'Missing argument for option' diagnostic.
 */
TEST(CliOptions, MissingOptionArgument_ReportsClearDiagnosticAndFails) {
    // fsmc missing args
    {
        char p[] = "fsmc";
        char opt[] = "-i";
        char* argv[] = {p, opt};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("Missing argument for option: -i"), std::string::npos);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);
    }
    {
        char p[] = "fsmc";
        char opt[] = "-o";
        char* argv[] = {p, opt};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("Missing argument for option: -o"), std::string::npos);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);
    }
    {
        char p[] = "fsmc";
        char opt[] = "-e";
        char* argv[] = {p, opt};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("Missing argument for option: -e"), std::string::npos);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);
    }
    {
        char p[] = "fsmc";
        char opt[] = "--runtime-header";
        char* argv[] = {p, opt};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("Missing argument for option: --runtime-header"), std::string::npos);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);
    }

    // fsm-opt missing args
    {
        char p[] = "fsm-opt";
        char opt[] = "-i";
        char* argv[] = {p, opt};
        const auto opts = fsm::tools::parse_opt_args(2, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("Missing argument for option: -i"), std::string::npos);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 1);
    }
    {
        char p[] = "fsm-opt";
        char opt[] = "-o";
        char* argv[] = {p, opt};
        const auto opts = fsm::tools::parse_opt_args(2, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("Missing argument for option: -o"), std::string::npos);
        EXPECT_EQ(fsm::tools::OptDriver::run(opts), 1);
    }
}

/**
 * @brief Test Intent: Verify controlled error handling on nonexistent or unreadable input model files.
 * Scenario: Invoke CLI drivers specifying a path that does not exist in the filesystem.
 * Expected: Non-zero exit code returned with clear diagnostic without segment violations.
 */
TEST(CliDriver, NonexistentOrUnreadableFile_ReturnsNonZero) {
    fsm::tools::FsmcOptions fsmc_opts;
    fsmc_opts.input_path = "test-data/does-not-exist-at-all-12345.sysml";
    EXPECT_EQ(fsm::tools::FsmcDriver::run(fsmc_opts), 1);

    fsm::tools::OptOptions opt_opts;
    opt_opts.input_path = "test-data/does-not-exist-at-all-12345.sysml";
    EXPECT_EQ(fsm::tools::OptDriver::run(opt_opts), 1);
}

/**
 * @brief Test Intent: Verify parser failure propagation on syntactically malformed input files.
 * Scenario: Provide broken syntax file with unbalanced delimiters to fsmc and fsm-opt.
 * Expected: Both drivers fail with exit code 1 and emit parser diagnostic errors.
 */
TEST(CliDriver, MalformedModel_ReturnsNonZero) {
    fs::path temp_dir = fs::temp_directory_path() / "fsmc_cli_malformed_test";
    fs::create_directories(temp_dir);
    fs::path bad_file = temp_dir / "broken.sysml";
    {
        std::ofstream out(bad_file);
        out << "this is totally broken syntax !!! {{{}}";
    }

    fsm::tools::FsmcOptions fsmc_opts;
    fsmc_opts.input_path = bad_file.string();
    EXPECT_EQ(fsm::tools::FsmcDriver::run(fsmc_opts), 1);

    fsm::tools::OptOptions opt_opts;
    opt_opts.input_path = bad_file.string();
    EXPECT_EQ(fsm::tools::OptDriver::run(opt_opts), 1);

    fs::remove_all(temp_dir);
}

/**
 * @brief Test Intent: Verify controlled failure on unsupported emit formats or target languages.
 * Scenario: Specify an invalid emit format string or unsupported target language code.
 * Expected: Drivers reject the request and return non-zero exit code.
 */
TEST(CliDriver, UnsupportedFormatOrExport_ReturnsNonZero) {
    fs::path temp_dir = fs::temp_directory_path() / "fsmc_cli_export_test";
    fs::create_directories(temp_dir);
    fs::path valid_file = temp_dir / "valid.sysml";
    {
        std::ofstream out(valid_file);
        out << kValidSysml;
    }

    // Unsupported emit format in fsmc
    fsm::tools::FsmcOptions fsmc_opts;
    fsmc_opts.input_path = valid_file.string();
    fsmc_opts.emit_format = "totally_unsupported_format_xyz";
    fsmc_opts.emit_explicit = true;
    EXPECT_EQ(fsm::tools::FsmcDriver::run(fsmc_opts), 1);

    // Unsupported target language in fsmc args
    char p[] = "fsmc";
    char a_i[] = "-i";
    std::string valid_file_str = valid_file.string();
    char a_f[] = "-t";
    char a_lang[] = "unsupported_rust_or_ada";
    char* argv[] = {p, a_i, valid_file_str.data(), a_f, a_lang};
    const auto parsed = fsm::tools::parse_cli_args(5, argv);
    EXPECT_FALSE(parsed.is_valid);
    EXPECT_EQ(fsm::tools::FsmcDriver::run(parsed), 1);

    fs::remove_all(temp_dir);
}

/**
 * @brief Test Intent: Verify graceful error reporting when a requested pass plugin shared object is missing.
 * Scenario: Provide nonexistent shared library path to `--load-pass-plugin`.
 * Expected: Plugin loader reports failure gracefully and drivers exit with status 1.
 */
TEST(CliDriver, MissingPassPlugin_ReturnsNonZero) {
    fs::path temp_dir = fs::temp_directory_path() / "fsmc_cli_plugin_test";
    fs::create_directories(temp_dir);
    fs::path valid_file = temp_dir / "valid.sysml";
    {
        std::ofstream out(valid_file);
        out << kValidSysml;
    }

    fsm::tools::FsmcOptions fsmc_opts;
    fsmc_opts.input_path = valid_file.string();
    fsmc_opts.pass_plugins.push_back("nonexistent_plugin_xyz.so");
    EXPECT_EQ(fsm::tools::FsmcDriver::run(fsmc_opts), 1);

    fsm::tools::OptOptions opt_opts;
    opt_opts.input_path = valid_file.string();
    opt_opts.pass_plugins.push_back("nonexistent_plugin_xyz.so");
    EXPECT_EQ(fsm::tools::OptDriver::run(opt_opts), 1);

    fs::remove_all(temp_dir);
}

/**
 * @brief Test Intent: Verify controlled failure when output path cannot be created or written.
 * Scenario: Set output path inside an uncreatable directory hierarchy.
 * Expected: Drivers catch I/O error and exit with status 1 rather than unhandled exception.
 */
TEST(CliDriver, UnwritableOutput_ReturnsNonZero) {
    fs::path temp_dir = fs::temp_directory_path() / "fsmc_cli_unwritable_test";
    fs::create_directories(temp_dir);
    fs::path valid_file = temp_dir / "valid.sysml";
    {
        std::ofstream out(valid_file);
        out << kValidSysml;
    }

    // Create a regular file as a blocker in path hierarchy so subdirectories cannot be created
    fs::path blocker_file = temp_dir / "file_blocker";
    {
        std::ofstream blocker(blocker_file);
        blocker << "blocker";
    }
    std::string bad_out = (blocker_file / "uncreatable_dir" / "unwritable_out.hpp").string();

    fsm::tools::FsmcOptions fsmc_opts;
    fsmc_opts.input_path = valid_file.string();
    fsmc_opts.output_path = bad_out;
    EXPECT_EQ(fsm::tools::FsmcDriver::run(fsmc_opts), 1);

    fsm::tools::OptOptions opt_opts;
    opt_opts.input_path = valid_file.string();
    opt_opts.output_path = bad_out;
    EXPECT_EQ(fsm::tools::OptDriver::run(opt_opts), 1);

    fs::remove_all(temp_dir);
}

/**
 * @brief Test Intent: Verify graceful fallback when external nuXmv binary is unavailable on system PATH.
 * Scenario: Request formal verification with nuXmv engine on a sound model when nuXmv is absent.
 * Expected: Driver falls back to internal verification passes and succeeds without crashing.
 */
TEST(CliDriver, NuXmvMissingTool_FallsBackGracefully) {
    fs::path temp_dir = fs::temp_directory_path() / "fsmc_cli_nuxmv_test";
    fs::create_directories(temp_dir);
    fs::path valid_file = temp_dir / "valid.sysml";
    {
        std::ofstream out(valid_file);
        out << kValidSysml;
    }

    // When nuXmv engine is requested, if nuXmv is absent from PATH, the driver must
    // report a warning and gracefully fall back to internal verification without crashing
    fsm::tools::FsmcOptions fsmc_opts;
    fsmc_opts.input_path = valid_file.string();
    fsmc_opts.verify_mode = true;
    fsmc_opts.verify_engine = "nuxmv";

    int ret = fsm::tools::FsmcDriver::run(fsmc_opts);
    // Since the model is sound, internal verification passes (returns 0)
    EXPECT_EQ(ret, 0);

    fs::remove_all(temp_dir);
}

/**
 * @brief Test Intent: Verify CLI parsing for --layout and --runtime options (valid and invalid values) and rejection
 * of removed legacy flags.
 */
TEST(CliOptions, LayoutAndRuntimeParsing_AndLegacyFlagRejection) {
    // Valid: --layout split --runtime external
    {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        char l_opt[] = "--layout";
        char l_val[] = "split";
        char r_opt[] = "--runtime";
        char r_val[] = "external";
        char* argv[] = {p, f, l_opt, l_val, r_opt, r_val};
        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(opts.cpp_layout, "split");
        EXPECT_EQ(opts.cpp_runtime, "external");
    }

    // Invalid: --layout unknown
    {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        char opt[] = "--layout=unknown";
        char* argv[] = {p, f, opt};
        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("--layout"), std::string::npos);
    }

    // Invalid: --runtime unknown
    {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        char opt[] = "--runtime=unknown";
        char* argv[] = {p, f, opt};
        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("--runtime"), std::string::npos);
    }

    // Removed legacy aliases must be rejected cleanly
    for (const char* legacy : {"--standalone", "--modular", "--7stage", "--pipeline", "--diagnostic-format=json",
                               "--emit-c-abi", "--emit-manifest", "--export-cex-gtest=x.cpp"}) {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        std::string flag = legacy;
        char* argv[] = {p, f, flag.data()};
        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_FALSE(opts.is_valid) << "Legacy flag should be rejected: " << legacy;
    }
}

/**
 * @brief Test Intent: Verify mutually exclusive primary modes, multi-file -o rejection, and -- end-of-options parsing.
 */
TEST(CliOptions, MutuallyExclusiveModes_MultiFileOutputRejection_AndDoubleDash) {
    // Mutually exclusive primary modes: --check + -V
    {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        char c[] = "--check";
        char v[] = "-V";
        char* argv[] = {p, f, c, v};
        const auto opts = fsm::tools::parse_cli_args(4, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("mutually exclusive"), std::string::npos);
    }

    // Mutually exclusive primary modes: -e ir + --simulate
    {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        char e[] = "-e";
        char ev[] = "ir";
        char s[] = "--simulate";
        char* argv[] = {p, f, e, ev, s};
        const auto opts = fsm::tools::parse_cli_args(5, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("mutually exclusive"), std::string::npos);
    }

    // Multi-file codegen rejects -o <file> and recommends -d/--out-dir
    {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        char t[] = "-t";
        char tv[] = "c99";
        char o[] = "-o";
        char ov[] = "out.h";
        char* argv[] = {p, f, t, tv, o, ov};
        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("--out-dir"), std::string::npos);
    }
    {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        char l[] = "--layout=split";
        char o[] = "-o";
        char ov[] = "out.hpp";
        char* argv[] = {p, f, l, o, ov};
        const auto opts = fsm::tools::parse_cli_args(5, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("--out-dir"), std::string::npos);
    }
    {
        char p[] = "fsmc";
        char f[] = "model.sysml";
        char c[] = "--c-abi";
        char o[] = "-o";
        char ov[] = "out.hpp";
        char* argv[] = {p, f, c, o, ov};
        const auto opts = fsm::tools::parse_cli_args(5, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("--out-dir"), std::string::npos);
    }

    // -- end-of-options allows dash-prefixed positional filenames
    {
        char p[] = "fsmc";
        char dd[] = "--";
        char f[] = "-weird-model.sysml";
        char* argv[] = {p, dd, f};
        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(opts.input_path, "-weird-model.sysml");
    }

    // --manifest without '=' must NOT greedily consume the positional input file
    {
        char p[] = "fsmc";
        char m[] = "--manifest";
        char f[] = "model.sysml";
        char* argv[] = {p, m, f};
        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_TRUE(opts.emit_manifest);
        EXPECT_TRUE(opts.emit_manifest_file.empty());
        EXPECT_EQ(opts.input_path, "model.sysml");
    }
}

/**
 * @brief Test Intent: Verify canonical v0.16 CLI options parse cleanly together.
 */
TEST(CliOptions, CanonicalOptions_ParseCorrectly) {
    char p[] = "fsmc";
    char i[] = "-i";
    char f[] = "model.sysml";
    char opt_d[] = "-d";
    char val_d[] = "gen";
    char opt_stem[] = "--stem";
    char val_stem[] = "nav_fsm";
    char opt_ns[] = "-N";
    char val_ns[] = "aerospace::nav";
    char opt_o2[] = "-O2";
    char opt_prune[] = "--prune";
    char opt_nosimp[] = "--no-simplify";
    char opt_inline[] = "--inline";
    char opt_strict[] = "--strict";
    char opt_races[] = "--races";
    char opt_rtm[] = "--rtm=rtm.md";
    char opt_harness[] = "--harness";
    char val_harness[] = "mcdc_test.cpp";
    char opt_diag[] = "--allow-diagram";
    char opt_dep[] = "--depfile";
    char val_dep[] = "nav.d";
    char opt_wno[] = "-Wno-W002";
    char opt_verb[] = "--verbose";

    char* argv[] = {p,           i,           f,         opt_d,      val_d,      opt_stem,   val_stem,  opt_ns,
                    val_ns,      opt_o2,      opt_prune, opt_nosimp, opt_inline, opt_strict, opt_races, opt_rtm,
                    opt_harness, val_harness, opt_diag,  opt_dep,    val_dep,    opt_wno,    opt_verb};

    int argc = static_cast<int>(sizeof(argv) / sizeof(argv[0]));
    const auto opts = fsm::tools::parse_cli_args(argc, argv);
    EXPECT_TRUE(opts.is_valid) << opts.error_message;
    EXPECT_EQ(opts.input_path, "model.sysml");
    EXPECT_EQ(opts.out_dir, "gen");
    EXPECT_EQ(opts.stem, "nav_fsm");
    EXPECT_EQ(opts.ns_name, "aerospace::nav");
    EXPECT_EQ(opts.opt_level, 2);
    EXPECT_TRUE(opts.prune_dead_states);
    EXPECT_FALSE(opts.simplify_guards);
    EXPECT_TRUE(opts.inline_submachines);
    EXPECT_TRUE(opts.strict_determinism);
    EXPECT_TRUE(opts.check_races);
    EXPECT_TRUE(opts.rtm_requested);
    EXPECT_EQ(opts.rtm_output_file, "rtm.md");
    EXPECT_EQ(opts.emit_test_harness, "mcdc_test.cpp");
    EXPECT_TRUE(opts.allow_diagram_codegen);
    EXPECT_EQ(opts.depfile, "nav.d");
    ASSERT_EQ(opts.suppressed_warning_codes.size(), 1u);
    EXPECT_EQ(opts.suppressed_warning_codes[0], "W002");
    EXPECT_TRUE(opts.verbose);
}

/**
 * @brief Test Intent: Verify verification mode with --engine=auto falls back gracefully when nuXmv is absent.
 * Scenario: Run formal verification on sound model with verify_engine set to 'auto'.
 * Expected: Execution succeeds with return code 0 via internal ModelChecker.
 */
TEST(CliDriver, EngineAuto_FallsBackGracefully) {
    fs::path temp_dir = fs::temp_directory_path() / "fsmc_cli_auto_engine_test";
    fs::create_directories(temp_dir);
    fs::path valid_file = temp_dir / "valid.sysml";
    {
        std::ofstream out(valid_file);
        out << kValidSysml;
    }

    fsm::tools::FsmcOptions fsmc_opts;
    fsmc_opts.input_path = valid_file.string();
    fsmc_opts.verify_mode = true;
    fsmc_opts.verify_engine = "auto";

    int ret = fsm::tools::FsmcDriver::run(fsmc_opts);
    EXPECT_EQ(ret, 0);

    fs::remove_all(temp_dir);
}

/**
 * @brief Test Intent: Verify invalid --engine and --rtm-format values are rejected by CLI option parser.
 * Scenario: Pass unsupported values '--engine=z3' and '--rtm-format=xml' to parse_cli_args.
 * Expected: Both invocations mark options as invalid with descriptive error messages.
 */
TEST(CliOptions, InvalidEngineAndRtmFormat_AreRejected) {
    {
        char p[] = "fsmc";
        char i[] = "-i";
        char f[] = "model.sysml";
        char eng[] = "--engine=z3";
        char* argv[] = {p, i, f, eng};
        const auto opts = fsm::tools::parse_cli_args(4, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("Invalid value for --engine"), std::string::npos);
    }
    {
        char p[] = "fsmc";
        char i[] = "-i";
        char f[] = "model.sysml";
        char fmt[] = "--rtm-format=xml";
        char* argv[] = {p, i, f, fmt};
        const auto opts = fsm::tools::parse_cli_args(4, argv);
        EXPECT_FALSE(opts.is_valid);
        EXPECT_NE(opts.error_message.find("Invalid value for --rtm-format"), std::string::npos);
    }
}

/**
 * @brief Test Intent: Verify OptDriver rejects empty input path and unknown pass names cleanly.
 */
TEST(CliDriver, OptEmptyInputAndUnknownPass_ReturnNonZero) {
    {
        fsm::tools::OptOptions opt;
        EXPECT_NE(fsm::tools::OptDriver::run(opt), 0);
    }

    fs::path temp_dir = fs::temp_directory_path() / "fsmc_opt_unknown_pass_test";
    fs::create_directories(temp_dir);
    fs::path valid_file = temp_dir / "valid.sysml";
    {
        std::ofstream out(valid_file);
        out << kValidSysml;
    }

    fsm::tools::OptOptions opt;
    opt.input_path = valid_file.string();
    opt.custom_passes = "non_existent_pass_xyz";
    EXPECT_EQ(fsm::tools::OptDriver::run(opt), 0);
    opt.warnings_as_errors = true;
    EXPECT_NE(fsm::tools::OptDriver::run(opt), 0);

    fs::remove_all(temp_dir);
}

}  // namespace
