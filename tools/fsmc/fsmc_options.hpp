#pragma once

#include <iostream>
#include <string>
#include <vector>

#include "fsm/backend/cpp/cpp_generator.hpp"
#include "tools/common/cli_utils.hpp"

namespace fsm::tools {

struct FsmcOptions {
    std::string input_file;
    std::string output_file;
    std::string export_runtime_dir;
    std::string export_diagram_format;
    std::string rtm_output_file;
    std::string rtm_format;
    std::string fsm_name;
    std::string ns_name = "fsm_generated";
    bool ns_explicit = false;
    std::string target_lang = "cpp";
    std::string format = "auto";
    std::string sidecar_file;
    std::string submachine_dir;
    int opt_level = 1;                       // -O0, -O1, -O2
    std::string pipeline_mode = "standard";  // --pipeline=7stage|standard
    bool prune_dead_states = false;          // --prune-dead-states
    bool simplify_guards = true;             // --no-guard-simplification
    bool inline_submachines = false;         // --inline-submachines
    bool strict_determinism = false;         // --strict-determinism
    bool check_races = false;                // --check-races
    bool werror = false;                     // -Werror
    bool req_audit = false;                  // --req-audit
    bool allow_diagram_codegen = false;      // --allow-diagram-codegen
    bool standalone = true;
    bool standalone_specified = false;
    bool modular_specified = false;
    bool emit_c_abi = false;         // --emit-c-abi
    bool emit_manifest = false;      // --emit-manifest[=<file>]
    std::string emit_manifest_file;  // optional explicit manifest path
    bool thread_safe = true;
    bool freestanding = false;
    bool include_stubs = true;
    std::string runtime_header = "fsm.hpp";  // --modular=<hdr> or --runtime-header <hdr>
    bool verify_mode = false;
    std::string verify_engine = "auto";      // --engine=auto|nuxmv|internal
    std::string ltl_spec;                    // --ltl "<formula>"
    std::string ctl_spec;                    // --ctl "<formula>"
    std::string pipe_through_cmd;            // --pipe-through "<cmd>"
    std::vector<std::string> pass_plugins;   // --load-pass-plugin "<path.so>"
    std::string emit_test_harness;           // --emit-test-harness <file>
    std::string emit_sidecar;                // --emit-sidecar <file>
    bool simulate_mode = false;              // --simulate
    std::string trace_file;                  // --trace <file.json>
    std::string trace_out_file;              // --trace-out <file.json>
    std::string export_cex_gtest;            // --export-cex-gtest <file.cpp>
    std::string diagnostic_format = "text";  // --diagnostic-format <text|json|github>
    std::vector<std::string> import_dirs;    // -I <dir> / --import-dir <dir>
    std::string state_def;                   // --state-def <Name>
    bool list_machines = false;              // --list-machines[=json]
    bool list_machines_json = false;
    bool show_help = false;
    bool show_version = false;
    bool is_valid = true;
    std::string error_message;
};

inline void print_help(const char* prog_name) {
    std::cout
        << "============================================================================\n"
        << " fsmc : The Universal State Machine Compiler Driver\n"
        << "============================================================================\n\n"
        << "Usage: " << prog_name << " -i <model_file> [OPTIONS]\n"
        << "       " << prog_name << " [OPTIONS] <model_file>\n"
        << "       " << prog_name << " -i <model_file> -e <format> -o <out_file>\n"
        << "       " << prog_name << " -i <model_file> -V / --verify\n"
        << "       " << prog_name << " --export-runtime <dir>\n\n"
        << "Input & Output Options:\n"
        << "  -i, --input <file>           Input model file (.sysml, .sfx, .slx, .smv, .puml, .mmd, .xmi, .scxml, "
           ".json, .dot)\n"
        << "  -o, --output <file>          Output generated code or exported diagram file (default: stdout)\n"
        << "  -t, --target <lang>          Target code generator backend: 'cpp' (default) or 'c99' (native bare-metal "
           "C99)\n"
        << "  -n, --name <name>            Generated FSM class name (default: inferred or 'MyFSM')\n"
        << "  -N, --ns, --namespace <ns>   Generated namespace/package name (default: 'fsm_generated')\n"
        << "  --format <fmt>               Override input format: 'sysml2', 'stateflow', 'smv', 'plantuml', 'mermaid', "
           "'cameo', 'scxml', 'json', 'dot', 'auto'\n"
        << "  -s, --sidecar <file>         Explicit companion manifest file (.fsm.yaml, .fsm.json)\n"
        << "  --emit-sidecar <file>        Emit companion sidecar manifest (.fsm.yaml) when exporting diagrams\n"
        << "  -I, --import-dir <dir>       Search directory for multi-file SysML v2 `import Pkg::*;` packages\n"
        << "  --state-def <name>           Select a specific `state def` when a SysML v2 file defines multiple\n"
        << "  --list-machines[=json]       List all `state def` machines in a SysML v2 file and exit\n\n"
        << "Optimization & Pipeline Options:\n"
        << "  -O0, --no-opt                Disable middle-end optimization passes\n"
        << "  -O1, -O2, --optimize         Enable middle-end optimization passes (default: -O1)\n"
        << "  -p, --pipeline <mode>        Middle-end pipeline architecture: 'standard' or '7stage'\n"
        << "  --7stage                     Shorthand for 7-stage optimization & formal verification pipeline\n"
        << "  --prune                      Prune unreachable states and statically dead transitions\n"
        << "  --no-simplify                Disable algebraic boolean simplification on guard expressions\n"
        << "  --inline                     Inline modular submachines into a single flat/composite FSM\n"
        << "  --submachine-dir <dir>       Search directory for external submachine diagram files\n\n"
        << "Safety & Static Analysis Verification Options:\n"
        << "  -Werror                      Treat all middle-end compiler warnings as fatal errors\n"
        << "  --strict                     Enforce strict determinism (fail on branch collisions or unprioritized "
           "transitions)\n"
        << "  --races                      Perform static concurrency data-race analysis across parallel orthogonal "
           "regions\n"
        << "  --req-audit                  Print Requirement Traceability Matrix (@fsm:req) before code generation\n"
        << "  --rtm <file>                 Export Requirement Traceability Matrix to file\n"
        << "  --rtm-format <json|md>       Requirement Traceability Matrix format ('json' or 'markdown')\n"
        << "  --harness <file>             Synthesize GoogleTest MC/DC test harness to file\n\n"
        << "C++17 & C ABI Backend Options (--target cpp):\n"
        << "  --standalone                 Generate a single self-contained header instead of split *_ports.hpp + "
           "*_fsm.hpp\n"
        << "  --emit-c-abi                 Also emit pure C99 zero-allocation ABI wrapper (*_c.h + *_c.cpp)\n"
        << "  --emit-manifest[=<file>]     Emit machine-readable *.manifest.json contract alongside generated code\n"
        << "  --modular[=<hdr>]            Generate FSM header only, including external runtime header (default: "
           "\"fsm.hpp\")\n"
        << "  --runtime-header <hdr>       Custom runtime header path included when --modular is active (default: "
           "\"fsm.hpp\")\n"
        << "  --export-runtime <dir>       Export the standalone FSM runtime library headers to directory\n"
        << "  --no-thread-safe             Do not generate thread_safe_fsm asynchronous wrapper\n"
        << "  --freestanding               Emit zero-STL freestanding C++ header (-fno-exceptions -fno-rtti safe)\n"
        << "  --no-stubs                   Do not emit default stub functors for actions and guards\n"
        << "  --allow-diagram              Allow C++ code generation from visual diagram formats (PlantUML, "
           "Mermaid)\n\n"
        << "Model Analysis & Formal Verification:\n"
        << "  -e, --export <fmt>           Export model to: 'mermaid', 'plantuml', 'sysml2', 'stateflow', 'xstate', "
           "'json', 'dot', 'scxml', 'cameo', 'smv'\n"
        << "  -V, --verify                 Run formal verification (deadlock, choice completeness, reachability)\n"
        << "  --engine <auto|nuxmv>        Verification engine (default: 'auto')\n"
        << "  --ltl <formula>              Verify custom Linear Temporal Logic specification\n"
        << "  --ctl <formula>              Verify custom Computation Tree Logic specification\n"
        << "  --simulate                   Simulate event trace directly on FsmIr (with --trace or stdin)\n"
        << "  --trace <file>               JSON/line event trace file for --simulate\n"
        << "  --trace-out <file>           Write structured JSON simulation trace report to file\n"
        << "  --export-cex-gtest <file>    Export formal verification counterexample to GoogleTest C++\n"
        << "  --diagnostics <fmt>          Diagnostic output format: 'text', 'json', or 'github' (alias: "
           "--diagnostic-format)\n\n"
        << "General Options:\n"
        << "  -h, --help                   Show this help message and exit\n"
        << "  -v, --version                Show version information and exit\n\n";
}

/**
 * @brief Parses command-line arguments for the fsmc compiler tool.
 *
 * Scans argc/argv sequentially, matching known option flags, capturing option
 * parameters, validating argument values, and constructing an FsmcOptions instance.
 *
 * @param argc Number of command line arguments
 * @param argv Array of command line argument strings
 * @return Fully configured FsmcOptions object
 */
inline FsmcOptions parse_cli_args(int argc, char* argv[]) {
    FsmcOptions opts;

    for (int idx = 1; idx < argc; ++idx) {
        const std::string arg = argv[idx];

        // 1. General informational flags (-h, --help, -v, --version)
        if (arg == "-h" || arg == "--help") {
            opts.show_help = true;
            return opts;
        }
        if (arg == "-v" || arg == "--version") {
            opts.show_version = true;
            return opts;
        }

        // 2. Shared compiler flags (-i, -o, --format, --submachine-dir, --diagnostic-format, --pipe-through,
        // --load-pass-plugin, -Werror)
        if (parse_common_compiler_arg(arg, idx, argc, argv, opts.input_file, opts.output_file, opts.format,
                                      opts.submachine_dir, opts.diagnostic_format, opts.pipe_through_cmd,
                                      opts.pass_plugins, opts.werror, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }

        // 3. Target language selection (C++17 or native Pure-C99 code generator backend)
        auto is_supported_target = [](const std::string& t) {
            return t == "cpp" || t == "c++" || t == "cpp17" || t == "c99" || t == "c";
        };
        if (arg == "-t" || arg == "--target" || arg == "--lang") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.target_lang = argv[++idx];
            if (!is_supported_target(opts.target_lang)) {
                opts.is_valid = false;
                opts.error_message =
                    "Unsupported target language: '" + opts.target_lang + "' (supported: 'cpp', 'cpp17', 'c99')";
                return opts;
            }
        } else if (arg.rfind("--target=", 0) == 0) {
            opts.target_lang = arg.substr(9);
            if (!is_supported_target(opts.target_lang)) {
                opts.is_valid = false;
                opts.error_message =
                    "Unsupported target language: '" + opts.target_lang + "' (supported: 'cpp', 'cpp17', 'c99')";
                return opts;
            }
        } else if (arg.rfind("--lang=", 0) == 0) {
            opts.target_lang = arg.substr(7);
            if (!is_supported_target(opts.target_lang)) {
                opts.is_valid = false;
                opts.error_message =
                    "Unsupported target language: '" + opts.target_lang + "' (supported: 'cpp', 'cpp17', 'c99')";
                return opts;
            }

            // 4. State machine name and namespace configuration
        } else if (arg == "-n" || arg == "--name") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.fsm_name = argv[++idx];
        } else if (arg.rfind("--name=", 0) == 0) {
            opts.fsm_name = arg.substr(7);
        } else if (arg == "-N" || arg == "--ns" || arg == "--namespace" || arg == "--package") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.ns_name = argv[++idx];
            opts.ns_explicit = true;
        } else if (arg.rfind("--namespace=", 0) == 0) {
            opts.ns_name = arg.substr(12);
            opts.ns_explicit = true;
        } else if (arg.rfind("--ns=", 0) == 0) {
            opts.ns_name = arg.substr(5);
            opts.ns_explicit = true;
        } else if (arg.rfind("--package=", 0) == 0) {
            opts.ns_name = arg.substr(10);
            opts.ns_explicit = true;

            // 5. Sidecar manifest options
        } else if (arg == "--sidecar" || arg == "-s") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.sidecar_file = argv[++idx];
        } else if (arg.rfind("--sidecar=", 0) == 0) {
            opts.sidecar_file = arg.substr(10);

            // 6. Diagram export and standalone runtime emission
        } else if (arg == "-e" || arg == "--export") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.export_diagram_format = argv[++idx];
        } else if (arg.rfind("--export=", 0) == 0) {
            opts.export_diagram_format = arg.substr(9);
        } else if (arg.rfind("-e=", 0) == 0) {
            opts.export_diagram_format = arg.substr(3);
        } else if (arg == "--export-runtime") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.export_runtime_dir = argv[++idx];
        } else if (arg.rfind("--export-runtime=", 0) == 0) {
            opts.export_runtime_dir = arg.substr(17);

            // 7. Middle-end optimization levels and pass configuration
        } else if (arg == "-O0" || arg == "--no-opt") {
            opts.opt_level = 0;
        } else if (arg == "-O1") {
            opts.opt_level = 1;
        } else if (arg == "-O2" || arg == "--optimize") {
            opts.opt_level = 2;
        } else if (arg == "-p" || arg == "--pipeline") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            std::string val = argv[++idx];
            if (val != "standard" && val != "7stage") {
                opts.is_valid = false;
                opts.error_message = "Invalid value for --pipeline: '" + val + "' (expected 'standard' or '7stage')";
                return opts;
            }
            opts.pipeline_mode = std::move(val);
        } else if (arg.rfind("--pipeline=", 0) == 0) {
            std::string val = arg.substr(11);
            if (val != "standard" && val != "7stage") {
                opts.is_valid = false;
                opts.error_message = "Invalid value for --pipeline: '" + val + "' (expected 'standard' or '7stage')";
                return opts;
            }
            opts.pipeline_mode = std::move(val);
        } else if (arg == "--7stage") {
            opts.pipeline_mode = "7stage";
        } else if (arg == "--prune" || arg == "--prune-dead-states") {
            opts.prune_dead_states = true;
        } else if (arg == "--no-simplify" || arg == "--no-guard-simplification") {
            opts.simplify_guards = false;
        } else if (arg == "--inline" || arg == "--inline-submachines") {
            opts.inline_submachines = true;
        } else if (arg == "--strict" || arg == "--strict-determinism") {
            opts.strict_determinism = true;
        } else if (arg == "--races" || arg == "--check-races") {
            opts.check_races = true;
        } else if (arg == "--req-audit") {
            opts.req_audit = true;

            // 8. Requirement Traceability Matrix (RTM) export options
        } else if (arg == "--rtm" || arg == "--rtm-output") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.rtm_output_file = argv[++idx];
        } else if (arg.rfind("--rtm=", 0) == 0) {
            opts.rtm_output_file = arg.substr(6);
        } else if (arg.rfind("--rtm-output=", 0) == 0) {
            opts.rtm_output_file = arg.substr(13);
        } else if (arg == "--rtm-format") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.rtm_format = argv[++idx];
            if (opts.rtm_format != "json" && opts.rtm_format != "JSON" && opts.rtm_format != "md" &&
                opts.rtm_format != "MD" && opts.rtm_format != "markdown" && opts.rtm_format != "MARKDOWN") {
                opts.is_valid = false;
                opts.error_message =
                    "Invalid value for --rtm-format: '" + opts.rtm_format + "' (expected 'json', 'md', or 'markdown')";
                return opts;
            }
        } else if (arg.rfind("--rtm-format=", 0) == 0) {
            opts.rtm_format = arg.substr(13);
            if (opts.rtm_format != "json" && opts.rtm_format != "JSON" && opts.rtm_format != "md" &&
                opts.rtm_format != "MD" && opts.rtm_format != "markdown" && opts.rtm_format != "MARKDOWN") {
                opts.is_valid = false;
                opts.error_message =
                    "Invalid value for --rtm-format: '" + opts.rtm_format + "' (expected 'json', 'md', or 'markdown')";
                return opts;
            }

            // 9. Runtime packaging mode (standalone single-header vs modular) & C ABI / Manifest emission
        } else if (arg == "--emit-c-abi") {
            opts.emit_c_abi = true;
        } else if (arg == "--emit-manifest") {
            opts.emit_manifest = true;
            if (idx + 1 < argc && argv[idx + 1][0] != '-') {
                std::string_view next_token = argv[idx + 1];
                if (next_token.size() >= 5 && next_token.compare(next_token.size() - 5, 5, ".json") == 0) {
                    opts.emit_manifest_file = argv[++idx];
                }
            }
        } else if (arg.rfind("--emit-manifest=", 0) == 0) {
            opts.emit_manifest = true;
            opts.emit_manifest_file = arg.substr(16);
        } else if (arg == "--standalone") {
            opts.standalone_specified = true;
            opts.standalone = true;
        } else if (arg == "--modular") {
            opts.modular_specified = true;
            opts.standalone = false;
            if (idx + 1 < argc && argv[idx + 1][0] != '-') {
                std::string_view next_token = argv[idx + 1];
                bool is_hdr = next_token.ends_with(".h") || next_token.ends_with(".hpp") ||
                              next_token.ends_with(".hxx") || next_token.ends_with(".hh") ||
                              (next_token.size() >= 3 && next_token.front() == '<' && next_token.back() == '>');
                if (is_hdr) {
                    opts.runtime_header = argv[++idx];
                }
            }
        } else if (arg.rfind("--modular=", 0) == 0) {
            opts.modular_specified = true;
            opts.standalone = false;
            opts.runtime_header = arg.substr(10);
        } else if (arg == "--runtime-header") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.runtime_header = argv[++idx];
            opts.standalone = false;
            opts.modular_specified = true;
        } else if (arg.rfind("--runtime-header=", 0) == 0) {
            opts.runtime_header = arg.substr(17);
            opts.standalone = false;
            opts.modular_specified = true;

            // 11. Formal verification options and temporal logic specifications (LTL/CTL)
        } else if (arg == "-V" || arg == "--verify" || arg == "--check" || arg == "verify") {
            opts.verify_mode = true;
        } else if (arg == "--engine") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.verify_engine = argv[++idx];
            if (opts.verify_engine != "auto" && opts.verify_engine != "internal" && opts.verify_engine != "nuxmv") {
                opts.is_valid = false;
                opts.error_message = "Invalid value for --engine: '" + opts.verify_engine +
                                     "' (expected 'auto', 'internal', or 'nuxmv')";
                return opts;
            }
        } else if (arg.rfind("--engine=", 0) == 0) {
            opts.verify_engine = arg.substr(9);
            if (opts.verify_engine != "auto" && opts.verify_engine != "internal" && opts.verify_engine != "nuxmv") {
                opts.is_valid = false;
                opts.error_message = "Invalid value for --engine: '" + opts.verify_engine +
                                     "' (expected 'auto', 'internal', or 'nuxmv')";
                return opts;
            }
        } else if (arg == "--ltl") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.ltl_spec = argv[++idx];
            opts.verify_mode = true;
        } else if (arg.rfind("--ltl=", 0) == 0) {
            opts.ltl_spec = arg.substr(6);
            opts.verify_mode = true;
        } else if (arg == "--ctl") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.ctl_spec = argv[++idx];
            opts.verify_mode = true;
        } else if (arg.rfind("--ctl=", 0) == 0) {
            opts.ctl_spec = arg.substr(6);
            opts.verify_mode = true;

            // 12. Code generation threading and stub generation switches
        } else if (arg == "--no-thread-safe") {
            opts.thread_safe = false;
        } else if (arg == "--freestanding") {
            opts.freestanding = true;
            opts.thread_safe = false;
        } else if (arg == "--no-stubs") {
            opts.include_stubs = false;
        } else if (arg == "--allow-diagram" || arg == "--diagram-codegen" || arg == "--allow-diagram-codegen") {
            opts.allow_diagram_codegen = true;

            // 14. Test harness synthesis (MC/DC GoogleTest suite)
        } else if (arg == "--harness" || arg == "--emit-test-harness") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.emit_test_harness = argv[++idx];
        } else if (arg.rfind("--harness=", 0) == 0) {
            opts.emit_test_harness = arg.substr(10);
        } else if (arg.rfind("--emit-test-harness=", 0) == 0) {
            opts.emit_test_harness = arg.substr(20);

            // 15. Standalone companion sidecar manifest export
        } else if (arg == "--emit-sidecar") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.emit_sidecar = argv[++idx];
        } else if (arg.rfind("--emit-sidecar=", 0) == 0) {
            opts.emit_sidecar = arg.substr(15);

            // 15b. Interactive / Trace IR simulation and CEX -> GTest export
        } else if (arg == "--simulate") {
            opts.simulate_mode = true;
        } else if (arg == "--trace") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.simulate_mode = true;
            opts.trace_file = argv[++idx];
        } else if (arg.rfind("--trace=", 0) == 0) {
            opts.simulate_mode = true;
            opts.trace_file = arg.substr(8);
        } else if (arg == "--trace-out") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.simulate_mode = true;
            opts.trace_out_file = argv[++idx];
        } else if (arg.rfind("--trace-out=", 0) == 0) {
            opts.simulate_mode = true;
            opts.trace_out_file = arg.substr(12);
        } else if (arg == "--export-cex-gtest") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.export_cex_gtest = argv[++idx];
        } else if (arg.rfind("--export-cex-gtest=", 0) == 0) {
            opts.export_cex_gtest = arg.substr(19);

            // 15c. SysML v2 multi-file workspace & multi-machine selection
        } else if (arg == "-I" || arg == "--import-dir") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.import_dirs.push_back(argv[++idx]);
        } else if (arg.rfind("--import-dir=", 0) == 0) {
            opts.import_dirs.push_back(arg.substr(13));
        } else if (arg.rfind("-I", 0) == 0 && arg.size() > 2) {
            opts.import_dirs.push_back(arg.substr(2));
        } else if (arg == "--state-def") {
            if (idx + 1 >= argc) {
                opts.is_valid = false;
                opts.error_message = "Missing argument for option: " + arg;
                return opts;
            }
            opts.state_def = argv[++idx];
        } else if (arg.rfind("--state-def=", 0) == 0) {
            opts.state_def = arg.substr(12);
        } else if (arg == "--list-machines") {
            opts.list_machines = true;
        } else if (arg == "--list-machines=json") {
            opts.list_machines = true;
            opts.list_machines_json = true;

            // 16. Positional argument: input model file path
        } else if (!arg.empty() && (arg[0] != '-' || arg == "-")) {
            if (opts.input_file.empty()) {
                opts.input_file = arg;
            } else {
                opts.is_valid = false;
                opts.error_message = "Unexpected positional argument: " + arg;
                return opts;
            }

            // 17. Unrecognized option flag
        } else {
            opts.is_valid = false;
            opts.error_message = "Unknown option: " + arg;
            return opts;
        }
    }

    return opts;
}

}  // namespace fsm::tools
