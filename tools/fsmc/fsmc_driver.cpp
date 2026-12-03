#include "tools/fsmc/fsmc_driver.hpp"

#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "fsm/backend/cpp/runtime_exporter.hpp"
#include "fsm/diagnostic/diagnostic_engine.hpp"
#include "fsm/frontend/common/companion_manifest_parser.hpp"
#include "fsm/frontend/common/parser_factory.hpp"
#include "fsm/frontend/common/parser_interface.hpp"
#include "fsm/frontend/diagram/common/diagram_contract_combiner.hpp"
#include "fsm/frontend/directive/ltl_parser.hpp"
#include "fsm/frontend/formal/sysml2/sysml2_parser.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/middleend/pass_manager.hpp"
#include "tools/common/file_utils.hpp"
#include "tools/fsmc/driver_internal.hpp"
#include "tools/fsmc/fsmc_options.hpp"

namespace fsm::tools {

using namespace fsm::ir;
using namespace fsm::diagnostic;
using namespace fsm::frontend;
using namespace fsm::middleend;
using namespace fsm::backend::cpp;
using namespace driver_detail;

namespace {

std::vector<std::string> split_comma_list(std::string_view s) {
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream ss((std::string(s)));
    while (std::getline(ss, token, ',')) {
        if (!token.empty()) {
            tokens.push_back(token);
        }
    }
    return tokens;
}

std::unique_ptr<IPass> create_submachine_pass(const FsmcOptions& opts,
                                              std::shared_ptr<std::vector<std::string>> loaded_submachines) {
    return PassManager::create_pass_by_name(
        "submachine-inlining", "",
        create_filesystem_submachine_resolver(opts.input_path, opts.submachine_dir, std::move(loaded_submachines)));
}

std::optional<int> validate_cli_and_early_exit(const FsmcOptions& opts) {
    if (opts.show_help) {
        print_help("fsmc");
        return 0;
    }

    if (opts.show_version) {
        std::cout << "fsmc version 0.16.0 (Universal State Machine Compiler & Optimization Infrastructure)\n";
        return 0;
    }

    if (opts.list_passes) {
        print_fsmc_available_passes();
        return 0;
    }

    if (!opts.is_valid) {
        std::cerr << "Error: " << opts.error_message << "\n";
        std::cerr << "Use 'fsmc --help' for usage information.\n";
        return 1;
    }

    // Validate mutually exclusive primary modes
    int primary_modes = 0;
    if (opts.check_mode) {
        ++primary_modes;
    }
    if (opts.verify_mode) {
        ++primary_modes;
    }
    if (opts.simulate_mode) {
        ++primary_modes;
    }
    if (opts.emit_explicit) {
        ++primary_modes;
    }
    if (!opts.export_runtime_dir.empty()) {
        ++primary_modes;
    }
    if (opts.list_machines) {
        ++primary_modes;
    }
    if (primary_modes > 1) {
        std::cerr << "Error: Mutually exclusive primary modes specified (choose only one of: "
                     "--check, -V/--verify, --simulate, -e/--emit, --export-runtime, --list-machines).\n";
        return 1;
    }

    // Validate output destination conflicts
    if (!opts.out_dir.empty() && !opts.output_path.empty()) {
        std::cerr << "Error: Cannot specify both '-o/--output' and '-d/--out-dir'.\n";
        return 1;
    }
    if (opts.all_machines && opts.out_dir.empty()) {
        std::cerr << "Error: '--all-machines' requires '-d/--out-dir <dir>'.\n";
        return 1;
    }
    if (!opts.output_path.empty() && !is_stdout_path(opts.output_path) && opts.output_path != "/dev/null" &&
        opts.output_path != "NUL" && !opts.emit_explicit && !opts.verify_mode && !opts.check_mode &&
        !opts.simulate_mode) {
        if (opts.target_lang == "c99") {
            std::cerr << "Error: Target 'c99' emits multiple files (<stem>.h + <stem>.c); use '-d/--out-dir <dir> "
                         "[--stem <name>]' instead of '-o'.\n";
            return 1;
        }
        if (opts.cpp_layout == "split") {
            std::cerr << "Error: '--layout split' emits multiple files (<stem>_ports.hpp + <stem>_fsm.hpp); use "
                         "'-d/--out-dir <dir> [--stem <name>]' instead of '-o'.\n";
            return 1;
        }
        if (opts.emit_c_abi) {
            std::cerr << "Error: '--c-abi' emits multiple files (<stem>_c.h + <stem>_c.cpp); use '-d/--out-dir <dir> "
                         "[--stem <name>]' instead of '-o'.\n";
            return 1;
        }
    }

    // Validate all CLI path arguments to reject null bytes
    auto validate_arg_path = [](const std::string& path_str, const std::string& arg_name) -> bool {
        if (is_stdin_path(path_str) || is_stdout_path(path_str)) {
            return true;
        }
        if (!path_str.empty() && !is_valid_path_string(path_str)) {
            std::cerr << "Error: Illegal character in " << arg_name << " path: " << path_str << "\n";
            return false;
        }
        return true;
    };

    if (!validate_arg_path(opts.input_path, "--input") || !validate_arg_path(opts.output_path, "--output") ||
        !validate_arg_path(opts.out_dir, "--out-dir") || !validate_arg_path(opts.depfile, "--depfile") ||
        !validate_arg_path(opts.sidecar_file, "--sidecar") || !validate_arg_path(opts.rtm_output_file, "--rtm") ||
        !validate_arg_path(opts.emit_sidecar, "--emit-sidecar") ||
        !validate_arg_path(opts.emit_test_harness, "--harness") ||
        !validate_arg_path(opts.export_runtime_dir, "--export-runtime") ||
        !validate_arg_path(opts.submachine_dir, "--submachine-dir")) {
        return 1;
    }

    // Export standalone runtime if requested
    if (!opts.export_runtime_dir.empty()) {
        std::string err;
        if (!RuntimeExporter::export_runtime(opts.export_runtime_dir, err)) {
            std::cerr << "Error: " << err << "\n";
            return 1;
        }
        return 0;
    }

    if (opts.input_path.empty()) {
        std::cerr << "Error: No input model file specified.\n";
        std::cerr << "Use 'fsmc --help' for usage information.\n";
        return 1;
    }

    return std::nullopt;
}

bool load_and_parse_model(const FsmcOptions& opts, std::string& content, fsm::ir::FsmIr& model,
                          std::unique_ptr<IParser>& parser, bool& has_sidecar, std::vector<std::string>& dep_files) {
    if (content.empty()) {
        std::string read_err;
        content = read_file_content(opts.input_path, read_err);
        if (!read_err.empty()) {
            std::cerr << "Error: " << read_err << "\n";
            return false;
        }
    }
    if (!is_stdin_path(opts.input_path)) {
        dep_files.push_back(opts.input_path);
    }

    std::string resolved_format = opts.format_override;
    if (is_stdin_path(opts.input_path) && (resolved_format.empty() || resolved_format == "auto")) {
        std::string detected = ParserFactory::detect_format_from_content(content);
        if (!detected.empty()) {
            resolved_format = detected;
        }
    }

    parser = ParserFactory::create(opts.input_path, resolved_format);
    if (!parser) {
        std::cerr << "Error: Could not instantiate parser for input: " << opts.input_path << "\n";
        return false;
    }

    if (auto* sysml_parser = dynamic_cast<fsm::frontend::formal::Sysml2Parser*>(parser.get())) {
        fsm::frontend::formal::Sysml2ParseOptions s_opts;
        s_opts.import_dirs = opts.import_dirs;
        s_opts.target_state_def = opts.state_def;
        if (!is_stdin_path(opts.input_path)) {
            s_opts.source_file = opts.input_path;
        }
        sysml_parser->set_options(std::move(s_opts));
        // Record sibling/import-dir .sysml files referenced by `import` for depfile accuracy
        if (!opts.depfile.empty()) {
            std::vector<fs::path> search_dirs;
            if (!is_stdin_path(opts.input_path)) {
                auto p = fs::path(opts.input_path).parent_path();
                if (!p.empty()) {
                    search_dirs.push_back(p);
                }
            }
            for (const auto& d : opts.import_dirs) {
                search_dirs.emplace_back(d);
            }
            for (const auto& dir : search_dirs) {
                std::error_code ec;
                if (fs::exists(dir, ec) && fs::is_directory(dir, ec)) {
                    for (const auto& entry : fs::directory_iterator(dir, ec)) {
                        if (entry.is_regular_file(ec) && entry.path().extension() == ".sysml") {
                            dep_files.push_back(entry.path().string());
                        }
                    }
                }
            }
        }
    }

    fsm::diagnostic::SourceManager source_manager;
    source_manager.register_source(opts.input_path, content);

    fsm::diagnostic::DiagnosticEngine parse_diag;
    const auto parse_fmt = parse_diagnostic_format(opts.diagnostic_format);
    if (!parser->parse(content, model, parse_diag)) {
        parse_diag.filter_warnings(opts.suppress_all_warnings, opts.suppressed_warning_codes);
        if (parse_fmt == DiagnosticFormat::Text) {
            std::cerr << "Syntax Error in " << opts.input_path << ":\n";
        }
        std::cerr << parse_diag.render_to_format(parse_fmt, content, &source_manager);
        return false;
    }
    for (const auto& warn : model.parse_warnings) {
        parse_diag.report(Diagnostic::warning("W_UNKNOWN_DIRECTIVE", warn));
    }
    parse_diag.filter_warnings(opts.suppress_all_warnings, opts.suppressed_warning_codes);
    if (!parse_diag.get_diagnostics().empty()) {
        std::cerr << parse_diag.render_to_format(parse_fmt, content, &source_manager);
    }

    // Companion sidecar manifest (--sidecar <file> or auto-discovery)
    std::string sidecar_path = opts.sidecar_file;
    if (sidecar_path.empty() && !is_stdin_path(opts.input_path)) {
        fs::path p(opts.input_path);
        std::string stem = p.stem().string();
        fs::path dir = p.parent_path();
        std::vector<std::string> candidates = {
            (dir / (stem + ".fsm.yaml")).string(), (dir / (stem + ".fsm.yml")).string(),
            (dir / (stem + ".fsm.json")).string(), (dir / (stem + ".yaml")).string(), (dir / (stem + ".yml")).string()};
        for (const auto& candidate : candidates) {
            if (fs::exists(candidate)) {
                sidecar_path = candidate;
                break;
            }
        }
    }

    has_sidecar = false;
    if (!sidecar_path.empty()) {
        std::string sidecar_read_err;
        std::string sidecar_content = read_file_content(sidecar_path, sidecar_read_err);
        if (!sidecar_read_err.empty()) {
            std::cerr << "Warning: Could not read sidecar file '" << sidecar_path << "': " << sidecar_read_err << "\n";
        } else {
            CompanionManifest manifest;
            std::string parse_manifest_err;
            if (CompanionManifestParser::parse(sidecar_content, manifest, parse_manifest_err)) {
                std::string combine_err;
                if (!fsm::frontend::diagram::DiagramContractCombiner::combine(model, manifest, combine_err)) {
                    std::cerr << "Error combining companion manifest '" << sidecar_path << "': " << combine_err << "\n";
                    return false;
                }
                has_sidecar = true;
                dep_files.push_back(sidecar_path);
                if (opts.verbose) {
                    std::cerr << "info: Loaded companion manifest: '" << sidecar_path << "'\n";
                }
            } else {
                std::cerr << "Warning: Failed to parse companion manifest '" << sidecar_path
                          << "': " << parse_manifest_err << "\n";
            }
        }
    }

    // Untyped diagram safety gate
    if (parser->kind() == FrontendKind::Diagram && !has_sidecar) {
        const bool suppress_w0301 =
            opts.suppress_all_warnings ||
            std::find(opts.suppressed_warning_codes.begin(), opts.suppressed_warning_codes.end(), "W0301") !=
                opts.suppressed_warning_codes.end();
        if (!suppress_w0301) {
            std::cerr << "warning[W0301]: Untyped or inferred symbol in diagram source: '" << opts.input_path << "'\n";
        }
        if (!opts.allow_diagram_codegen && !opts.verify_mode && !opts.check_mode && !opts.simulate_mode &&
            !opts.emit_explicit && !opts.rtm_requested && opts.emit_sidecar.empty() && opts.emit_test_harness.empty()) {
            std::cerr << "\n[ERROR] Direct code generation blocked: '" << opts.input_path
                      << "' is a visual diagram format (" << parser->format_name()
                      << ").\nPass '--sidecar <manifest.yaml>' or '--allow-diagram' to allow code "
                         "generation, or use '--check' / '--verify' / '-e <fmt>'.\n";
            return false;
        }
    }

    // Configure metadata
    if (!opts.fsm_name.empty()) {
        model.name = opts.fsm_name;
    } else if (model.name.empty() || model.name == "MyStateMachine") {
        model.name = infer_fsm_name_from_file(opts.input_path);
    }
    if (opts.ns_explicit) {
        model.package = opts.ns_name;
    } else if (model.package.empty() && !opts.ns_name.empty()) {
        model.package = opts.ns_name;
    }

    // Inject ad-hoc LTL/CTL properties
    if (!opts.ltl_spec.empty()) {
        fsm::ir::FormalProperty prop("cli_ltl_property", fsm::ir::PropertyKind::Safety, opts.ltl_spec,
                                     "CLI specified LTL specification");
        auto parsed_ast = fsm::frontend::directive::LtlPropertyParser::parse(opts.ltl_spec);
        if (parsed_ast) {
            prop.ast = std::move(parsed_ast);
        } else {
            std::cerr << "Error: Syntax error in LTL formula: " << opts.ltl_spec << "\n";
            return false;
        }
        model.add_property(std::move(prop));
    }
    if (!opts.ctl_spec.empty()) {
        fsm::ir::FormalProperty prop("cli_ctl_property", fsm::ir::PropertyKind::Safety, opts.ctl_spec,
                                     "CLI specified CTL specification");
        auto parsed_ast = fsm::frontend::directive::LtlPropertyParser::parse(opts.ctl_spec);
        if (parsed_ast) {
            prop.ast = std::move(parsed_ast);
        } else {
            std::cerr << "Error: Syntax error in CTL formula: " << opts.ctl_spec << "\n";
            return false;
        }
        model.add_property(std::move(prop));
    }

    if (opts.req_audit) {
        const bool code_to_stdout = !opts.verify_mode && !opts.check_mode && opts.out_dir.empty() &&
                                    (opts.output_path.empty() || is_stdout_path(opts.output_path));
        perform_req_audit(model, code_to_stdout ? std::cerr : std::cout);
    }
    return true;
}

bool run_middleend_pipeline(const FsmcOptions& opts, const std::string& content, fsm::ir::FsmIr& model,
                            DiagnosticEngine& middleend_diag, DiagnosticFormat diag_fmt,
                            std::vector<std::string>& dep_files) {
    PassManager pm;
    auto loaded_submachines = std::make_shared<std::vector<std::string>>();

    if (!opts.custom_passes.empty()) {
        auto submachine_resolver =
            create_filesystem_submachine_resolver(opts.input_path, opts.submachine_dir, loaded_submachines);
        for (const auto& p_name : split_comma_list(opts.custom_passes)) {
            if (auto pass = PassManager::create_pass_by_name(p_name, opts.pipe_through_cmd, submachine_resolver)) {
                pm.add_pass(std::move(pass));
            } else {
                middleend_diag.report(
                    Diagnostic::warning("W_UNKNOWN_PASS", "Unrecognized pass name: '" + p_name + "'. Skipping."));
            }
        }
    } else {
        // Unified canonical middle-end pipeline controlled by -O0 / -O1 / -O2
        if (!opts.emit_explicit || opts.opt_level > 0) {
            pm.add_pass(PassManager::create_pass_by_name("hierarchy-canonicalization"));
        }
        if (opts.verify_mode || opts.check_mode || !opts.emit_explicit) {
            pm.add_pass(PassManager::create_pass_by_name("semantic-validation"));
        }
        if (opts.opt_level > 0 && opts.simplify_guards) {
            pm.add_pass(PassManager::create_pass_by_name("guard-simplification"));
        }
        if (opts.strict_determinism) {
            pm.add_pass(PassManager::create_pass_by_name("determinism-enforcement"));
        }
        if (opts.inline_submachines) {
            pm.add_pass(create_submachine_pass(opts, loaded_submachines));
        }
        if (opts.check_races) {
            pm.add_pass(PassManager::create_pass_by_name("orthogonal-interference"));
        }
        if (opts.opt_level > 0) {
            if (opts.prune_dead_states || opts.opt_level >= 2) {
                pm.add_pass(PassManager::create_pass_by_name("constant-folding"));
                pm.add_pass(PassManager::create_pass_by_name("dead-state-pruning"));
                pm.add_pass(PassManager::create_pass_by_name("dead-action-elimination"));
                pm.add_pass(PassManager::create_pass_by_name("common-action-factoring"));
                pm.add_pass(PassManager::create_pass_by_name("transition-fusion"));
            }
            pm.add_pass(PassManager::create_pass_by_name("connective-junction-chaining"));
            pm.add_pass(PassManager::create_pass_by_name("choice-completeness"));
            pm.add_pass(PassManager::create_pass_by_name("choice-inlining"));
            pm.add_pass(PassManager::create_pass_by_name("sampled-change-trigger"));
            pm.add_pass(PassManager::create_pass_by_name("timed-deadlock"));
            pm.add_pass(PassManager::create_pass_by_name("efsm-data-path"));
            if (opts.prune_dead_states || opts.opt_level >= 2) {
                pm.add_pass(PassManager::create_pass_by_name("register-liveness"));
            }
            pm.add_pass(PassManager::create_pass_by_name("guard-satisfiability"));
            pm.add_pass(PassManager::create_pass_by_name("livelock-analysis"));
            pm.add_pass(PassManager::create_pass_by_name("priority-conflict-check"));
            pm.add_pass(PassManager::create_pass_by_name("timed-invariants-verifier"));
            pm.add_pass(PassManager::create_pass_by_name("event-queue-bound"));
            pm.add_pass(PassManager::create_pass_by_name("wcet-analysis"));
            if (opts.verify_mode) {
                pm.add_pass(PassManager::create_pass_by_name("history-lowering"));
                pm.add_pass(PassManager::create_pass_by_name("fork-join-lowering"));
                pm.add_pass(PassManager::create_pass_by_name("orthogonal-product"));
            }
            if (opts.verify_mode || opts.check_mode || !opts.emit_explicit) {
                pm.add_pass(PassManager::create_pass_by_name("safety-verifier"));
                if (!opts.verify_mode && !opts.check_mode) {
                    pm.add_pass(PassManager::create_pass_by_name("model-checking"));
                }
            }
        }
    }

    for (const auto& plugin_path : opts.pass_plugins) {
        DiagnosticEngine plugin_diag;
        if (!pm.load_plugin(plugin_path, plugin_diag)) {
            std::cerr << plugin_diag.render_to_format(diag_fmt, content);
            return false;
        }
    }
    if (!opts.pipe_through_cmd.empty() && opts.custom_passes.empty()) {
        pm.add_pass(PassManager::create_pass_by_name("pipe-through", opts.pipe_through_cmd));
    }

    const bool ok = pm.run(model, middleend_diag);
    for (const auto& sub_f : *loaded_submachines) {
        dep_files.push_back(sub_f);
    }

    middleend_diag.filter_warnings(opts.suppress_all_warnings, opts.suppressed_warning_codes);

    if (!ok && !opts.verify_mode) {
        std::cerr << middleend_diag.render_to_format(diag_fmt, content);
        return false;
    }

    if (opts.warnings_as_errors && (middleend_diag.has_warnings() || middleend_diag.has_errors()) &&
        !opts.verify_mode) {
        if (diag_fmt == DiagnosticFormat::Text) {
            std::cerr << "\n[ERROR] -Werror enabled: compilation failed due to middle-end warnings/errors:\n";
        }
        std::cerr << middleend_diag.render_to_format(diag_fmt, content);
        return false;
    }
    if (!middleend_diag.get_diagnostics().empty() && !opts.verify_mode) {
        // In non-verbose mode, only print warnings/errors (omit informational notes when writing to files)
        const bool has_non_info = middleend_diag.has_warnings() || middleend_diag.has_errors();
        if (opts.verbose || has_non_info || diag_fmt != DiagnosticFormat::Text) {
            std::cerr << middleend_diag.render_to_format(diag_fmt, content);
        }
    }
    return true;
}

int run_single_machine(const FsmcOptions& opts, std::string content, DiagnosticFormat diag_fmt,
                       std::vector<std::string>& all_outputs, std::vector<std::string>& all_deps) {
    fsm::ir::FsmIr model;
    std::unique_ptr<IParser> parser;
    bool has_sidecar = false;
    if (!load_and_parse_model(opts, content, model, parser, has_sidecar, all_deps)) {
        return 1;
    }

    DiagnosticEngine middleend_diag;
    if (!run_middleend_pipeline(opts, content, model, middleend_diag, diag_fmt, all_deps)) {
        return 1;
    }

    if (auto aux_rc = handle_auxiliary_modes(opts, model, middleend_diag, all_outputs); aux_rc.has_value()) {
        return *aux_rc;
    }

    return emit_target_code(opts, content, model, *parser, has_sidecar, diag_fmt, all_outputs);
}

}  // namespace

int FsmcDriver::run(const FsmcOptions& opts) {
    if (auto early_rc = validate_cli_and_early_exit(opts); early_rc.has_value()) {
        return *early_rc;
    }

    const DiagnosticFormat diag_fmt = parse_diagnostic_format(opts.diagnostic_format);

    if (opts.list_machines) {
        std::string read_err;
        std::string raw = read_file_content(opts.input_path, read_err);
        if (!read_err.empty()) {
            std::cerr << "Error: " << read_err << "\n";
            return 1;
        }
        const auto names = fsm::frontend::formal::Sysml2Parser::list_state_defs(raw);
        if (opts.list_machines_json || opts.diagnostic_format == "json") {
            std::cout << "[";
            for (std::size_t i = 0; i < names.size(); ++i) {
                if (i > 0) {
                    std::cout << ", ";
                }
                std::cout << "\"" << names[i] << "\"";
            }
            std::cout << "]\n";
        } else {
            for (const auto& n : names) {
                std::cout << n << "\n";
            }
        }
        return 0;
    }

    std::vector<std::string> generated_outputs;
    std::vector<std::string> dep_files;

    if (opts.all_machines) {
        std::string read_err;
        std::string raw = read_file_content(opts.input_path, read_err);
        if (!read_err.empty()) {
            std::cerr << "Error: " << read_err << "\n";
            return 1;
        }
        const auto machines = fsm::frontend::formal::Sysml2Parser::list_state_defs(raw);
        if (machines.empty()) {
            std::cerr << "Error: No 'state def' machines found in '" << opts.input_path << "'.\n";
            return 1;
        }
        for (const auto& m_name : machines) {
            FsmcOptions per_opts = opts;
            per_opts.state_def = m_name;
            per_opts.stem = to_snake_case_stem(m_name);
            per_opts.all_machines = false;
            int rc = run_single_machine(per_opts, raw, diag_fmt, generated_outputs, dep_files);
            if (rc != 0) {
                return rc;
            }
        }
    } else {
        int rc = run_single_machine(opts, "", diag_fmt, generated_outputs, dep_files);
        if (rc != 0) {
            return rc;
        }
    }

    if (!opts.depfile.empty() && !generated_outputs.empty()) {
        std::string dep_err;
        if (!write_depfile(opts.depfile, generated_outputs, dep_files, dep_err)) {
            std::cerr << "Error writing depfile '" << opts.depfile << "': " << dep_err << "\n";
            return 1;
        }
    }
    return 0;
}

}  // namespace fsm::tools
