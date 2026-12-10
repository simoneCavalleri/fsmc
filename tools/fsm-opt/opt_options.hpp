#pragma once

#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "fsm/middleend/pass_interface.hpp"
#include "tools/common/cli_utils.hpp"
#include "tools/common/file_utils.hpp"

namespace fsm::tools {

struct OptOptions : CommonCliOptions {
    std::string custom_passes;
    bool profile = false;
    bool verify_only = false;
    bool verify_ir = false;
    bool dump_pipeline = false;
    bool show_metrics = false;
    bool prune_dead = false;
    bool print_before_all = false;
    bool print_after_all = false;

    OptOptions() { emit_format = "ir"; }
};

inline void print_opt_help(const char* prog_name) {
    std::cout
        << "============================================================================\n"
        << " fsm-opt : Formal FSM Intermediate Representation (IR) Optimizer & Linter\n"
        << "============================================================================\n\n"
        << "Usage: " << prog_name << " [OPTIONS] <model_file>\n"
        << "       " << prog_name << " -i <model_file> -e <format> [-o <out_file>]\n\n"
        << "Input & Output Options:\n"
        << "  -i, --input <file>        Input model or IR file (or '-' for stdin)\n"
        << "  -o, --output <file>       Output file path (default: stdout)\n"
        << "  -f, --format <fmt>        Override input parser format (auto, sysml2, scxml, stateflow, smv, cameo,\n"
        << "                            plantuml, mermaid, dot, json, ir-json)\n"
        << "  -e, --emit <fmt>          Output format (default: 'ir'): ir, sysml2, scxml, xstate, smv, stateflow,\n"
        << "                            cameo, plantuml, mermaid, dot\n"
        << "  -s, --sidecar <file>      Companion typed manifest (.fsm.yaml/.fsm.json; auto-discovered if omitted)\n"
        << "  -I, --import-dir <dir>    SysML v2 package search directory (repeatable)\n"
        << "  --state-def <name>        Select a specific SysML v2 'state def' in multi-machine files\n"
        << "  --list-machines[=json]    List all 'state def' machines in a SysML v2 file and exit\n"
        << "  --submachine-dir <dir>    Search directory for external submachine files\n\n"
        << "IR Optimization & Pass Pipeline:\n"
        << "  -O0, -O1, -O2             Optimization level when --passes is not specified (default: -O1)\n"
        << "  -p, --passes <p1,p2,...>  Execute an explicit comma-separated pass pipeline\n"
        << "  --list-passes             List all available Middle-End passes and exit\n"
        << "  --dump-pipeline           Print scheduled pass pipeline DAG, prerequisites, and invalidations\n"
        << "  --verify-ir               Verify FsmGraphOps::is_well_formed(ir) after every pass\n"
        << "  --prune                   Enable dead state and dead transition pruning pass\n"
        << "  --print-before-all        Print IR JSON before running passes\n"
        << "  --print-after-all         Print IR JSON after running passes\n"
        << "  --pipe-through <cmd>      Filter canonical IR JSON through an external command\n"
        << "  --load-pass-plugin <path> Load a custom pass plugin shared library (.so)\n\n"
        << "Analysis, Verification & Diagnostics:\n"
        << "  --metrics                 Display formal graph complexity, states, and transition metrics\n"
        << "  --profile                 Print PassManager execution times and optimization stats\n"
        << "  -V, --verify              Run formal verification and exit without emitting IR\n"
        << "  --diagnostics <fmt>       Diagnostic output format: 'text' (default), 'json', or 'github'\n"
        << "  -Werror                   Treat all diagnostic warnings as fatal errors\n"
        << "  -w                        Suppress all warnings\n"
        << "  -Wno-<code>               Suppress warnings with the given diagnostic code (repeatable)\n"
        << "  --verbose                 Print status summaries to stderr\n"
        << "  -h, --help                Show this help message and exit\n"
        << "  -v, --version             Show version information and exit\n\n"
        << "Examples:\n"
        << "  " << prog_name << " -i model.sysml -O2 -e ir -o model.ir.json\n"
        << "  " << prog_name << " -i model.sysml --passes=guard-simplification,dead-state-pruning\n"
        << "  " << prog_name << " -i controller.puml -e smv -o controller.smv\n"
        << "  " << prog_name << " -i aerospace.sysml --metrics -V\n\n";
}

inline void print_available_passes() {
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

inline OptOptions parse_opt_args(int argc, char* argv[]) {
    OptOptions opts;
    bool end_of_options = false;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (end_of_options) {
            if (opts.input_path.empty()) {
                opts.input_path = arg;
            } else {
                opts.is_valid = false;
                opts.error_message = "Unexpected positional argument: " + std::string(arg);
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
        if (parse_common_compiler_arg(arg, i, argc, argv, opts)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
            continue;
        }
        if (match_opt_value(arg, i, argc, argv, "-p", "--passes", opts.custom_passes, opts.error_message)) {
            if (!opts.error_message.empty()) {
                opts.is_valid = false;
                return opts;
            }
        } else if (arg == "--prune") {
            opts.prune_dead = true;
        } else if (arg == "--print-before-all") {
            opts.print_before_all = true;
        } else if (arg == "--print-after-all") {
            opts.print_after_all = true;
        } else if (arg == "--metrics") {
            opts.show_metrics = true;
        } else if (arg == "--profile") {
            opts.profile = true;
        } else if (arg == "--dump-pipeline") {
            opts.dump_pipeline = true;
        } else if (arg == "--verify-ir") {
            opts.verify_ir = true;
        } else if (arg == "-V" || arg == "--verify") {
            opts.verify_only = true;
        } else if (!arg.starts_with("-") || arg == "-") {
            if (opts.input_path.empty()) {
                opts.input_path = arg;
            } else {
                opts.is_valid = false;
                opts.error_message = "Unexpected positional argument: " + std::string(arg);
                return opts;
            }
        } else {
            opts.is_valid = false;
            opts.error_message = "Unknown option: " + std::string(arg);
            return opts;
        }
    }

    return opts;
}

}  // namespace fsm::tools
