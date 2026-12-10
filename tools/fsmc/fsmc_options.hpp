#pragma once

#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "fsm/backend/cpp/cpp_generator.hpp"
#include "fsm/middleend/pass_interface.hpp"
#include "tools/common/cli_utils.hpp"

namespace fsm::tools {

struct FsmcOptions : CommonCliOptions {
    std::string out_dir;        // -d, --out-dir <dir>
    std::string stem;           // --stem <name>
    std::string depfile;        // --depfile <file>
    bool all_machines = false;  // --all-machines

    std::string target_lang = "cpp";  // -t, --target <cpp|c99>
    std::string fsm_name;             // -n, --name <name>
    std::string ns_name = "fsm_generated";
    bool ns_explicit = false;

    // C++17 backend orthogonal packaging
    std::string cpp_layout;                  // --layout <single|split> (empty => split with -d, single with -o/stdout)
    std::string cpp_runtime = "bundled";     // --runtime <bundled|external>
    std::string runtime_header = "fsm.hpp";  // --runtime-header <hdr> (implies --runtime external)
    bool emit_c_abi = false;                 // --c-abi
    bool emit_manifest = false;              // --manifest[=<file>]
    std::string emit_manifest_file;
    bool thread_safe = true;
    bool freestanding = false;
    bool include_stubs = true;
    bool allow_diagram_codegen = false;

    // Middle-end customization
    std::string custom_passes;        // --passes <p1,p2,...>
    bool prune_dead_states = false;   // --prune
    bool simplify_guards = true;      // --no-simplify
    bool inline_submachines = false;  // --inline
    bool strict_determinism = false;  // --strict
    bool check_races = false;         // --races

    // Primary modes (mutually exclusive with codegen & each other)
    bool check_mode = false;             // --check (fast static + backend check, 0 files)
    bool verify_mode = false;            // -V, --verify (formal model checking)
    std::string verify_engine = "auto";  // --engine <auto|internal|nuxmv>
    std::string ltl_spec;                // --ltl <formula>
    std::string ctl_spec;                // --ctl <formula>
    std::string cex_gtest;               // --cex-gtest <file>
    bool simulate_mode = false;          // --simulate
    std::string trace_file;              // --trace <file>
    std::string trace_out_file;          // --trace-out <file>
    std::string export_runtime_dir;      // --export-runtime <dir>

    // Auxiliary outputs
    bool req_audit = false;      // --req-audit
    bool rtm_requested = false;  // --rtm[=<file>]
    std::string rtm_output_file;
    std::string rtm_format;         // --rtm-format <json|md>
    std::string emit_test_harness;  // --harness <file>
    std::string emit_sidecar;       // --emit-sidecar <file>
};

inline void print_fsmc_available_passes() {
    std::cout << "============================================================================\n"
              << " Registered Target-Agnostic Middle-End Passes in fsmc\n"
              << "============================================================================\n";
    std::size_t idx = 1;
    for (const auto& desc : ::fsm::middleend::PassRegistry::descriptors()) {
        std::cout << " " << std::setw(2) << idx++ << ". " << std::left << std::setw(30) << desc.canonical_name << " ["
                  << desc.category << "] " << desc.description << "\n";
    }
    std::cout << "============================================================================\n";
}

inline void print_help(const char* prog_name) {
    std::cout
        << "============================================================================\n"
        << " fsmc : The Universal State Machine Compiler Driver\n"
        << "============================================================================\n\n"
        << "Usage: " << prog_name << " [OPTIONS] <model_file>\n"
        << "       " << prog_name << " -i <model_file> -d <out_dir> [OPTIONS]\n"
        << "       " << prog_name << " -i <model_file> -e <format> [-o <out_file>]\n"
        << "       " << prog_name << " -i <model_file> --check | -V/--verify | --simulate\n"
        << "       " << prog_name << " --export-runtime <dir>\n\n"
        << "Input & Output Options:\n"
        << "  -i, --input <file>           Input model file (or '-' for stdin)\n"
        << "  -o, --output <file>          Single-file output path (default: stdout)\n"
        << "  -d, --out-dir <dir>          Output directory for multi-file codegen (split C++, C99, C-ABI, "
           "manifest)\n"
        << "  --stem <name>                Override generated file stem when using -d/--out-dir\n"
        << "  --depfile <file>             Write Make/Ninja dependency file for incremental builds\n"
        << "  -t, --target <cpp|c99>       Target backend: 'cpp' (C++17, default) or 'c99' (bare-metal C99)\n"
        << "  -n, --name <name>            Override generated FSM class/struct name\n"
        << "  -N, --namespace <ns>         Generated C++ namespace (default: 'fsm_generated')\n"
        << "  -f, --format <fmt>           Override input parser format (auto, sysml2, scxml, stateflow, smv, cameo,\n"
        << "                               plantuml, mermaid, dot, json, ir-json)\n"
        << "  -s, --sidecar <file>         Explicit companion manifest file (.fsm.yaml, .fsm.json)\n"
        << "  -I, --import-dir <dir>       Search directory for SysML v2 `import Pkg::*;` (repeatable)\n"
        << "  --state-def <name>           Select a specific `state def` in multi-machine SysML v2 files\n"
        << "  --all-machines               Compile all `state def` machines in a SysML v2 file (requires -d)\n"
        << "  --list-machines[=json]       List all `state def` machines in a SysML v2 file and exit\n"
        << "  --submachine-dir <dir>       Search directory for external submachine files\n\n"
        << "C++17 Backend Packaging (--target cpp):\n"
        << "  --layout <single|split>      Header layout: 'split' (*_ports.hpp + *_fsm.hpp, default with -d)\n"
        << "                               or 'single' (one header, default with -o/stdout)\n"
        << "  --runtime <bundled|external> Runtime linkage: 'bundled' (inline, default) or 'external' (#include)\n"
        << "  --runtime-header <hdr>       External runtime header path (implies --runtime external; default: "
           "\"fsm.hpp\")\n"
        << "  --c-abi                      Also emit pure C99 zero-allocation ABI wrapper (*_c.h + *_c.cpp; "
           "requires -d)\n"
        << "  --manifest[=<file>]          Emit machine-readable *.manifest.json contract\n"
        << "  --no-thread-safe             Disable thread_safe_fsm wrapper generation\n"
        << "  --freestanding               Emit zero-STL freestanding C++17 header (-fno-exceptions -fno-rtti safe)\n"
        << "  --no-stubs                   Do not emit default stub functors for actions and guards\n"
        << "  --allow-diagram              Allow code generation from visual diagram formats without a sidecar\n"
        << "  --export-runtime <dir>       Export standalone C++17 runtime header (fsm.hpp) to directory and exit\n\n"
        << "Optimization & Pipeline:\n"
        << "  -O0, -O1, -O2                Optimization level (default: -O1; -O2 enables dead-code & data-path "
           "opts)\n"
        << "  --passes <p1,p2,...>         Override middle-end with an explicit comma-separated pass list\n"
        << "  --list-passes                List all registered middle-end passes and exit\n"
        << "  --prune                      Enable unreachable state & dead transition pruning\n"
        << "  --no-simplify                Disable boolean guard simplification\n"
        << "  --inline                     Inline referenced submachines into a single composite FSM\n"
        << "  --strict                     Enforce strict determinism checks\n"
        << "  --races                      Run orthogonal region concurrent data-race analysis\n"
        << "  --pipe-through <cmd>         Filter canonical IR JSON through an external command\n"
        << "  --load-pass-plugin <path>    Load a custom pass plugin shared library (.so)\n\n"
        << "Modes, Verification & Export (mutually exclusive primary modes):\n"
        << "  --check                      Run fast static/semantic & backend compatibility checks (no files "
           "written)\n"
        << "  -V, --verify                 Run full formal model checking (deadlock, reachability, LTL/CTL)\n"
        << "  --engine <auto|internal|nuxmv> Formal verification engine (default: 'auto')\n"
        << "  --ltl <formula>              Verify custom LTL specification (implies --verify)\n"
        << "  --ctl <formula>              Verify custom CTL specification (implies --verify)\n"
        << "  --cex-gtest <file>           Export formal counterexample to GoogleTest C++ file\n"
        << "  --simulate                   Simulate event trace directly on FsmIr (reads --trace or stdin)\n"
        << "  --trace <file>               Event trace input file for --simulate\n"
        << "  --trace-out <file>           Write structured JSON simulation trace report\n"
        << "  -e, --emit <fmt>             Transpile/export model to: ir, sysml2, scxml, xstate, smv, stateflow,\n"
        << "                               cameo, plantuml, mermaid, dot\n\n"
        << "Auxiliary Reports & Diagnostics:\n"
        << "  --req-audit                  Print Requirement Traceability Matrix summary\n"
        << "  --rtm[=<file>]               Export Requirement Traceability Matrix (to <file> or <out_dir>/<stem>.md)\n"
        << "  --rtm-format <json|md>       RTM output format ('json' or 'md')\n"
        << "  --harness <file>             Synthesize GoogleTest MC/DC test harness\n"
        << "  --emit-sidecar <file>        Emit companion sidecar manifest (.fsm.yaml / .fsm.json)\n"
        << "  --diagnostics <fmt>          Diagnostic output format: 'text' (default), 'json', or 'github'\n"
        << "  -Werror                      Treat all compiler warnings as fatal errors\n"
        << "  -w                           Suppress all warnings\n"
        << "  -Wno-<code>                  Suppress warnings with the given diagnostic code (repeatable)\n"
        << "  --verbose                    Print detailed generation summaries to stderr\n"
        << "  -h, --help                   Show this help message and exit\n"
        << "  -v, --version                Show version information and exit\n\n";
}

inline FsmcOptions parse_cli_args(int argc, char* argv[]) {
    FsmcOptions opts;
    bool end_of_options = false;

    for (int idx = 1; idx < argc; ++idx) {
        const std::string arg = argv[idx];

        if (end_of_options) {
            if (opts.input_path.empty()) {
                opts.input_path = arg;
            } else {
                opts.is_valid = false;
                opts.error_message = "Unexpected positional argument: " + arg;
                return opts;
            }
            continue;
        }
        if (arg == "--") {
            end_of_options = true;
            continue;
        }

        if (arg == "-h" || arg == "--help") {
            opts.show_help = true;
            return opts;
        }
        if (arg == "-v" || arg == "--version") {
            opts.show_version = true;
            return opts;
        }

        if (parse_common_compiler_arg(arg, idx, argc, argv, opts)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }

        // Output directory & stem & depfile
        if (match_opt_value(arg, idx, argc, argv, "-d", "--out-dir", opts.out_dir, opts.error_message) ||
            match_opt_value(arg, idx, argc, argv, "", "--stem", opts.stem, opts.error_message) ||
            match_opt_value(arg, idx, argc, argv, "", "--depfile", opts.depfile, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }
        if (arg == "--all-machines") {
            opts.all_machines = true;
            continue;
        }

        // Target language
        if (std::string tgt; match_opt_value(arg, idx, argc, argv, "-t", "--target", tgt, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            if (tgt == "cpp" || tgt == "cpp17") {
                opts.target_lang = "cpp";
            } else if (tgt == "c99" || tgt == "c") {
                opts.target_lang = "c99";
            } else {
                opts.is_valid = false;
                opts.error_message = "Unsupported target language: '" + tgt + "' (supported: 'cpp', 'c99')";
                return opts;
            }
            continue;
        }

        // Name & Namespace
        if (match_opt_value(arg, idx, argc, argv, "-n", "--name", opts.fsm_name, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "-N", "--namespace", opts.ns_name, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            opts.ns_explicit = true;
            continue;
        }

        // C++17 packaging options
        if (std::string lay; match_opt_value(arg, idx, argc, argv, "", "--layout", lay, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            if (lay != "single" && lay != "split") {
                opts.is_valid = false;
                opts.error_message = "Invalid value for --layout: '" + lay + "' (expected 'single' or 'split')";
                return opts;
            }
            opts.cpp_layout = std::move(lay);
            continue;
        }
        if (std::string rt; match_opt_value(arg, idx, argc, argv, "", "--runtime", rt, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            if (rt != "bundled" && rt != "external") {
                opts.is_valid = false;
                opts.error_message = "Invalid value for --runtime: '" + rt + "' (expected 'bundled' or 'external')";
                return opts;
            }
            opts.cpp_runtime = std::move(rt);
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "", "--runtime-header", opts.runtime_header, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            opts.cpp_runtime = "external";
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "", "--export-runtime", opts.export_runtime_dir,
                            opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }
        if (arg == "--c-abi") {
            opts.emit_c_abi = true;
            continue;
        }
        if (arg == "--manifest") {
            opts.emit_manifest = true;
            continue;
        }
        if (arg.rfind("--manifest=", 0) == 0) {
            opts.emit_manifest = true;
            opts.emit_manifest_file = arg.substr(11);
            continue;
        }
        if (arg == "--no-thread-safe") {
            opts.thread_safe = false;
            continue;
        }
        if (arg == "--freestanding") {
            opts.freestanding = true;
            opts.thread_safe = false;
            continue;
        }
        if (arg == "--no-stubs") {
            opts.include_stubs = false;
            continue;
        }
        if (arg == "--allow-diagram") {
            opts.allow_diagram_codegen = true;
            continue;
        }

        // Middle-end customization
        if (match_opt_value(arg, idx, argc, argv, "", "--passes", opts.custom_passes, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }
        if (arg == "--prune") {
            opts.prune_dead_states = true;
            continue;
        }
        if (arg == "--no-simplify") {
            opts.simplify_guards = false;
            continue;
        }
        if (arg == "--inline") {
            opts.inline_submachines = true;
            continue;
        }
        if (arg == "--strict") {
            opts.strict_determinism = true;
            continue;
        }
        if (arg == "--races") {
            opts.check_races = true;
            continue;
        }

        // Verification, check, and simulation
        if (arg == "--check") {
            opts.check_mode = true;
            continue;
        }
        if (arg == "-V" || arg == "--verify") {
            opts.verify_mode = true;
            continue;
        }
        if (std::string eng; match_opt_value(arg, idx, argc, argv, "", "--engine", eng, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            if (eng != "auto" && eng != "internal" && eng != "nuxmv") {
                opts.is_valid = false;
                opts.error_message =
                    "Invalid value for --engine: '" + eng + "' (expected 'auto', 'internal', or 'nuxmv')";
                return opts;
            }
            opts.verify_engine = std::move(eng);
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "", "--ltl", opts.ltl_spec, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            opts.verify_mode = true;
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "", "--ctl", opts.ctl_spec, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            opts.verify_mode = true;
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "", "--cex-gtest", opts.cex_gtest, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }
        if (arg == "--simulate") {
            opts.simulate_mode = true;
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "", "--trace", opts.trace_file, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            opts.simulate_mode = true;
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "", "--trace-out", opts.trace_out_file, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            opts.simulate_mode = true;
            continue;
        }

        // Auxiliary outputs
        if (arg == "--req-audit") {
            opts.req_audit = true;
            continue;
        }
        if (arg == "--rtm") {
            opts.rtm_requested = true;
            continue;
        }
        if (arg.rfind("--rtm=", 0) == 0) {
            opts.rtm_requested = true;
            opts.rtm_output_file = arg.substr(6);
            continue;
        }
        if (std::string rf; match_opt_value(arg, idx, argc, argv, "", "--rtm-format", rf, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            if (rf != "json" && rf != "JSON" && rf != "md" && rf != "MD" && rf != "markdown" && rf != "MARKDOWN") {
                opts.is_valid = false;
                opts.error_message = "Invalid value for --rtm-format: '" + rf + "' (expected 'json' or 'md')";
                return opts;
            }
            opts.rtm_format = std::move(rf);
            continue;
        }
        if (match_opt_value(arg, idx, argc, argv, "", "--harness", opts.emit_test_harness, opts.error_message) ||
            match_opt_value(arg, idx, argc, argv, "", "--emit-sidecar", opts.emit_sidecar, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }

        // Positional input file
        if (!arg.empty() && (arg[0] != '-' || arg == "-")) {
            if (opts.input_path.empty()) {
                opts.input_path = arg;
            } else {
                opts.is_valid = false;
                opts.error_message = "Unexpected positional argument: " + arg;
                return opts;
            }
            continue;
        }

        opts.is_valid = false;
        opts.error_message = "Unknown option: " + arg;
        return opts;
    }

    // Validate mutually exclusive primary modes
    int primary_modes = 0;
    if (opts.check_mode)
        ++primary_modes;
    if (opts.verify_mode)
        ++primary_modes;
    if (opts.simulate_mode)
        ++primary_modes;
    if (opts.emit_explicit)
        ++primary_modes;
    if (!opts.export_runtime_dir.empty())
        ++primary_modes;
    if (opts.list_machines)
        ++primary_modes;
    if (opts.list_passes)
        ++primary_modes;
    if (primary_modes > 1) {
        opts.is_valid = false;
        opts.error_message =
            "Primary modes (--check, --verify, --simulate, --emit, --export-runtime, --list-machines, --list-passes) "
            "are mutually exclusive.";
        return opts;
    }

    // Validate -o vs -d for multi-file codegen targets
    if (!opts.output_path.empty() && opts.output_path != "-" && opts.output_path != "/dev/stdout" &&
        opts.output_path != "/dev/null" && opts.output_path != "NUL") {
        if (!opts.out_dir.empty()) {
            opts.is_valid = false;
            opts.error_message = "Options -o/--output and -d/--out-dir are mutually exclusive.";
            return opts;
        }
        const bool is_multi_file =
            (opts.target_lang == "c99") || (opts.cpp_layout == "split") || opts.emit_c_abi || opts.all_machines;
        if (is_multi_file && primary_modes == 0) {
            opts.is_valid = false;
            opts.error_message =
                "Multi-file output (--target c99, --layout split, --c-abi, or --all-machines) requires -d/--out-dir "
                "<dir> [--stem <name>] instead of -o/--output.";
            return opts;
        }
    }

    return opts;
}

}  // namespace fsm::tools
