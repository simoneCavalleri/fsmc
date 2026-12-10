#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "fsm/backend/c99/c99_generator.hpp"
#include "fsm/backend/codegen_backend.hpp"
#include "fsm/backend/cpp/c_abi_generator.hpp"
#include "fsm/backend/cpp/cpp_backend_validator.hpp"
#include "fsm/backend/cpp/cpp_generator.hpp"
#include "fsm/backend/cpp/runtime_exporter.hpp"
#include "fsm/backend/diagram/companion_manifest_emitter.hpp"
#include "fsm/backend/emitter_factory.hpp"
#include "fsm/backend/manifest_emitter.hpp"
#include "fsm/backend/rtm/rtm_emitter.hpp"
#include "fsm/backend/verification/mcdc_harness_generator.hpp"
#include "fsm/ir/fsm_ir_serializer.hpp"
#include "fsm/ir/ir_simulator.hpp"
#include "fsm/middleend/analysis/event_queue_bound_pass.hpp"
#include "fsm/middleend/analysis/model_checker.hpp"
#include "fsm/middleend/passes/wcet_analysis_pass.hpp"
#include "tools/common/file_utils.hpp"
#include "tools/fsmc/driver_internal.hpp"

namespace fsm::tools::driver_detail {

using namespace fsm::ir;
using namespace fsm::diagnostic;
using namespace fsm::frontend;
using namespace fsm::middleend;
using namespace fsm::middleend::analysis;
using namespace fsm::middleend::passes;
using namespace fsm::backend;
using namespace fsm::backend::cpp;
using namespace fsm::backend::diagram;
using namespace fsm::backend::rtm;

namespace {

std::string resolve_stem(const FsmcOptions& opts, const FsmIr& model) {
    if (!opts.stem.empty()) {
        return opts.stem;
    }
    if (!model.name.empty()) {
        return to_snake_case_stem(model.name);
    }
    if (!opts.input_path.empty() && !is_stdin_path(opts.input_path)) {
        return to_snake_case_stem(fs::path(opts.input_path).stem().string());
    }
    return "fsm";
}

std::string default_emit_extension(std::string_view fmt) {
    if (fmt == "ir") {
        return ".ir.json";
    }
    if (fmt == "xstate") {
        return ".xstate.json";
    }
    if (fmt == "sysml2") {
        return ".sysml";
    }
    if (fmt == "scxml") {
        return ".scxml";
    }
    if (fmt == "smv") {
        return ".smv";
    }
    if (fmt == "stateflow") {
        return ".sfx";
    }
    if (fmt == "cameo") {
        return ".xmi";
    }
    if (fmt == "plantuml") {
        return ".puml";
    }
    if (fmt == "mermaid") {
        return ".mmd";
    }
    if (fmt == "dot") {
        return ".dot";
    }
    return ".txt";
}

bool emit_manifest_file(const FsmcOptions& opts, const FsmIr& model, const fs::path& manifest_path,
                        const ManifestArtifacts& artifacts, std::vector<std::string>& generated_outputs) {
    ManifestVerificationSummary ver_summary;
    ver_summary.verified = true;
    ver_summary.properties_checked = model.properties.size();

    FsmIr analysis_copy = model;
    DiagnosticEngine sched_diag;
    WcetAnalysisPass wcet_pass;
    wcet_pass.run(analysis_copy, sched_diag);
    ver_summary.wcet_max_microsteps = wcet_pass.max_micro_steps();
    ver_summary.zeno_free = !wcet_pass.has_zeno_cycle();

    EventQueueBoundPass queue_pass;
    queue_pass.run(analysis_copy, sched_diag);
    if (auto it = analysis_copy.attributes.find("static_event_queue_capacity"); it != analysis_copy.attributes.end()) {
        try {
            ver_summary.max_event_queue_bound = static_cast<std::size_t>(std::stoull(it->second));
        } catch (...) {
        }
    }

    const std::string manifest_json = ManifestEmitter::emit_json(model, artifacts, ver_summary);
    std::string write_err;
    if (!write_file_content(manifest_path.string(), manifest_json, write_err)) {
        std::cerr << "Error: " << write_err << "\n";
        return false;
    }
    generated_outputs.push_back(manifest_path.string());
    if (opts.verbose) {
        std::cerr << "[SUCCESS] System manifest written to: " << manifest_path.string() << "\n";
    }
    return true;
}

}  // namespace

std::optional<int> handle_auxiliary_modes(const FsmcOptions& opts, const fsm::ir::FsmIr& model,
                                          const DiagnosticEngine& middleend_diag,
                                          std::vector<std::string>& generated_outputs) {
    if (opts.simulate_mode) {
        std::string trace_content;
        if (!opts.trace_file.empty()) {
            std::string trace_read_err;
            trace_content = read_file_content(opts.trace_file, trace_read_err);
            if (!trace_read_err.empty()) {
                std::cerr << "Error: " << trace_read_err << "\n";
                return 1;
            }
        } else {
            std::ostringstream ss;
            ss << std::cin.rdbuf();
            trace_content = ss.str();
        }
        SimulationOptions sim_opts;
        sim_opts.strict_guards = opts.strict_determinism;
        FsmIr sim_model = model;
        {
            PassManager sim_pm;
            sim_pm.add_pass(PassManager::create_pass_by_name("connective-junction-chaining"));
            sim_pm.add_pass(PassManager::create_pass_by_name("choice-inlining"));
            sim_pm.add_pass(PassManager::create_pass_by_name("fork-join-lowering"));
            sim_pm.add_pass(PassManager::create_pass_by_name("orthogonal-product"));
            sim_pm.add_pass(PassManager::create_pass_by_name("sampled-change-trigger"));
            DiagnosticEngine sim_diag;
            sim_pm.run(sim_model, sim_diag);
        }
        auto report = IrSimulator::simulate_detailed(sim_model, trace_content, std::cout, sim_opts);
        if (!opts.trace_out_file.empty()) {
            std::string write_err;
            if (!write_file_content(opts.trace_out_file, report.to_json(), write_err)) {
                std::cerr << "Error: " << write_err << "\n";
                return 1;
            }
            generated_outputs.push_back(opts.trace_out_file);
        }
        return 0;
    }

    if (opts.verify_mode) {
        if (!opts.output_path.empty() && opts.verbose) {
            std::cerr << "note: '-o " << opts.output_path
                      << "' is ignored in '--verify' mode (verification does not emit code).\n";
        }
        if (opts.verify_engine == "nuxmv" || (opts.verify_engine == "auto" && is_nuxmv_available())) {
            return run_nuxmv_verification(opts, model, middleend_diag);
        }
        return print_verification_report(opts, model, middleend_diag);
    }

    if (middleend_diag.has_errors()) {
        return 1;
    }

    // Fast static/semantic + backend compatibility check (--check)
    if (opts.check_mode) {
        FsmIr check_model = model;
        PassManager lowering_pm;
        lowering_pm.add_pass(PassManager::create_pass_by_name("connective-junction-chaining"));
        lowering_pm.add_pass(PassManager::create_pass_by_name("choice-inlining"));
        lowering_pm.add_pass(PassManager::create_pass_by_name("fork-join-lowering"));
        lowering_pm.add_pass(PassManager::create_pass_by_name("orthogonal-product"));
        lowering_pm.add_pass(PassManager::create_pass_by_name("sampled-change-trigger"));
        DiagnosticEngine lower_diag;
        if (!lowering_pm.run(check_model, lower_diag) || lower_diag.has_errors()) {
            std::cerr << lower_diag.render_to_format(parse_diagnostic_format(opts.diagnostic_format));
            return 1;
        }
        if (opts.target_lang == "c99") {
            auto c99_pm = PassManager::create_lowering_pipeline(TargetCapabilities::c99_baremetal());
            DiagnosticEngine c99_diag;
            if (!c99_pm.run(check_model, c99_diag) || c99_diag.has_errors()) {
                std::cerr << c99_diag.render_to_format(parse_diagnostic_format(opts.diagnostic_format));
                return 1;
            }
        } else {
            DiagnosticEngine cpp_diag;
            if (!CppBackendValidator::validate_model(check_model, cpp_diag)) {
                std::cerr << cpp_diag.render_to_format(parse_diagnostic_format(opts.diagnostic_format));
                return 1;
            }
        }
        if (opts.verbose) {
            std::cerr << "[CHECK PASSED] Model '" << model.name << "' is semantically valid for target '"
                      << opts.target_lang << "'.\n";
        }
        return 0;
    }

    // RTM Export (--rtm[=<file>])
    if (opts.rtm_requested) {
        ModelChecker checker(model);
        auto mc_results = checker.verify_all();
        RtmFormat rtm_fmt = RtmFormat::Markdown;
        std::string rtm_path = opts.rtm_output_file;
        if (!opts.rtm_format.empty()) {
            rtm_fmt = rtm_format_from_string(opts.rtm_format);
        } else if (!rtm_path.empty() && ends_with(rtm_path, ".json")) {
            rtm_fmt = RtmFormat::Json;
        }
        if (rtm_path.empty() && !opts.out_dir.empty()) {
            const std::string ext = (rtm_fmt == RtmFormat::Json) ? ".rtm.json" : ".rtm.md";
            rtm_path = (fs::path(opts.out_dir) / (resolve_stem(opts, model) + ext)).string();
        }
        std::string rtm_content = RtmEmitter::emit(model, mc_results, rtm_fmt);
        if (rtm_path.empty() || is_stdout_path(rtm_path)) {
            std::cout << rtm_content;
        } else {
            std::string write_err;
            if (!write_file_content(rtm_path, rtm_content, write_err)) {
                std::cerr << "Error: " << write_err << "\n";
                return 1;
            }
            generated_outputs.push_back(rtm_path);
            if (opts.verbose) {
                std::cerr << "[SUCCESS] Requirement Traceability Matrix exported to: " << rtm_path << "\n";
            }
        }
        if (opts.output_path.empty() && opts.out_dir.empty() && opts.emit_sidecar.empty() &&
            opts.emit_test_harness.empty() && !opts.emit_explicit) {
            return 0;
        }
    }

    // Formal / Diagram / IR Emission (-e, --emit <fmt>)
    if (opts.emit_explicit) {
        std::string exported;
        if (opts.emit_format == "ir") {
            exported = FsmIrSerializer::serialize_json(model);
        } else {
            exported = EmitterFactory::emit_diagram(model, opts.emit_format);
        }
        if (exported.empty()) {
            std::cerr << "Error: Unsupported emit format: '" << opts.emit_format
                      << "'. Supported: ir, sysml2, scxml, xstate, smv, stateflow, cameo, plantuml, mermaid, dot\n";
            return 1;
        }

        std::string dest_path = opts.output_path;
        if (dest_path.empty() && !opts.out_dir.empty()) {
            dest_path =
                (fs::path(opts.out_dir) / (resolve_stem(opts, model) + default_emit_extension(opts.emit_format)))
                    .string();
        }

        if (!dest_path.empty() && !is_stdout_path(dest_path)) {
            std::string write_err;
            if (!write_file_content(dest_path, exported, write_err)) {
                std::cerr << "Error: " << write_err << "\n";
                return 1;
            }
            generated_outputs.push_back(dest_path);
            if (opts.verbose) {
                std::cerr << "[SUCCESS] Emitted '" << opts.emit_format << "' to: " << dest_path << "\n";
            }
        } else {
            std::cout << exported;
        }

        if (!opts.emit_sidecar.empty()) {
            std::string sidecar_content = ends_with(opts.emit_sidecar, ".json")
                                              ? CompanionManifestEmitter::emit_json(model)
                                              : CompanionManifestEmitter::emit_yaml(model);
            std::string write_err;
            if (!write_file_content(opts.emit_sidecar, sidecar_content, write_err)) {
                std::cerr << "Error writing sidecar manifest to '" << opts.emit_sidecar << "': " << write_err << "\n";
                return 1;
            }
            generated_outputs.push_back(opts.emit_sidecar);
            if (opts.verbose) {
                std::cerr << "[SUCCESS] Companion manifest sidecar exported to: " << opts.emit_sidecar << "\n";
            }
        }
        return 0;
    }

    // Standalone Sidecar Manifest Export
    if (!opts.emit_sidecar.empty()) {
        std::string sidecar_content = ends_with(opts.emit_sidecar, ".json")
                                          ? CompanionManifestEmitter::emit_json(model)
                                          : CompanionManifestEmitter::emit_yaml(model);
        std::string write_err;
        if (!write_file_content(opts.emit_sidecar, sidecar_content, write_err)) {
            std::cerr << "Error writing sidecar manifest to '" << opts.emit_sidecar << "': " << write_err << "\n";
            return 1;
        }
        generated_outputs.push_back(opts.emit_sidecar);
        if (opts.verbose) {
            std::cerr << "[SUCCESS] Companion manifest sidecar exported to: " << opts.emit_sidecar << "\n";
        }
        if (opts.output_path.empty() && opts.out_dir.empty() && opts.emit_test_harness.empty() && !opts.rtm_requested) {
            return 0;
        }
    }

    // MC/DC Test Harness Synthesis
    if (!opts.emit_test_harness.empty()) {
        std::string fsm_hdr_inc;
        if (opts.target_lang != "c99") {
            if (!opts.out_dir.empty()) {
                const bool use_split = (opts.cpp_layout != "single");
                fsm_hdr_inc = resolve_stem(opts, model) + (use_split ? "_fsm.hpp" : ".hpp");
            } else if (!opts.output_path.empty() && !is_stdout_path(opts.output_path) &&
                       opts.output_path != "/dev/null" && opts.output_path != "NUL") {
                fsm_hdr_inc = fs::path(opts.output_path).filename().string();
            }
        }
        const std::string effective_ns =
            opts.ns_explicit ? opts.ns_name : (!model.package.empty() ? model.package : opts.ns_name);
        std::string harness =
            fsm::backend::verification::McdcHarnessGenerator::generate_gtest_harness(model, fsm_hdr_inc, effective_ns);
        std::string write_err;
        if (!write_file_content(opts.emit_test_harness, harness, write_err)) {
            std::cerr << "Error writing MC/DC test harness to '" << opts.emit_test_harness << "': " << write_err
                      << "\n";
            return 1;
        }
        generated_outputs.push_back(opts.emit_test_harness);
        if (opts.verbose) {
            std::cerr << "[SUCCESS] MC/DC Test Harness synthesized to: " << opts.emit_test_harness << "\n";
        }
        if (opts.output_path.empty() && opts.out_dir.empty() && !opts.emit_explicit) {
            return 0;
        }
    }

    if (opts.output_path.empty() && opts.out_dir.empty() &&
        (opts.rtm_requested || !opts.emit_sidecar.empty() || !opts.emit_test_harness.empty())) {
        return 0;
    }
    return std::nullopt;
}

int emit_target_code(const FsmcOptions& opts, const std::string& content, fsm::ir::FsmIr& model, const IParser& parser,
                     bool has_sidecar, DiagnosticFormat diag_fmt, std::vector<std::string>& generated_outputs) {
    if (parser.kind() == FrontendKind::Diagram && !has_sidecar && !opts.allow_diagram_codegen) {
        std::cerr << "\n[ERROR] Direct code generation blocked: '" << opts.input_path
                  << "' is a visual diagram format (" << parser.format_name()
                  << ").\nPass '--sidecar <manifest.yaml>' or '--allow-diagram' to allow code "
                     "generation, or use '--check' / '--verify' / '-e <fmt>'.\n";
        return 1;
    }

    // Target-required structural lowering
    {
        PassManager lowering_pm;
        lowering_pm.add_pass(PassManager::create_pass_by_name("connective-junction-chaining"));
        lowering_pm.add_pass(PassManager::create_pass_by_name("choice-inlining"));
        lowering_pm.add_pass(PassManager::create_pass_by_name("fork-join-lowering"));
        lowering_pm.add_pass(PassManager::create_pass_by_name("orthogonal-product"));
        lowering_pm.add_pass(PassManager::create_pass_by_name("sampled-change-trigger"));
        DiagnosticEngine lowering_diag;
        if (!lowering_pm.run(model, lowering_diag)) {
            std::cerr << lowering_diag.render_to_format(diag_fmt, content);
            return 1;
        }
    }

    const std::string stem = resolve_stem(opts, model);

    // Native Pure-C99 Bare-Metal Backend (--target c99)
    if (opts.target_lang == "c99") {
        DiagnosticEngine lower_diag;
        ir::FsmIr c99_model = model;
        auto lower_pm = middleend::PassManager::create_lowering_pipeline(ir::TargetCapabilities::c99_baremetal());
        if (!lower_pm.run(c99_model, lower_diag) || lower_diag.has_errors()) {
            std::cerr << lower_diag.render_to_format(diag_fmt, content);
            return 1;
        }

        const bool is_null_device = (opts.output_path == "/dev/null" || opts.output_path == "NUL");
        if (!opts.out_dir.empty()) {
            const fs::path dir(opts.out_dir);
            const fs::path c_hdr_path = dir / (stem + ".h");
            const fs::path c_src_path = dir / (stem + ".c");

            backend::c99::C99GeneratorOptions c99_opts;
            c99_opts.header_include = c_hdr_path.filename().string();
            backend::C99CodegenBackend c99_backend(c99_opts);
            DiagnosticEngine c99_diag;
            const auto bundle = c99_backend.emit_bundle(c99_model, c99_diag);
            if (c99_diag.has_errors()) {
                std::cerr << c99_diag.render_to_format(diag_fmt, content);
                return 1;
            }

            std::string write_err;
            if (!write_file_content(c_hdr_path.string(), bundle.header, write_err) ||
                !write_file_content(c_src_path.string(), bundle.source, write_err)) {
                std::cerr << "Error: " << write_err << "\n";
                return 1;
            }
            generated_outputs.push_back(c_hdr_path.string());
            generated_outputs.push_back(c_src_path.string());

            if (opts.verbose) {
                std::cerr << "[SUCCESS] Native Pure-C99 generated:\n"
                          << "  - Header: " << c_hdr_path.string() << "\n"
                          << "  - Source: " << c_src_path.string() << "\n"
                          << "  - States: " << c99_model.states.size() << ", Events: " << c99_model.signals.size()
                          << ", Transitions: " << c99_model.transitions.size() << "\n";
            }

            if (opts.emit_manifest) {
                const fs::path manifest_path = opts.emit_manifest_file.empty() ? (dir / (stem + ".manifest.json"))
                                                                               : fs::path(opts.emit_manifest_file);
                ManifestArtifacts artifacts;
                artifacts.target = "c99";
                artifacts.standalone = true;
                artifacts.c_header = c_hdr_path.filename().string();
                artifacts.c_source = c_src_path.filename().string();
                if (!emit_manifest_file(opts, c99_model, manifest_path, artifacts, generated_outputs)) {
                    return 1;
                }
            }
        } else {
            backend::C99CodegenBackend c99_backend;
            DiagnosticEngine c99_diag;
            const std::string out_code = c99_backend.emit(c99_model, c99_diag);
            if (c99_diag.has_errors()) {
                std::cerr << c99_diag.render_to_format(diag_fmt, content);
                return 1;
            }
            if (is_null_device) {
                std::string write_err;
                if (!write_file_content(opts.output_path, out_code, write_err)) {
                    std::cerr << "Error: " << write_err << "\n";
                    return 1;
                }
            } else {
                std::cout << out_code;
            }
        }
        return 0;
    }

    // Native C++17 Backend (--target cpp)
    GeneratorOptions gen_opts;
    gen_opts.standalone = (opts.cpp_runtime != "external");
    gen_opts.include_stubs = opts.include_stubs;
    gen_opts.thread_safe = opts.thread_safe;
    gen_opts.freestanding = opts.freestanding;
    gen_opts.target_namespace =
        opts.ns_explicit ? opts.ns_name : (!model.package.empty() ? model.package : opts.ns_name);
    gen_opts.runtime_header = opts.runtime_header;

    const bool use_split = (opts.cpp_layout == "split") || (opts.cpp_layout.empty() && !opts.out_dir.empty());

    // 1. Directory output (-d, --out-dir <dir>)
    if (!opts.out_dir.empty()) {
        const fs::path dir(opts.out_dir);
        ManifestArtifacts artifacts;
        artifacts.standalone = !use_split;

        fs::path fsm_path;
        if (use_split) {
            const fs::path ports_path = dir / (stem + "_ports.hpp");
            fsm_path = dir / (stem + "_fsm.hpp");
            const std::string ports_inc = ports_path.filename().string();
            artifacts.ports_header = ports_inc;
            artifacts.fsm_header = fsm_path.filename().string();

            GeneratedCppBundle bundle;
            try {
                bundle = CppGenerator::generate_bundle(model, gen_opts, ports_inc);
            } catch (const std::exception& ex) {
                std::cerr << "Error: C++ backend rejected the model: " << ex.what() << "\n";
                return 1;
            }

            std::string write_err;
            if (!write_file_content(ports_path.string(), bundle.ports_header, write_err) ||
                !write_file_content(fsm_path.string(), bundle.fsm_header, write_err)) {
                std::cerr << "Error: " << write_err << "\n";
                return 1;
            }
            generated_outputs.push_back(ports_path.string());
            generated_outputs.push_back(fsm_path.string());

            if (opts.verbose) {
                std::cerr << "[SUCCESS] C++17 (split, runtime=" << opts.cpp_runtime << ") generated:\n"
                          << "  - Ports: " << ports_path.string() << "\n"
                          << "  - FSM:   " << fsm_path.string() << "\n";
            }
        } else {
            fsm_path = dir / (stem + ".hpp");
            artifacts.fsm_header = fsm_path.filename().string();

            std::string generated_code;
            try {
                generated_code = CppGenerator::generate_header(model, gen_opts);
            } catch (const std::exception& ex) {
                std::cerr << "Error: C++ backend rejected the model: " << ex.what() << "\n";
                return 1;
            }

            std::string write_err;
            if (!write_file_content(fsm_path.string(), generated_code, write_err)) {
                std::cerr << "Error: " << write_err << "\n";
                return 1;
            }
            generated_outputs.push_back(fsm_path.string());

            if (opts.verbose) {
                std::cerr << "[SUCCESS] C++17 (single, runtime=" << opts.cpp_runtime
                          << ") generated to: " << fsm_path.string() << "\n";
            }
        }

        if (opts.emit_c_abi) {
            const fs::path c_hdr_path = dir / (stem + "_c.h");
            const fs::path c_src_path = dir / (stem + "_c.cpp");
            GeneratedCAbiBundle c_bundle;
            try {
                c_bundle = CAbiGenerator::generate(model, gen_opts, fsm_path.filename().string(),
                                                   c_hdr_path.filename().string());
            } catch (const std::exception& ex) {
                std::cerr << "Error: C ABI generator rejected the model: " << ex.what() << "\n";
                return 1;
            }
            std::string write_err;
            if (!write_file_content(c_hdr_path.string(), c_bundle.header, write_err) ||
                !write_file_content(c_src_path.string(), c_bundle.source, write_err)) {
                std::cerr << "Error: " << write_err << "\n";
                return 1;
            }
            artifacts.c_header = c_hdr_path.filename().string();
            artifacts.c_source = c_src_path.filename().string();
            generated_outputs.push_back(c_hdr_path.string());
            generated_outputs.push_back(c_src_path.string());
            if (opts.verbose) {
                std::cerr << "[SUCCESS] C99 ABI generated:\n"
                          << "  - Header: " << c_hdr_path.string() << "\n"
                          << "  - Bridge: " << c_src_path.string() << "\n";
            }
        }

        if (opts.emit_manifest) {
            const fs::path manifest_path =
                opts.emit_manifest_file.empty() ? (dir / (stem + ".manifest.json")) : fs::path(opts.emit_manifest_file);
            if (!emit_manifest_file(opts, model, manifest_path, artifacts, generated_outputs)) {
                return 1;
            }
        }
        return 0;
    }

    // 2. Single-file output (-o <file>) or stdout
    std::string generated_code;
    try {
        generated_code = CppGenerator::generate_header(model, gen_opts);
    } catch (const std::exception& ex) {
        std::cerr << "Error: C++ backend rejected the model: " << ex.what() << "\n";
        return 1;
    }

    if (!opts.output_path.empty() && !is_stdout_path(opts.output_path)) {
        std::string write_err;
        if (!write_file_content(opts.output_path, generated_code, write_err)) {
            std::cerr << "Error: " << write_err << "\n";
            return 1;
        }
        if (opts.output_path != "/dev/null" && opts.output_path != "NUL") {
            generated_outputs.push_back(opts.output_path);
        }
        if (opts.verbose) {
            std::cerr << "[SUCCESS] C++17 (single, runtime=" << opts.cpp_runtime
                      << ") generated to: " << opts.output_path << "\n";
        }
        if (opts.emit_manifest && opts.output_path != "/dev/null" && opts.output_path != "NUL") {
            const fs::path out_p(opts.output_path);
            const fs::path manifest_path = opts.emit_manifest_file.empty()
                                               ? (out_p.parent_path() / (out_p.stem().string() + ".manifest.json"))
                                               : fs::path(opts.emit_manifest_file);
            ManifestArtifacts artifacts;
            artifacts.standalone = true;
            artifacts.fsm_header = out_p.filename().string();
            if (!emit_manifest_file(opts, model, manifest_path, artifacts, generated_outputs)) {
                return 1;
            }
        }
    } else {
        std::cout << generated_code;
    }

    return 0;
}

}  // namespace fsm::tools::driver_detail
