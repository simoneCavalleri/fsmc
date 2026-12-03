#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "tools/common/file_utils.hpp"

namespace fsm::tools {

/**
 * @brief Validates canonical emit/export format names shared between `fsmc` and `fsm-opt`.
 */
inline bool is_valid_emit_format(std::string_view fmt) noexcept {
    return fmt == "ir" || fmt == "sysml2" || fmt == "scxml" || fmt == "xstate" || fmt == "smv" || fmt == "stateflow" ||
           fmt == "cameo" || fmt == "plantuml" || fmt == "mermaid" || fmt == "dot";
}

/**
 * @struct CommonCliOptions
 * @brief Shared CLI configuration fields common to both `fsmc` and `fsm-opt`.
 */
struct CommonCliOptions {
    std::string input_path;
    std::string output_path;
    std::string format_override = "auto";
    std::string sidecar_file;
    std::vector<std::string> import_dirs;
    std::string state_def;
    bool list_machines = false;
    bool list_machines_json = false;
    std::string submachine_dir;
    std::string emit_format;
    bool emit_explicit = false;
    int opt_level = 1;  // -O0, -O1, -O2
    std::string diagnostic_format = "text";
    std::string pipe_through_cmd;
    std::vector<std::string> pass_plugins;
    bool warnings_as_errors = false;
    bool suppress_all_warnings = false;
    std::vector<std::string> suppressed_warning_codes;
    bool verbose = false;
    bool show_help = false;
    bool show_version = false;
    bool list_passes = false;
    bool is_valid = true;
    std::string error_message;
};

/**
 * @brief Uniformly matches a CLI flag that accepts a value via `-f <val>`, `--flag <val>`, or `--flag=<val>`.
 */
inline bool match_opt_value(std::string_view arg, int& i, int argc, char* argv[], std::string_view short_flag,
                            std::string_view long_flag, std::string& out_val, std::string& out_err) {
    if ((!short_flag.empty() && arg == short_flag) || (!long_flag.empty() && arg == long_flag)) {
        if (i + 1 >= argc) {
            out_err = "Missing argument for option: " + std::string(arg);
            return true;
        }
        out_val = argv[++i];
        return true;
    }
    if (!long_flag.empty() && arg.size() > long_flag.size() && arg.starts_with(long_flag) &&
        arg[long_flag.size()] == '=') {
        out_val = std::string(arg.substr(long_flag.size() + 1));
        return true;
    }
    if (!short_flag.empty() && arg.size() > short_flag.size() && arg.starts_with(short_flag) &&
        arg[short_flag.size()] == '=') {
        out_val = std::string(arg.substr(short_flag.size() + 1));
        return true;
    }
    return false;
}

/**
 * @brief Parses canonical CLI flags shared between `fsmc` and `fsm-opt`.
 */
inline bool parse_common_compiler_arg(std::string_view arg, int& i, int argc, char* argv[], CommonCliOptions& opts) {
    if (match_opt_value(arg, i, argc, argv, "-i", "--input", opts.input_path, opts.error_message)) {
        return true;
    }
    if (match_opt_value(arg, i, argc, argv, "-o", "--output", opts.output_path, opts.error_message)) {
        return true;
    }
    if (match_opt_value(arg, i, argc, argv, "-f", "--format", opts.format_override, opts.error_message)) {
        return true;
    }
    if (match_opt_value(arg, i, argc, argv, "-s", "--sidecar", opts.sidecar_file, opts.error_message)) {
        return true;
    }
    if (std::string inc_dir; match_opt_value(arg, i, argc, argv, "-I", "--import-dir", inc_dir, opts.error_message)) {
        if (opts.error_message.empty()) {
            opts.import_dirs.push_back(std::move(inc_dir));
        }
        return true;
    }
    if (arg.starts_with("-I") && arg.size() > 2 && arg[2] != '=') {
        opts.import_dirs.emplace_back(arg.substr(2));
        return true;
    }
    if (match_opt_value(arg, i, argc, argv, "", "--state-def", opts.state_def, opts.error_message)) {
        return true;
    }
    if (arg == "--list-machines") {
        opts.list_machines = true;
        return true;
    }
    if (arg == "--list-machines=json") {
        opts.list_machines = true;
        opts.list_machines_json = true;
        return true;
    }
    if (match_opt_value(arg, i, argc, argv, "", "--submachine-dir", opts.submachine_dir, opts.error_message)) {
        return true;
    }
    if (match_opt_value(arg, i, argc, argv, "-e", "--emit", opts.emit_format, opts.error_message)) {
        if (opts.error_message.empty()) {
            if (!is_valid_emit_format(opts.emit_format)) {
                opts.error_message =
                    "Unsupported emit format '" + opts.emit_format +
                    "'. Supported: ir, sysml2, scxml, xstate, smv, stateflow, cameo, plantuml, mermaid, dot.";
            } else {
                opts.emit_explicit = true;
            }
        }
        return true;
    }
    if (arg == "-O0") {
        opts.opt_level = 0;
        return true;
    }
    if (arg == "-O1") {
        opts.opt_level = 1;
        return true;
    }
    if (arg == "-O2") {
        opts.opt_level = 2;
        return true;
    }
    if (match_opt_value(arg, i, argc, argv, "", "--diagnostics", opts.diagnostic_format, opts.error_message)) {
        if (opts.error_message.empty() && !is_valid_diagnostic_format(opts.diagnostic_format)) {
            opts.error_message =
                "Invalid diagnostic format '" + opts.diagnostic_format + "'. Supported formats: text, json, github.";
        }
        return true;
    }
    if (match_opt_value(arg, i, argc, argv, "", "--pipe-through", opts.pipe_through_cmd, opts.error_message)) {
        return true;
    }
    if (std::string plugin_val;
        match_opt_value(arg, i, argc, argv, "", "--load-pass-plugin", plugin_val, opts.error_message)) {
        if (opts.error_message.empty()) {
            opts.pass_plugins.push_back(std::move(plugin_val));
        }
        return true;
    }
    if (arg == "-Werror") {
        opts.warnings_as_errors = true;
        return true;
    }
    if (arg == "-w") {
        opts.suppress_all_warnings = true;
        return true;
    }
    if (arg.starts_with("-Wno-") && arg.size() > 5) {
        opts.suppressed_warning_codes.emplace_back(arg.substr(5));
        return true;
    }
    if (arg == "--verbose") {
        opts.verbose = true;
        return true;
    }
    if (arg == "--list-passes") {
        opts.list_passes = true;
        return true;
    }
    return false;
}

}  // namespace fsm::tools
