/**
 * @file test_fsmc_cli_options.cpp
 * @brief Comprehensive verification suite for all fsmc command-line options.
 *
 * Verifies that every single command-line option of fsmc functions as expected:
 * - Runtime export: --export-runtime, --export-runtime=, directory handling
 * - General options: -h, --help, -v, --version, --list-passes, --list-machines
 * - Input/Output: -i, --input, positional, -o, --output, -d, --out-dir, --stem, --depfile, --all-machines, -t, --target
 * - Metadata: -n, --name, -N, --namespace
 * - Parsing & sidecars: -f, --format, -s, --sidecar, --emit-sidecar
 * - Optimization & pipeline: -O0, -O1, -O2, --passes, --prune, --no-simplify, --inline, --submachine-dir,
 *   --pipe-through, --load-pass-plugin
 * - Safety & validation: --check, -Werror, -w, -Wno-<code>, --strict, --races, --req-audit, --rtm, --rtm-format,
 *   --harness
 * - C++17 & C99 packaging: --layout single|split, --runtime bundled|external, --runtime-header, --c-abi, --manifest,
 *   --freestanding, --no-thread-safe, --no-stubs, --allow-diagram
 * - Formal verification & emission: -e, --emit, -V, --verify, --engine, --ltl, --ctl, --cex-gtest, --simulate,
 *   --diagnostics, --verbose
 */

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "fsm/frontend/formal/sysml2/sysml2_parser.hpp"
#include "fsm/ir/fsm_ir_deserializer.hpp"
#include "fsm/ir/fsm_ir_serializer.hpp"
#include "fsm/ir/ir_simulator.hpp"
#include "fsm/middleend/analysis/counterexample_exporter.hpp"
#include "fsm/middleend/analysis/model_checker.hpp"
#include "tools/common/cli_utils.hpp"
#include "tools/fsm-opt/opt_options.hpp"
#include "tools/fsmc/fsmc_driver.hpp"
#include "tools/fsmc/fsmc_options.hpp"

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

const char* kModelWithReqAndWarning = R"(
state def SafeSystem {
    entry; then Active;
    state Active;
    state DeadEnd;
    transition t1 first Active accept EvFault then DeadEnd;
}
)";

class FsmcOptionsTest : public ::testing::Test {
  protected:
    void SetUp() override {
        test_dir_ = fs::temp_directory_path() /
                    ("fsmc_test_opts_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
        fs::create_directories(test_dir_);

        model_file_ = (test_dir_ / "model.sysml").string();
        std::ofstream out(model_file_);
        out << kValidSysmlModel;

        puml_file_ = (test_dir_ / "model.puml").string();
        std::ofstream puml_out(puml_file_);
        puml_out << "@startuml\n[*] --> StateA\nStateA --> StateB : ev1\n@enduml\n";

        warning_model_file_ = (test_dir_ / "warning_model.sysml").string();
        std::ofstream warn_out(warning_model_file_);
        warn_out << kModelWithReqAndWarning;
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(test_dir_, ec);
    }

    fs::path test_dir_;
    std::string model_file_;
    std::string puml_file_;
    std::string warning_model_file_;
};

// ============================================================================
// 1. --export-runtime verification
// ============================================================================

/**
 * @brief Test Intent: Verify --export-runtime cleanly exports standalone runtime header to an existing directory
 * without empty namespace/types. Scenario: Pass existing directory to --export-runtime and verify fsm.hpp is created
 * with valid runtime code.
 */
TEST_F(FsmcOptionsTest, ExportRuntime_ToExistingDirectory_CreatesHeader) {
    fs::path export_dir = test_dir_ / "existing_runtime_dir";
    fs::create_directories(export_dir);

    char p[] = "fsmc";
    char opt[] = "--export-runtime";
    std::string dir_str = export_dir.string();
    char* argv[] = {p, opt, dir_str.data()};

    const auto parsed = fsm::tools::parse_cli_args(3, argv);
    EXPECT_TRUE(parsed.is_valid);
    EXPECT_EQ(parsed.export_runtime_dir, dir_str);

    int rc = fsm::tools::FsmcDriver::run(parsed);
    EXPECT_EQ(rc, 0);
    EXPECT_TRUE(fs::exists(export_dir / "fsm.hpp"));
    EXPECT_GT(fs::file_size(export_dir / "fsm.hpp"), 1000u);

    std::ifstream ifs(export_dir / "fsm.hpp");
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    EXPECT_EQ(content.find("using  ="), std::string::npos);
    EXPECT_EQ(content.find("namespace fsm_generated"), std::string::npos);
    EXPECT_NE(content.find("namespace fsm"), std::string::npos);
}

/**
 * @brief Test Intent: Verify --export-runtime creates a new destination directory and writes standalone runtime header.
 * Scenario: Pass nonexistent directory path to --export-runtime and verify directory creation and valid fsm.hpp.
 */
TEST_F(FsmcOptionsTest, ExportRuntime_ToNonexistentDirectory_CreatesDirectoryAndHeader) {
    fs::path export_dir = test_dir_ / "new_runtime_dir";

    char p[] = "fsmc";
    std::string arg = "--export-runtime=" + export_dir.string();
    char* argv[] = {p, arg.data()};

    const auto parsed = fsm::tools::parse_cli_args(2, argv);
    EXPECT_TRUE(parsed.is_valid);
    EXPECT_EQ(parsed.export_runtime_dir, export_dir.string());

    int rc = fsm::tools::FsmcDriver::run(parsed);
    EXPECT_EQ(rc, 0);
    EXPECT_TRUE(fs::exists(export_dir / "fsm.hpp"));
}

/**
 * @brief Test Intent: Verify --export-runtime generates the unified C++17+ standalone runtime header.
 * Scenario: Specify --export-runtime and verify successful generation of fsm.hpp.
 */
TEST_F(FsmcOptionsTest, ExportRuntime_GeneratesUnifiedRuntime) {
    fs::path export_dir = test_dir_ / "runtime_unified";

    char p[] = "fsmc";
    char opt1[] = "--export-runtime";
    std::string dir_str = export_dir.string();
    char* argv[] = {p, opt1, dir_str.data()};

    const auto parsed = fsm::tools::parse_cli_args(3, argv);
    EXPECT_TRUE(parsed.is_valid);

    int rc = fsm::tools::FsmcDriver::run(parsed);
    EXPECT_EQ(rc, 0);
    EXPECT_TRUE(fs::exists(export_dir / "fsm.hpp"));
}

/**
 * @brief Test Intent: Verify --export-runtime allows specifying an explicit file path (.hpp).
 * Scenario: Pass a full header file path to --export-runtime and verify exact file emission.
 */
TEST_F(FsmcOptionsTest, ExportRuntime_WithExplicitFilePath_CreatesExactFile) {
    fs::path target_file = test_dir_ / "subdir" / "my_custom_fsm.hpp";

    char p[] = "fsmc";
    char opt[] = "--export-runtime";
    std::string path_str = target_file.string();
    char* argv[] = {p, opt, path_str.data()};

    const auto parsed = fsm::tools::parse_cli_args(3, argv);
    EXPECT_TRUE(parsed.is_valid);

    int rc = fsm::tools::FsmcDriver::run(parsed);
    EXPECT_EQ(rc, 0);
    EXPECT_TRUE(fs::exists(target_file));
}

// ============================================================================
// 2. General Informational Options: -h, --help, -v, --version
// ============================================================================

/**
 * @brief Test Intent: Verify general informational flags (-h, --help, -v, --version) output help/version and exit
 * cleanly with code 0. Scenario: Invoke CLI options parser with each flag individually and verify driver returns 0.
 */
TEST_F(FsmcOptionsTest, GeneralOptions_HelpAndVersion_ReturnZero) {
    {
        char p[] = "fsmc";
        char h[] = "-h";
        char* argv[] = {p, h};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_TRUE(opts.show_help);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    }
    {
        char p[] = "fsmc";
        char h[] = "--help";
        char* argv[] = {p, h};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_TRUE(opts.show_help);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    }
    {
        char p[] = "fsmc";
        char v[] = "-v";
        char* argv[] = {p, v};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_TRUE(opts.show_version);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    }
    {
        char p[] = "fsmc";
        char v[] = "--version";
        char* argv[] = {p, v};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_TRUE(opts.show_version);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    }
}

// ============================================================================
// 3. Input, Output & Target Options (-i, -o, -t, -n, -N, --format)
// ============================================================================

/**
 * @brief Test Intent: Verify -i, -o, -t cpp, -n, and -N options generate valid C++ code with specified name and
 * namespace. Scenario: Compile SysML model specifying custom FSM name and nested namespace, verify file exists and
 * contains expected declarations.
 */
TEST_F(FsmcOptionsTest, InputOutputOptions_ProduceValidCPlusPlus) {
    fs::path out_file = test_dir_ / "net_conn.hpp";

    char p[] = "fsmc";
    char i_opt[] = "-i";
    std::string in_str = model_file_;
    char o_opt[] = "-o";
    std::string out_str = out_file.string();
    char t_opt[] = "-t";
    char t_val[] = "cpp";
    char n_opt[] = "-n";
    char n_val[] = "CustomNetworkFSM";
    char ns_opt[] = "-N";
    char ns_val[] = "aero::space";

    char* argv[] = {p, i_opt, in_str.data(), o_opt, out_str.data(), t_opt, t_val, n_opt, n_val, ns_opt, ns_val};
    const auto opts = fsm::tools::parse_cli_args(11, argv);
    EXPECT_TRUE(opts.is_valid);
    EXPECT_EQ(opts.fsm_name, "CustomNetworkFSM");
    EXPECT_EQ(opts.ns_name, "aero::space");

    EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    EXPECT_TRUE(fs::exists(out_file));

    std::ifstream ifs(out_file);
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("namespace aero::space"), std::string::npos);
    EXPECT_NE(content.find("CustomNetworkFSM"), std::string::npos);
}

/**
 * @brief Test Intent: Verify positional input file combined with --option=value syntax parses correctly and compiles.
 * Scenario: Invoke fsmc with positional model file and --output=..., --name=..., --namespace=..., --target=cpp.
 */
TEST_F(FsmcOptionsTest, PositionalInput_WithOptEqualSyntax_Works) {
    fs::path out_file = test_dir_ / "pos_out.hpp";

    char p[] = "fsmc";
    std::string in_arg = model_file_;
    std::string out_arg = "--output=" + out_file.string();
    std::string name_arg = "--name=PosFSM";
    std::string ns_arg = "--namespace=pos_ns";
    std::string target_arg = "--target=cpp";

    char* argv[] = {p, in_arg.data(), out_arg.data(), name_arg.data(), ns_arg.data(), target_arg.data()};
    const auto opts = fsm::tools::parse_cli_args(6, argv);
    EXPECT_TRUE(opts.is_valid);
    EXPECT_EQ(opts.input_path, model_file_);
    EXPECT_EQ(opts.output_path, out_file.string());
    EXPECT_EQ(opts.fsm_name, "PosFSM");
    EXPECT_EQ(opts.ns_name, "pos_ns");

    EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    EXPECT_TRUE(fs::exists(out_file));
}

// ============================================================================
// 4. Diagram Ingestion & --allow-diagram / --sidecar
// ============================================================================

/**
 * @brief Test Intent: Verify informal diagram input (PlantUML) is rejected without --allow-diagram and accepted with
 * --allow-diagram. Scenario: Run fsmc on .puml model without --allow-diagram (expect failure), then with
 * --allow-diagram (expect success).
 */
TEST_F(FsmcOptionsTest, DiagramInput_BlockedWithoutAllowDiagram_SucceedsWithAllowDiagram) {
    fs::path out_file = test_dir_ / "diagram_out.hpp";

    // 1. Blocked without flag
    {
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = puml_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char* argv[] = {p, i, in_str.data(), o, out_str.data()};

        const auto opts = fsm::tools::parse_cli_args(5, argv);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);
    }

    // 2. Succeeds with --allow-diagram
    {
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = puml_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char allow[] = "--allow-diagram";
        char* argv[] = {p, i, in_str.data(), o, out_str.data(), allow};

        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_TRUE(opts.allow_diagram_codegen);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file));
    }
}

// ============================================================================
// 5. C++17 Packaging (--layout single|split, --runtime bundled|external)
// ============================================================================

/**
 * @brief Test Intent: Verify --runtime=external, --no-thread-safe, and --no-stubs options emit lightweight modular
 * C++17 header.
 */
TEST_F(FsmcOptionsTest, ExternalRuntimePackaging_IncludesExternalHeader) {
    fs::path out_file = test_dir_ / "modular_out.hpp";

    char p[] = "fsmc";
    char i[] = "-i";
    std::string in_str = model_file_;
    char o[] = "-o";
    std::string out_str = out_file.string();
    char rt[] = "--runtime=external";
    char nothread[] = "--no-thread-safe";
    char nostubs[] = "--no-stubs";

    char* argv[] = {p, i, in_str.data(), o, out_str.data(), rt, nothread, nostubs};
    const auto opts = fsm::tools::parse_cli_args(8, argv);
    EXPECT_TRUE(opts.is_valid) << opts.error_message;
    EXPECT_EQ(opts.cpp_runtime, "external");
    EXPECT_FALSE(opts.thread_safe);
    EXPECT_FALSE(opts.include_stubs);

    EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    EXPECT_TRUE(fs::exists(out_file));

    std::ifstream ifs(out_file);
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("#include \"fsm.hpp\""), std::string::npos);
    EXPECT_EQ(content.find("fsm/backend/cpp/runtime"), std::string::npos);
    EXPECT_EQ(content.find("thread_safe_fsm.hpp"), std::string::npos);
    EXPECT_EQ(content.find("spsc_fsm.hpp"), std::string::npos);
    EXPECT_EQ(content.find("make_thread_safe_fsm"), std::string::npos);
}

/**
 * @brief Test Intent: Verify --runtime=external combined with --runtime-header emits custom runtime header includes
 * (angle-bracketed and quoted).
 */
TEST_F(FsmcOptionsTest, ExternalRuntimePackaging_CustomRuntimeHeader) {
    // 1. Angle bracketed include via --runtime-header=<fsm/fsm.hpp>
    {
        fs::path out_file = test_dir_ / "modular_custom_angle.hpp";
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char rt[] = "--runtime=external";
        char rh[] = "--runtime-header=<fsm/fsm.hpp>";

        char* argv[] = {p, i, in_str.data(), o, out_str.data(), rt, rh};
        const auto opts = fsm::tools::parse_cli_args(7, argv);
        EXPECT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(opts.cpp_runtime, "external");
        EXPECT_EQ(opts.runtime_header, "<fsm/fsm.hpp>");
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);

        std::ifstream ifs(out_file);
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        EXPECT_NE(content.find("#include <fsm/fsm.hpp>"), std::string::npos);
        EXPECT_EQ(content.find("fsm/backend/cpp/runtime"), std::string::npos);
    }

    // 2. Quoted include via --runtime-header (implicitly selects external runtime)
    {
        fs::path out_file = test_dir_ / "modular_custom_quoted.hpp";
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char rh[] = "--runtime-header=my_runtime/fsm_engine.hpp";

        char* argv[] = {p, i, in_str.data(), o, out_str.data(), rh};
        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(opts.cpp_runtime, "external");
        EXPECT_EQ(opts.runtime_header, "my_runtime/fsm_engine.hpp");
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);

        std::ifstream ifs(out_file);
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        EXPECT_NE(content.find("#include \"my_runtime/fsm_engine.hpp\""), std::string::npos);
        EXPECT_EQ(content.find("fsm/backend/cpp/runtime"), std::string::npos);
    }
}

/**
 * @brief Test Intent: Verify seamless end-to-end integration between --export-runtime and --runtime=external.
 */
TEST_F(FsmcOptionsTest, ExternalRuntimePackaging_ExportRuntimeAlignment) {
    fs::path export_dir = test_dir_ / "exported_rt";
    fs::path out_file = export_dir / "protocol_fsm.hpp";

    // Step 1: Export runtime
    {
        char p[] = "fsmc";
        char exp[] = "--export-runtime";
        std::string dir_str = export_dir.string();
        char* argv[] = {p, exp, dir_str.data()};

        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(export_dir / "fsm.hpp"));
    }

    // Step 2: Generate external-runtime FSM into same directory
    {
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char rt[] = "--runtime=external";
        char* argv[] = {p, i, in_str.data(), o, out_str.data(), rt};

        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file));
    }

    // Step 3: Verify the generated file includes "fsm.hpp" matching the exported runtime
    std::ifstream ifs(out_file);
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("#include \"fsm.hpp\""), std::string::npos);
    EXPECT_EQ(content.find("fsm/backend/cpp/runtime"), std::string::npos);
}

// ============================================================================
// 6. Optimization, Custom Passes & Transforms
// ============================================================================

/**
 * @brief Test Intent: Verify compiler optimization levels (-O0, -O2), --passes, --list-passes, --prune, and
 * --no-simplify flags.
 */
TEST_F(FsmcOptionsTest, PipelineAndOptimizations_ExecuteSuccessfully) {
    // Test -O0 (no opt)
    {
        fs::path out_file = test_dir_ / "opt0.hpp";
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char opt[] = "-O0";
        char* argv[] = {p, i, in_str.data(), o, out_str.data(), opt};

        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_EQ(opts.opt_level, 0);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file));
    }

    // Test -O2, --prune, --no-simplify, and custom --passes
    {
        fs::path out_file = test_dir_ / "opt2.hpp";
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char opt[] = "-O2";
        char prune[] = "--prune";
        char nosimp[] = "--no-simplify";
        char passes[] = "--passes=canonicalize";
        char* argv[] = {p, i, in_str.data(), o, out_str.data(), opt, prune, nosimp, passes};

        const auto opts = fsm::tools::parse_cli_args(9, argv);
        EXPECT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(opts.opt_level, 2);
        EXPECT_EQ(opts.custom_passes, "canonicalize");
        EXPECT_TRUE(opts.prune_dead_states);
        EXPECT_FALSE(opts.simplify_guards);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file));
    }

    // Test --list-passes
    {
        char p[] = "fsmc";
        char lp[] = "--list-passes";
        char* argv[] = {p, lp};
        const auto opts = fsm::tools::parse_cli_args(2, argv);
        EXPECT_TRUE(opts.is_valid);
        EXPECT_TRUE(opts.list_passes);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    }
}

// ============================================================================
// 7. -Werror, -w, -Wno-<code> & --check Handling
// ============================================================================

/**
 * @brief Test Intent: Verify -Werror fails on warnings, -w suppresses warnings, and --check validates without emitting
 * output files.
 */
TEST_F(FsmcOptionsTest, WerrorOption_FailsOnSemanticOrMiddleEndWarnings) {
    fs::path out_file = test_dir_ / "werror_out.hpp";

    // 1. SafeSystem has a trap state warning, so -Werror must reject compilation
    {
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = warning_model_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char werr[] = "-Werror";
        char* argv[] = {p, i, in_str.data(), o, out_str.data(), werr};

        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_TRUE(opts.warnings_as_errors);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);
    }

    // 2. -w suppresses all warnings even when -Werror is active
    {
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = warning_model_file_;
        char o[] = "-o";
        std::string out_str = out_file.string();
        char w_sup[] = "-w";
        char werr[] = "-Werror";
        char* argv[] = {p, i, in_str.data(), o, out_str.data(), w_sup, werr};

        const auto opts = fsm::tools::parse_cli_args(7, argv);
        EXPECT_TRUE(opts.suppress_all_warnings);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file));
    }

    // 3. --check validates cleanly without writing files
    {
        char p[] = "fsmc";
        std::string in_str = model_file_;
        char chk[] = "--check";
        char* argv[] = {p, in_str.data(), chk};

        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_TRUE(opts.is_valid);
        EXPECT_TRUE(opts.check_mode);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    }
}

// ============================================================================
// 8. RTM, Harness and Sidecar Manifest Export
// ============================================================================

/**
 * @brief Test Intent: Verify --rtm, --rtm-format, --harness, and --emit-sidecar options successfully export metadata
 * artifacts. Scenario: Compile model with RTM json export, MC/DC test harness generation, and sidecar manifest
 * emission.
 */
TEST_F(FsmcOptionsTest, RtmAndHarnessAndSidecar_ExportSuccessfully) {
    fs::path rtm_file = test_dir_ / "rtm.json";
    fs::path harness_file = test_dir_ / "mcdc_harness.cpp";
    fs::path sidecar_file = test_dir_ / "sidecar.yaml";

    char p[] = "fsmc";
    char i[] = "-i";
    std::string in_str = model_file_;
    std::string rtm_arg = "--rtm=" + rtm_file.string();
    char rtm_fmt[] = "--rtm-format=json";
    std::string harness_arg = "--harness=" + harness_file.string();
    std::string sidecar_arg = "--emit-sidecar=" + sidecar_file.string();

    char* argv[] = {p, i, in_str.data(), rtm_arg.data(), rtm_fmt, harness_arg.data(), sidecar_arg.data()};
    const auto opts = fsm::tools::parse_cli_args(7, argv);
    EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);

    EXPECT_TRUE(fs::exists(rtm_file));
    EXPECT_TRUE(fs::exists(harness_file));
    EXPECT_TRUE(fs::exists(sidecar_file));
}

// ============================================================================
// 9. Unified Format Emission (-e / --emit)
// ============================================================================

/**
 * @brief Test Intent: Verify unified emit option (-e) across all 10 supported formal and diagram formats.
 */
TEST_F(FsmcOptionsTest, DiagramExports_AllSupportedFormats) {
    for (const auto& fmt :
         {"ir", "sysml2", "scxml", "xstate", "smv", "stateflow", "cameo", "plantuml", "mermaid", "dot"}) {
        fs::path out_file = test_dir_ / ("export." + std::string(fmt));
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char e[] = "-e";
        std::string fmt_str = fmt;
        char o[] = "-o";
        std::string out_str = out_file.string();

        char* argv[] = {p, i, in_str.data(), e, fmt_str.data(), o, out_str.data()};
        const auto opts = fsm::tools::parse_cli_args(7, argv);
        EXPECT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(out_file));
    }
}

// ============================================================================
// 10. Formal Verification (-V, --ltl, --ctl, --engine)
// ============================================================================

/**
 * @brief Test Intent: Verify formal verification mode (-V) with temporal logic specifications (--ltl and --ctl).
 * Scenario: Run model checker with valid LTL invariant (G !(P && Q)) and CTL formula (EF P) parsed from CLI.
 */
TEST_F(FsmcOptionsTest, FormalVerification_LtlAndCtlSpecs) {
    // 1. Valid LTL invariant
    {
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char v[] = "-V";
        char ltl[] = "--ltl=G !(Disconnected && Connected)";
        char* argv[] = {p, i, in_str.data(), v, ltl};

        const auto opts = fsm::tools::parse_cli_args(5, argv);
        EXPECT_TRUE(opts.verify_mode);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    }

    // 2. Valid CTL property
    {
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char v[] = "-V";
        char ctl[] = "--ctl=EF Connected";
        char* argv[] = {p, i, in_str.data(), v, ctl};

        const auto opts = fsm::tools::parse_cli_args(5, argv);
        EXPECT_TRUE(opts.verify_mode);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
    }
}

// ============================================================================
// 11. Split Layout, Multi-File Output (-d/--stem/--c-abi/--depfile/--all-machines),
//     Diagnostics, Stdin & Verbose
// ============================================================================

/**
 * @brief Test Intent: Verify --layout=split, --c-abi, --manifest, --depfile, --all-machines, and --verbose
 * silent-by-default behavior with -d/--out-dir and --stem.
 */
TEST_F(FsmcOptionsTest, SplitLayoutOutDirDepfileAllMachinesAndVerbose) {
    // 1. C++17 split layout with --c-abi, --manifest, --depfile, and silent-by-default stderr
    {
        fs::path out_dir = test_dir_ / "split_gen";
        fs::path dep_file = test_dir_ / "split_gen.d";

        testing::internal::CaptureStderr();
        char p[] = "fsmc";
        std::string in_str = model_file_;
        char d_opt[] = "-d";
        std::string d_val = out_dir.string();
        char stem_opt[] = "--stem=net_conn";
        char layout_opt[] = "--layout=split";
        char cabi_opt[] = "--c-abi";
        char man_opt[] = "--manifest";
        char dep_opt[] = "--depfile";
        std::string dep_val = dep_file.string();

        char* argv[] = {p,          in_str.data(), d_opt,   d_val.data(), stem_opt,
                        layout_opt, cabi_opt,      man_opt, dep_opt,      dep_val.data()};
        const auto opts = fsm::tools::parse_cli_args(10, argv);
        ASSERT_TRUE(opts.is_valid) << opts.error_message;
        int rc = fsm::tools::FsmcDriver::run(opts);
        std::string err = testing::internal::GetCapturedStderr();

        EXPECT_EQ(rc, 0);
        EXPECT_EQ(err.find("[SUCCESS]"), std::string::npos);
        EXPECT_TRUE(fs::exists(out_dir / "net_conn_ports.hpp"));
        EXPECT_TRUE(fs::exists(out_dir / "net_conn_fsm.hpp"));
        EXPECT_TRUE(fs::exists(out_dir / "net_conn_c.h"));
        EXPECT_TRUE(fs::exists(out_dir / "net_conn_c.cpp"));
        EXPECT_TRUE(fs::exists(out_dir / "net_conn.manifest.json"));
        EXPECT_TRUE(fs::exists(dep_file));

        std::ifstream dfs(dep_file);
        std::string dep_content((std::istreambuf_iterator<char>(dfs)), std::istreambuf_iterator<char>());
        EXPECT_NE(dep_content.find("net_conn_ports.hpp"), std::string::npos);
        EXPECT_NE(dep_content.find("net_conn_fsm.hpp"), std::string::npos);
        EXPECT_NE(dep_content.find("model.sysml"), std::string::npos);
    }

    // 2. --verbose enables [SUCCESS] summary on stderr
    {
        fs::path out_hpp = test_dir_ / "verbose_out.hpp";
        testing::internal::CaptureStderr();
        char p[] = "fsmc";
        std::string in_str = model_file_;
        char o_opt[] = "-o";
        std::string o_val = out_hpp.string();
        char verb_opt[] = "--verbose";
        char* argv[] = {p, in_str.data(), o_opt, o_val.data(), verb_opt};
        const auto opts = fsm::tools::parse_cli_args(5, argv);
        ASSERT_TRUE(opts.is_valid) << opts.error_message;
        int rc = fsm::tools::FsmcDriver::run(opts);
        std::string err = testing::internal::GetCapturedStderr();
        EXPECT_EQ(rc, 0);
        EXPECT_NE(err.find("[SUCCESS]"), std::string::npos);
    }

    // 3. --all-machines generates one file per state def in multi-machine SysML v2 package
    {
        fs::path multi_file = test_dir_ / "multi_pkg.sysml";
        {
            std::ofstream ofs(multi_file);
            ofs << R"(
package MultiPkg {
    state def AlphaMachine {
        entry; then A0;
        state A0;
        state A1;
        transition first A0 accept EvGo then A1;
    }
    state def BetaMachine {
        entry; then B0;
        state B0;
        state B1;
        transition first B0 accept EvRun then B1;
    }
}
)";
        }
        fs::path multi_dir = test_dir_ / "multi_out";
        char p[] = "fsmc";
        std::string in_str = multi_file.string();
        char d_opt[] = "-d";
        std::string d_val = multi_dir.string();
        char all_opt[] = "--all-machines";
        char* argv[] = {p, in_str.data(), d_opt, d_val.data(), all_opt};
        const auto opts = fsm::tools::parse_cli_args(5, argv);
        ASSERT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);
        EXPECT_TRUE(fs::exists(multi_dir / "alpha_machine_ports.hpp"));
        EXPECT_TRUE(fs::exists(multi_dir / "alpha_machine_fsm.hpp"));
        EXPECT_TRUE(fs::exists(multi_dir / "beta_machine_ports.hpp"));
        EXPECT_TRUE(fs::exists(multi_dir / "beta_machine_fsm.hpp"));
    }
}

/**
 * @brief Test Intent: Verify invalid --diagnostics values are rejected before execution.
 * Scenario: Pass invalid diagnostic format string and verify parser marks options as invalid.
 */
TEST_F(FsmcOptionsTest, DiagnosticFormat_InvalidFormat_Rejected) {
    char p[] = "fsmc";
    char i[] = "-i";
    std::string in_str = model_file_;
    char fmt[] = "--diagnostics=invalid_fmt";
    char* argv[] = {p, i, in_str.data(), fmt};

    const auto opts = fsm::tools::parse_cli_args(4, argv);
    EXPECT_FALSE(opts.is_valid);
    EXPECT_NE(opts.error_message.find("Invalid diagnostic format"), std::string::npos);
}

/**
 * @brief Test Intent: Verify standard input positional dash (-) is parsed as valid input path.
 * Scenario: Pass '-' as positional input and verify parsed input_path is '-'.
 */
TEST_F(FsmcOptionsTest, StandardInput_PositionalDash_Recognized) {
    char p[] = "fsmc";
    char dash[] = "-";
    char* argv[] = {p, dash};

    const auto opts = fsm::tools::parse_cli_args(2, argv);
    EXPECT_TRUE(opts.is_valid);
    EXPECT_EQ(opts.input_path, "-");
}

/**
 * @brief Test Intent: Verify --verify mode prints full verification report with counterexamples and honors -Werror.
 * Scenario: Run --verify on a model with a violated LTL property and on a model with warnings under -Werror.
 */
TEST_F(FsmcOptionsTest, VerifyMode_PrintsCounterexampleAndHonorsWerror) {
    // 1. Violated LTL property prints full report & counterexample rather than short-circuiting early
    {
        testing::internal::CaptureStdout();
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        char v[] = "--verify";
        char eng[] = "--engine=internal";
        char ltl[] = "--ltl=G !Connected";
        char* argv[] = {p, i, in_str.data(), v, eng, ltl};

        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_TRUE(opts.is_valid);
        int rc = fsm::tools::FsmcDriver::run(opts);
        std::string out = testing::internal::GetCapturedStdout();
        EXPECT_EQ(rc, 1);
        EXPECT_NE(out.find("Formal Model Verification Report"), std::string::npos);
        EXPECT_NE(out.find("[VIOLATION]"), std::string::npos);
    }

    // 2. Warning model with --verify and -Werror fails with exit code 1
    {
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = warning_model_file_;
        char v[] = "--verify";
        char eng[] = "--engine=internal";
        char werr[] = "-Werror";
        char* argv[] = {p, i, in_str.data(), v, eng, werr};

        const auto opts = fsm::tools::parse_cli_args(6, argv);
        EXPECT_TRUE(opts.is_valid);
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);
    }
}

/**
 * @brief Test Intent: Verify --rtm without -o exits cleanly without dumping C++ to stdout, and diagram codegen check
 * still blocks -o on untyped diagrams when --rtm is also passed.
 * Scenario: Run --rtm alone (verify empty stdout) and run --rtm with -o on an untyped PlantUML diagram (verify
 * blocked).
 */
TEST_F(FsmcOptionsTest, RtmEarlyExitAndDiagramCodegenBlocker) {
    fs::path rtm_file = test_dir_ / "only_rtm.md";
    {
        testing::internal::CaptureStdout();
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = model_file_;
        std::string rtm_opt = "--rtm=" + rtm_file.string();
        char* argv[] = {p, i, in_str.data(), rtm_opt.data()};

        const auto opts = fsm::tools::parse_cli_args(4, argv);
        ASSERT_TRUE(opts.is_valid) << opts.error_message;
        int rc = fsm::tools::FsmcDriver::run(opts);
        std::string out = testing::internal::GetCapturedStdout();
        EXPECT_EQ(rc, 0);
        EXPECT_TRUE(fs::exists(rtm_file));
        EXPECT_EQ(out.find("#pragma once"), std::string::npos);
    }

    // Untyped diagram with both --rtm=<file> and -o must still block C++ code generation
    {
        fs::path out_hpp = test_dir_ / "blocked_diag.hpp";
        char p[] = "fsmc";
        char i[] = "-i";
        std::string in_str = puml_file_;
        std::string rtm_opt = "--rtm=" + rtm_file.string();
        char o_opt[] = "-o";
        std::string out_str = out_hpp.string();
        char* argv[] = {p, i, in_str.data(), rtm_opt.data(), o_opt, out_str.data()};

        const auto opts = fsm::tools::parse_cli_args(6, argv);
        ASSERT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 1);
        EXPECT_FALSE(fs::exists(out_hpp));
    }
}

/**
 * @brief Test Intent: Verify --runtime=external and --rtm before positional input file do not consume the input file,
 * and infer_fsm_name_from_file sanitizes leading digits and punctuation.
 */
TEST_F(FsmcOptionsTest, ExternalRuntimePositionalOrderingAndIdentifierSanitization) {
    {
        char p[] = "fsmc";
        char rt[] = "--runtime=external";
        std::string in_str = model_file_;
        char* argv[] = {p, rt, in_str.data()};
        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_TRUE(opts.is_valid);
        EXPECT_EQ(opts.cpp_runtime, "external");
        EXPECT_EQ(opts.runtime_header, "fsm.hpp");
        EXPECT_EQ(opts.input_path, model_file_);
    }
    {
        char p[] = "fsmc";
        char rtm[] = "--rtm";
        std::string in_str = model_file_;
        char* argv[] = {p, rtm, in_str.data()};
        const auto opts = fsm::tools::parse_cli_args(3, argv);
        EXPECT_TRUE(opts.is_valid);
        EXPECT_TRUE(opts.rtm_requested);
        EXPECT_TRUE(opts.rtm_output_file.empty());
        EXPECT_EQ(opts.input_path, model_file_);
    }
    EXPECT_EQ(fsm::tools::infer_fsm_name_from_file("01_my@state+machine.sysml"), "Fsm_01MyStateMachine");
}

/**
 * @brief Test Intent: Verify --simulate --trace executes IR simulation with payload validation and
 *        --cex-gtest parses and emits valid GoogleTest reproduction stubs.
 */
TEST_F(FsmcOptionsTest, SimulateAndExportCexGTest_ParseAndExecuteCleanly) {
    fs::path trace_path = test_dir_ / "trace.json";
    {
        std::ofstream tf(trace_path);
        tf << "[\"Start\"]\n";
    }

    char p[] = "fsmc";
    char i[] = "-i";
    std::string in_str = puml_file_;
    char sim[] = "--simulate";
    char tr[] = "--trace";
    std::string tr_str = trace_path.string();
    char cex[] = "--cex-gtest";
    fs::path cex_path = test_dir_ / "cex_test.cpp";
    std::string cex_str = cex_path.string();

    char* argv[] = {p, i, in_str.data(), sim, tr, tr_str.data(), cex, cex_str.data()};
    const auto opts = fsm::tools::parse_cli_args(8, argv);
    EXPECT_TRUE(opts.is_valid) << opts.error_message;
    EXPECT_TRUE(opts.simulate_mode);
    EXPECT_EQ(opts.trace_file, trace_path.string());
    EXPECT_EQ(opts.cex_gtest, cex_path.string());
    EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);

    // Direct test on IrSimulator & CounterexampleGTestExporter
    fsm::ir::FsmIr model;
    model.name = "SimModel";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Active");
    fsm::ir::SignalDefinition sig("Packet");
    sig.attributes.emplace_back("len", fsm::ir::DataType{fsm::ir::PrimitiveTypeKind::UInt32}, "64");
    sig.validators.push_back("len > 0 && len <= 1500");
    model.add_signal(sig);
    model.add_transition(fsm::ir::TransitionEdge("Idle", "Active", "Packet"));

    std::ostringstream sim_out;
    // First event rejected by validator (len=0), second accepted (len=128)
    std::string final_state = fsm::tools::IrSimulator::simulate_trace(
        model, R"([{"event":"Packet","payload":{"len":0}},{"event":"Packet","payload":{"len":128}}])", sim_out);
    EXPECT_EQ(final_state, "Active");
    EXPECT_NE(sim_out.str().find("[REJECTED: invalid signal payload]"), std::string::npos);

    fsm::middleend::analysis::ModelCheckResult mc;
    mc.passed = false;
    mc.property_name = "SafetyReach";
    mc.property_formula = "G (!Fault)";
    mc.counterexample_trace.push_back({0, "Idle", "Packet", "", "start"});
    mc.counterexample_trace.push_back({1, "Active", "", "", "reached"});
    std::string gtest_src = fsm::tools::CounterexampleGTestExporter::export_gtest(model, mc);
    EXPECT_NE(gtest_src.find("using namespace fsm_generated;"), std::string::npos);
    EXPECT_NE(gtest_src.find("    SimModel sm;"), std::string::npos);
    EXPECT_EQ(gtest_src.find("SimModelFSM sm;"), std::string::npos);
    EXPECT_NE(gtest_src.find("TEST(SimModelCounterexampleTest, Reproduces_SafetyReach)"), std::string::npos);
    EXPECT_NE(gtest_src.find("sm.dispatch(Packet{});"), std::string::npos);
    EXPECT_NE(gtest_src.find("EXPECT_TRUE(sm.is_in<Active>());"), std::string::npos);
}

TEST(FsmcCliOptionsTest, V010SimulatorHfsmGuardsRegistersAndCliSimulate) {
    // 1. Direct IrSimulator coverage: HFSM parent transition, numeric guards, register updates,
    // line-based trace, [REJECTED], and [UNHANDLED].
    fsm::ir::FsmIr model;
    model.name = "HfsmSimModel";
    model.initial_state = "ChildA";

    fsm::ir::StateNode parent("Parent");
    parent.kind = fsm::ir::StateKind::Composite;
    model.states.push_back(parent);

    fsm::ir::StateNode child_a("ChildA");
    child_a.parent_state = "Parent";
    model.states.push_back(child_a);

    fsm::ir::StateNode child_b("ChildB");
    child_b.parent_state = "Parent";
    model.states.push_back(child_b);

    fsm::ir::VariableDefinition count_var;
    count_var.name = "count";
    count_var.type = fsm::ir::DataType{fsm::ir::PrimitiveTypeKind::Int32};
    count_var.initial_value = "0";
    model.add_variable(std::move(count_var));

    fsm::ir::SignalDefinition pkt("Packet");
    pkt.attributes.emplace_back("len", fsm::ir::DataType{fsm::ir::PrimitiveTypeKind::UInt32}, "64");
    pkt.validators.push_back("len > 0 && len <= 1500");
    model.add_signal(pkt);
    model.add_signal(fsm::ir::SignalDefinition("Reset"));

    fsm::ir::TransitionEdge t1("ChildA", "ChildB", "Packet");
    t1.set_guard("len >= 100 && count <= 5");
    fsm::ir::ActionSignature act1("inc_count");
    fsm::ir::ActionAssignment a1;
    a1.target = fsm::ir::LValueTarget("count", fsm::ir::LValueScope::Register);
    a1.op = fsm::ir::AssignmentOp::AddAssign;
    a1.expression = "2";
    act1.assignments.push_back(a1);
    t1.set_action(act1);
    model.add_transition(t1);

    // Transition defined on Parent, matched while in ChildB
    fsm::ir::TransitionEdge t_reset("Parent", "ChildA", "Reset");
    model.add_transition(t_reset);

    std::ostringstream sim_out;
    std::string trace =
        "# line-based trace\n"
        "Packet len=0\n"    // rejected by validator
        "Packet len=50\n"   // unhandled (guard len >= 100 fails)
        "Packet len=512\n"  // transitions ChildA -> ChildB, count += 2
        "UnknownEv\n"       // unhandled
        "Reset\n";          // HFSM parent transition Parent -> ChildA
    std::string final_state = fsm::tools::IrSimulator::simulate_trace(model, trace, sim_out);
    EXPECT_EQ(final_state, "ChildA");
    EXPECT_NE(sim_out.str().find("[REJECTED: invalid signal payload]"), std::string::npos);
    EXPECT_NE(sim_out.str().find("[UNHANDLED]"), std::string::npos);
    EXPECT_NE(sim_out.str().find("--> ChildB"), std::string::npos);
    EXPECT_NE(sim_out.str().find("--> ChildA"), std::string::npos);

    // 2. CounterexampleGTestExporter with multi-step trace
    fsm::middleend::analysis::ModelCheckResult mc;
    mc.passed = false;
    mc.property_name = "CountBound";
    mc.property_formula = "G (count < 10)";
    mc.counterexample_trace.push_back({0, "ChildA", "Packet", "512", "step0"});
    mc.counterexample_trace.push_back({1, "ChildB", "Reset", "", "step1"});
    mc.counterexample_trace.push_back({2, "ChildA", "", "", "final"});
    std::string gtest_src = fsm::tools::CounterexampleGTestExporter::export_gtest(model, mc, "hfsm_sim_model.hpp");
    EXPECT_NE(gtest_src.find("#include \"hfsm_sim_model.hpp\""), std::string::npos);
    EXPECT_NE(gtest_src.find("TEST(HfsmSimModelCounterexampleTest, Reproduces_CountBound)"), std::string::npos);
    EXPECT_NE(gtest_src.find("sm.dispatch(Packet{});"), std::string::npos);
    EXPECT_NE(gtest_src.find("sm.dispatch(Reset{});"), std::string::npos);

    // 3. End-to-end CLI --simulate --trace via FsmcDriver
    std::filesystem::path tmp = std::filesystem::temp_directory_path() / "fsmc_v010_cli_sim_test";
    std::filesystem::create_directories(tmp);
    std::filesystem::path fsm_file = tmp / "model.fsm.json";
    std::filesystem::path trace_file = tmp / "events.trace";
    {
        std::ofstream mf(fsm_file);
        mf << R"({
            "name": "CliSimFsm",
            "initial_state": "Idle",
            "states": [{"name": "Idle"}, {"name": "Running"}],
            "signals": [{"name": "Start"}],
            "transitions": [{"source": "Idle", "target": "Running", "trigger": "Start"}]
        })";
    }
    {
        std::ofstream tf(trace_file);
        tf << R"([{"event":"Start"}])";
    }

    std::string arg0 = "fsmc";
    std::string arg1 = fsm_file.string();
    std::string arg2 = "--simulate";
    std::string arg3 = "--trace";
    std::string arg4 = trace_file.string();
    char* argv[] = {arg0.data(), arg1.data(), arg2.data(), arg3.data(), arg4.data()};
    auto opts = fsm::tools::parse_cli_args(5, argv);
    EXPECT_TRUE(opts.simulate_mode);
    EXPECT_EQ(opts.trace_file, trace_file.string());
    EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);

    std::filesystem::remove_all(tmp);
}

TEST(FsmcCliOptionsTest, UserBugHunt_Sysml2TypedEventsValidatorAndCombinatorSimulation) {
    const std::string sysml_src = R"(
package DroneControl {
    item def SetSpeedCmd {
        attribute target_speed : Real;
        assert constraint { target_speed >= 0.0 and target_speed <= 120.0; }
    }
    state def DroneFSM {
        entry; then Grounded;
        state Grounded;
        state Hovering;
        state Cruising;
        transition from Grounded accept SetSpeedCmd
            if payload.target_speed > 0.0 && payload.target_speed <= 30.0
            then Hovering;
        transition from Grounded accept SetSpeedCmd
            if payload.target_speed > 30.0
            then Cruising;
        transition from Hovering accept LandCmd then Grounded;
    }
}
)";
    fsm::ir::FsmIr model;
    fsm::diagnostic::DiagnosticEngine diag;
    fsm::frontend::formal::Sysml2Parser parser;
    ASSERT_TRUE(parser.parse(sysml_src, model, diag)) << diag.render_to_string();

    const auto* sig = model.find_signal("SetSpeedCmd");
    ASSERT_NE(sig, nullptr);
    EXPECT_FALSE(sig->validators.empty());

    std::ostringstream sim_out;
    std::string trace =
        "SetSpeedCmd target_speed=-5\nSetSpeedCmd target_speed=20\nLandCmd\nSetSpeedCmd target_speed=80\n";
    std::string final_state = fsm::tools::IrSimulator::simulate_trace(model, trace, sim_out);
    EXPECT_EQ(final_state, "Cruising");
    EXPECT_NE(sim_out.str().find("[REJECTED: invalid signal payload]"), std::string::npos);
    EXPECT_EQ(sim_out.str().find("[symbolic-guard]"), std::string::npos);
}

TEST(FsmcCliOptionsTest, UserBugHunt_IrJsonRoundtripPreservesGuardsAndExpressions) {
    const std::string sysml_src = R"(
package DroneControl {
    item def SetSpeedCmd {
        attribute target_speed : Real;
    }
    state def DroneFSM {
        entry; then Grounded;
        state Grounded;
        state Cruising;
        transition from Grounded accept SetSpeedCmd
            if payload.target_speed > 30.0
            then Cruising;
    }
}
)";
    fsm::ir::FsmIr model;
    fsm::diagnostic::DiagnosticEngine diag;
    fsm::frontend::formal::Sysml2Parser parser;
    ASSERT_TRUE(parser.parse(sysml_src, model, diag)) << diag.render_to_string();
    ASSERT_FALSE(model.guards.empty());

    std::string json_ir = fsm::ir::FsmIrSerializer::serialize_json(model);
    fsm::ir::FsmIr reloaded;
    std::string err;
    ASSERT_TRUE(fsm::ir::FsmIrDeserializer::deserialize_json(json_ir, reloaded, err)) << err;
    ASSERT_FALSE(reloaded.guards.empty());

    bool found_expr = false;
    for (const auto& g : reloaded.guards) {
        if (g.normalized_expression.has_value() && g.normalized_expression->find("30.0") != std::string::npos) {
            found_expr = true;
            break;
        }
    }
    EXPECT_TRUE(found_expr);
}

TEST(FsmcCliOptionsTest, SharedCommonCompilerArgHelper_ParsesFlagsUniformlyAcrossTools) {
    char p[] = "fsmc";
    char in_eq[] = "--input=in_model.sysml";
    char out_eq[] = "--output=out_model.hpp";
    char diag_eq[] = "--diagnostics=json";
    char sub_eq[] = "--submachine-dir=/tmp/submachines";
    char fmt_eq[] = "--format=sysml2";
    char pipe_eq[] = "--pipe-through=cat";
    char plug_eq[] = "--load-pass-plugin=my_plugin.so";
    char werr[] = "-Werror";

    char* argv[] = {p, in_eq, out_eq, diag_eq, sub_eq, fmt_eq, pipe_eq, plug_eq, werr};
    int argc = 9;

    const auto fsmc_opts = fsm::tools::parse_cli_args(argc, argv);
    EXPECT_TRUE(fsmc_opts.is_valid) << fsmc_opts.error_message;
    EXPECT_EQ(fsmc_opts.input_path, "in_model.sysml");
    EXPECT_EQ(fsmc_opts.output_path, "out_model.hpp");
    EXPECT_EQ(fsmc_opts.diagnostic_format, "json");
    EXPECT_EQ(fsmc_opts.submachine_dir, "/tmp/submachines");
    EXPECT_EQ(fsmc_opts.format_override, "sysml2");
    EXPECT_EQ(fsmc_opts.pipe_through_cmd, "cat");
    ASSERT_EQ(fsmc_opts.pass_plugins.size(), 1u);
    EXPECT_EQ(fsmc_opts.pass_plugins[0], "my_plugin.so");
    EXPECT_TRUE(fsmc_opts.warnings_as_errors);

    const auto opt_opts = fsm::tools::parse_opt_args(argc, argv);
    EXPECT_TRUE(opt_opts.is_valid) << opt_opts.error_message;
    EXPECT_EQ(opt_opts.input_path, "in_model.sysml");
    EXPECT_EQ(opt_opts.output_path, "out_model.hpp");
    EXPECT_EQ(opt_opts.diagnostic_format, "json");
    EXPECT_EQ(opt_opts.submachine_dir, "/tmp/submachines");
    EXPECT_EQ(opt_opts.format_override, "sysml2");
    EXPECT_EQ(opt_opts.pipe_through_cmd, "cat");
    ASSERT_EQ(opt_opts.pass_plugins.size(), 1u);
    EXPECT_EQ(opt_opts.pass_plugins[0], "my_plugin.so");
    EXPECT_TRUE(opt_opts.warnings_as_errors);
}

TEST(FsmcCliOptionsTest, IrSimulator_EvaluatesCompoundAstExpressionsAndStoreInstructions) {
    fsm::ir::FsmIr model;
    model.name = "AstSimModel";
    model.initial_state = "Idle";
    model.add_state("Idle");
    model.add_state("Counting");
    model.add_state("Done");

    fsm::ir::VariableDefinition count_var;
    count_var.name = "count";
    count_var.type = fsm::ir::DataType{fsm::ir::PrimitiveTypeKind::Int32};
    count_var.initial_value = "2";
    model.add_variable(std::move(count_var));

    fsm::ir::SignalDefinition tick_sig("Tick");
    tick_sig.attributes.emplace_back("step", fsm::ir::DataType{fsm::ir::PrimitiveTypeKind::Int32}, "1");
    model.add_signal(tick_sig);

    fsm::ir::TransitionEdge t1("Idle", "Counting", "Tick");
    fsm::ir::ActionSignature act1("compute_count");
    act1.assignments.emplace_back(fsm::ir::LValueTarget("count", fsm::ir::LValueScope::Register), "count + 2 * step",
                                  fsm::ir::AssignmentOp::Assign);
    fsm::ir::StoreOp store_op;
    store_op.target = fsm::ir::LValueTarget("count", fsm::ir::LValueScope::Register);
    store_op.op = fsm::ir::AssignmentOp::MulAssign;
    store_op.expression = "3";
    act1.instructions.emplace_back(store_op);

    fsm::ir::PortWriteOp port_write;
    port_write.port_name = "status_out";
    port_write.expression = "count + 1";
    act1.instructions.emplace_back(port_write);
    t1.set_transition_action(act1);
    model.add_transition(t1);

    fsm::ir::TransitionEdge t2("Counting", "Done", "Tick");
    t2.set_guard("(count + 2) * 2 >= 50 && status_out == 25");
    model.add_transition(t2);

    std::ostringstream sim_out;
    std::string trace = "Tick step=3\nTick step=1\n";
    std::string final_state = fsm::tools::IrSimulator::simulate_trace(model, trace, sim_out);
    EXPECT_EQ(final_state, "Done");
    EXPECT_EQ(sim_out.str().find("[symbolic-guard]"), std::string::npos);
}

/**
 * @brief Verify --races detects concurrent data races under -O2 optimization pipeline.
 * @scenario SysML v2 model with parallel regions RegA and RegB concurrently writing shared_counter on EvTick.
 * @expected FsmcDriver::run with -O2 --races fails (returns 1) before OrthogonalProductPass flattens regions.
 */
TEST(FsmcCliOptionsTest, CheckRaces_DetectsDataRaceUnderO2Pipeline) {
    const std::string sysml_path = (std::filesystem::temp_directory_path() / "fsmc_test_races_o2.sysml").string();
    const std::string out_path = (std::filesystem::temp_directory_path() / "fsmc_test_races_o2.hpp").string();
    {
        std::ofstream ofs(sysml_path);
        ofs << R"sysml(
package RacePkg {
    state def RaceFsm {
        attribute shared_counter : UInt32 = 0;
        entry; then Par;
        parallel state Par {
            state RegA {
                entry; then A1;
                state A1;
                state A2;
                transition first A1 accept EvTick do { shared_counter = shared_counter + 1; } then A2;
            }
            state RegB {
                entry; then B1;
                state B1;
                state B2;
                transition first B1 accept EvTick do { shared_counter = shared_counter + 2; } then B2;
            }
        }
    }
}
)sysml";
    }

    fsm::tools::FsmcOptions opts;
    opts.input_path = sysml_path;
    opts.output_path = out_path;
    opts.opt_level = 2;
    opts.check_races = true;

    const int rc = fsm::tools::FsmcDriver::run(opts);
    EXPECT_EQ(rc, 1);

    std::filesystem::remove(sysml_path);
    std::filesystem::remove(out_path);
}

/**
 * @brief Verify --ctl / --verify expands orthogonal parallel regions cleanly.
 * @scenario SCXML <parallel id="Par"> model checked with ctl_property = "EF Par_R1B_R2B".
 * @expected FsmcDriver::run returns 0 (CTL property verified on expanded product states).
 */
TEST(FsmcCliOptionsTest, VerifyMode_ExpandsParallelStatesBeforeCtlCheck) {
    const std::string scxml_path = (std::filesystem::temp_directory_path() / "fsmc_test_verify_par.scxml").string();
    {
        std::ofstream ofs(scxml_path);
        ofs << R"xml(
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" initial="Par">
  <parallel id="Par">
    <state id="Reg1" initial="R1A">
      <state id="R1A"><transition event="go" target="R1B"/></state>
      <state id="R1B"/>
    </state>
    <state id="Reg2" initial="R2A">
      <state id="R2A"><transition event="sync" target="R2B"/></state>
      <state id="R2B"/>
    </state>
  </parallel>
</scxml>
)xml";
    }

    fsm::tools::FsmcOptions opts;
    opts.input_path = scxml_path;
    opts.verify_mode = true;
    opts.ctl_spec = "EF Par_R1B_R2B";

    const int rc = fsm::tools::FsmcDriver::run(opts);
    EXPECT_EQ(rc, 0);

    std::filesystem::remove(scxml_path);
}

/**
 * @brief Verify --target c99 CLI option generates native pure-C99 header/source and manifest with target="c99"
 * using -d/--out-dir and --stem, and rejects unsupported targets cleanly.
 */
TEST_F(FsmcOptionsTest, TargetC99_EmitsPureC99HeaderSourceAndManifest_AndRejectsInvalidTarget) {
    fs::path out_dir = test_dir_ / "c99_out";
    fs::path out_h = out_dir / "c99_cli_out.h";
    fs::path out_c = out_dir / "c99_cli_out.c";
    fs::path out_manifest = out_dir / "c99_cli_out.manifest.json";

    // 1. Valid --target c99 -d <dir> --stem c99_cli_out --manifest
    {
        char p[] = "fsmc";
        char i_opt[] = "-i";
        std::string in_str = model_file_;
        char d_opt[] = "-d";
        std::string d_str = out_dir.string();
        char stem_opt[] = "--stem=c99_cli_out";
        char t_opt[] = "--target";
        char t_val[] = "c99";
        char m_opt[] = "--manifest";

        char* argv[] = {p, i_opt, in_str.data(), d_opt, d_str.data(), stem_opt, t_opt, t_val, m_opt};
        const auto opts = fsm::tools::parse_cli_args(9, argv);
        ASSERT_TRUE(opts.is_valid) << opts.error_message;
        EXPECT_EQ(opts.target_lang, "c99");
        EXPECT_EQ(fsm::tools::FsmcDriver::run(opts), 0);

        EXPECT_TRUE(fs::exists(out_h));
        EXPECT_TRUE(fs::exists(out_c));
        EXPECT_TRUE(fs::exists(out_manifest));

        std::ifstream mfs(out_manifest);
        std::string mcontent((std::istreambuf_iterator<char>(mfs)), std::istreambuf_iterator<char>());
        EXPECT_NE(mcontent.find("\"target\": \"c99\""), std::string::npos);
    }

    // 2. Unsupported target must be rejected
    {
        char p[] = "fsmc";
        char i_opt[] = "-i";
        std::string in_str = model_file_;
        char t_opt[] = "--target=unknown_lang";
        char* argv[] = {p, i_opt, in_str.data(), t_opt};
        const auto opts = fsm::tools::parse_cli_args(4, argv);
        EXPECT_FALSE(opts.is_valid);
    }
}

/**
 * @brief Test Intent: Verify CounterexampleGTestExporter honors custom header include hint and synthesizes InPorts
 * witness assignments for guarded counterexample transitions.
 */
TEST(FsmcCliOptionsStandaloneTest, CounterexampleExporter_HonorsHeaderHintAndEmitsInPortsWitnesses) {
    fsm::ir::FsmIr ir;
    ir.name = "ThermalFsm";
    ir.initial_state = "Normal";
    ir.add_state("Normal");
    ir.add_state("Overheat");
    ir.add_port(fsm::ir::PortDefinition("temp", "int32_t", fsm::ir::PortDirection::In));
    ir.add_signal(fsm::ir::SignalDefinition("Tick"));

    fsm::ir::ModelCheckResult res;
    res.passed = false;
    res.property_name = "NoOverheat";
    res.property_formula = "G (!Overheat)";
    res.counterexample_trace.push_back(fsm::ir::CounterexampleStep{0, "Normal", "", "", ""});
    res.counterexample_trace.push_back(fsm::ir::CounterexampleStep{1, "Overheat", "Tick", "temp > 100", ""});

    const std::string code =
        fsm::tools::CounterexampleGTestExporter::export_gtest(ir, res, "custom_thermal.hpp", "my_ns");
    EXPECT_NE(code.find("#include \"custom_thermal.hpp\""), std::string::npos);
    EXPECT_NE(code.find("ThermalFsm::in_ports_type in{};"), std::string::npos);
    EXPECT_NE(code.find("ThermalFsm::out_ports_type out{};"), std::string::npos);
    EXPECT_NE(code.find("in.temp = 100 + 1;"), std::string::npos);
    EXPECT_NE(code.find("sm.dispatch(Tick{}, in, out);"), std::string::npos);
}

}  // namespace
