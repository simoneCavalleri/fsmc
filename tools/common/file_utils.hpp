#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>

#include "fsm/frontend/common/parser_factory.hpp"
#include "fsm/ir/fsm_ir.hpp"

namespace fsm::tools {

namespace fs = std::filesystem;

inline bool is_stdin_path(std::string_view path) noexcept {
    return path == "-" || path == "/dev/stdin";
}

inline bool is_stdout_path(std::string_view path) noexcept {
    return path == "-" || path == "/dev/stdout";
}

inline bool is_valid_diagnostic_format(std::string_view fmt) noexcept {
    return fmt == "text" || fmt == "json" || fmt == "github" || fmt == "gh" || fmt == "actions";
}

inline bool ends_with(std::string_view str, std::string_view suffix) noexcept {
    return str.size() >= suffix.size() && str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/**
 * @brief Validates a path string to ensure it contains no illegal characters or null bytes.
 */
inline bool is_valid_path_string(std::string_view path) noexcept {
    if (path.empty()) {
        return false;
    }
    for (char c : path) {
        if (c == '\0') {
            return false;
        }
    }
    return true;
}

/**
 * @brief Resolves a path for safe reading by ensuring the file exists, is a regular file,
 *        and normalizing/canonicalizing to eliminate directory traversal sequences.
 */
inline bool resolve_safe_read_path(const std::string& path, fs::path& safe_path, std::string& error_msg) {
    if (is_stdin_path(path)) {
        safe_path = path;
        return true;
    }
    if (!is_valid_path_string(path)) {
        error_msg = "Invalid file path: path is empty or contains illegal characters";
        return false;
    }

    std::error_code ec;
    fs::path p(path);
    if (!fs::exists(p, ec)) {
        error_msg = "File does not exist: " + path;
        return false;
    }
    if (!fs::is_regular_file(p, ec)) {
        error_msg = "Path is not a regular file: " + path;
        return false;
    }

    // Resolve canonical representation to eliminate directory traversal (..)
    fs::path canonical_p = fs::canonical(p, ec);
    if (!ec && fs::is_regular_file(canonical_p, ec)) {
        safe_path = canonical_p;
    } else {
        safe_path = p.lexically_normal();
    }
    return true;
}

/**
 * @brief Resolves a path for safe writing by ensuring parent directories are valid/created
 *        and normalizing to eliminate directory traversal sequences.
 */
inline bool resolve_safe_write_path(const std::string& path, fs::path& safe_path, std::string& error_msg) {
    if (is_stdout_path(path)) {
        safe_path = path;
        return true;
    }
    if (!is_valid_path_string(path)) {
        error_msg = "Invalid destination path: path is empty or contains illegal characters";
        return false;
    }

    std::error_code ec;
    fs::path p(path);
    if (fs::exists(p, ec) && fs::is_directory(p, ec)) {
        error_msg = "Destination path is an existing directory: " + path;
        return false;
    }

    fs::path parent = p.parent_path();
    if (!parent.empty()) {
        if (!fs::exists(parent, ec)) {
            fs::create_directories(parent, ec);
            if (ec) {
                error_msg = "Could not create destination directory '" + parent.string() + "': " + ec.message();
                return false;
            }
        }
        fs::path canonical_parent = fs::canonical(parent, ec);
        if (!ec) {
            safe_path = canonical_parent / p.filename();
            return true;
        }
    }

    safe_path = p.lexically_normal();
    return true;
}

/**
 * @brief Reads the complete text content of a file after validating the path against traversal.
 */
inline std::string read_file_content(const std::string& path, std::string& error_msg) {
    if (is_stdin_path(path)) {
        std::stringstream buffer;
        buffer << std::cin.rdbuf();
        return buffer.str();
    }

    fs::path safe_path;
    if (!resolve_safe_read_path(path, safe_path, error_msg)) {
        return "";
    }

    std::ifstream stream(safe_path);
    if (!stream.is_open()) {
        error_msg = "Could not open file for reading: " + safe_path.string();
        return "";
    }
    std::stringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

/**
 * @brief Writes text content to a destination file after validating and sanitizing the destination path.
 */
inline bool write_file_content(const std::string& path, std::string_view content, std::string& error_msg) {
    if (is_stdout_path(path)) {
        std::cout << content;
        std::cout.flush();
        if (std::cout.fail()) {
            error_msg = "Failed while writing to standard output";
            return false;
        }
        return true;
    }

    fs::path safe_path;
    if (!resolve_safe_write_path(path, safe_path, error_msg)) {
        return false;
    }

    std::ofstream stream(safe_path);
    if (!stream.is_open()) {
        error_msg = "Could not open file for writing: " + safe_path.string();
        return false;
    }
    stream << content;
    stream.flush();
    if (stream.fail()) {
        error_msg = "Failed while writing to file: " + safe_path.string();
        return false;
    }
    return true;
}

inline std::string infer_fsm_name_from_file(const std::string& path) {
    if (is_stdin_path(path)) {
        return "StdinFSM";
    }
    fs::path p(path);
    std::string stem = p.stem().string();
    if (stem.empty()) {
        return "MyStateMachine";
    }
    // Capitalize first letter after any non-alphanumeric separator and sanitize
    std::string result;
    bool cap_next = true;
    for (char c : stem) {
        const auto uc = static_cast<unsigned char>(c);
        if (!std::isalnum(uc)) {
            cap_next = true;
        } else if (cap_next) {
            result += static_cast<char>(std::toupper(uc));
            cap_next = false;
        } else {
            result += c;
        }
    }
    if (result.empty()) {
        return "MyStateMachine";
    }
    if (std::isdigit(static_cast<unsigned char>(result.front()))) {
        result = "Fsm_" + result;
    }
    return result;
}

inline std::string to_snake_case_stem(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8U);
    for (std::size_t i = 0; i < input.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(input[i]);
        if (std::isalnum(ch) == 0) {
            if (!out.empty() && out.back() != '_') {
                out.push_back('_');
            }
            continue;
        }
        if (std::isupper(ch) != 0) {
            if (i > 0 && !out.empty() && out.back() != '_') {
                const unsigned char prev = static_cast<unsigned char>(input[i - 1]);
                const bool next_lower =
                    (i + 1 < input.size() && std::islower(static_cast<unsigned char>(input[i + 1])) != 0);
                if (std::islower(prev) != 0 || std::isdigit(prev) != 0 || (std::isupper(prev) != 0 && next_lower)) {
                    out.push_back('_');
                }
            }
            out.push_back(static_cast<char>(std::tolower(ch)));
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out.empty() ? std::string("fsm") : out;
}

inline std::string escape_depfile_path(std::string_view path) {
    std::string out;
    out.reserve(path.size() + 8U);
    for (char c : path) {
        if (c == ' ' || c == '\t' || c == '#' || c == '\\') {
            out.push_back('\\');
        } else if (c == '$') {
            out.push_back('$');
        }
        out.push_back(c);
    }
    return out;
}

inline bool write_depfile(const std::string& depfile_path, const std::vector<std::string>& outputs,
                          const std::vector<std::string>& deps, std::string& error_msg) {
    if (depfile_path.empty() || outputs.empty()) {
        return true;
    }
    std::ostringstream ss;
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        if (i > 0) {
            ss << " ";
        }
        ss << escape_depfile_path(outputs[i]);
    }
    ss << ":";
    std::vector<std::string> unique_deps;
    for (const auto& dep : deps) {
        if (dep.empty() || is_stdin_path(dep) || is_stdout_path(dep)) {
            continue;
        }
        if (std::find(unique_deps.begin(), unique_deps.end(), dep) == unique_deps.end()) {
            unique_deps.push_back(dep);
            ss << " " << escape_depfile_path(dep);
        }
    }
    ss << "\n";
    return write_file_content(depfile_path, ss.str(), error_msg);
}

/**
 * @brief Creates a stateful filesystem submachine resolver for SubmachineInliningPass.
 */
inline std::function<const fsm::ir::FsmIr*(const std::string&)> create_filesystem_submachine_resolver(
    const std::string& input_file, const std::string& submachine_dir = "",
    std::shared_ptr<std::vector<std::string>> loaded_files = nullptr) {
    auto loaded_submachines = std::make_shared<std::map<std::string, fsm::ir::FsmIr>>();
    return [input_file, submachine_dir, loaded_submachines,
            loaded_files](const std::string& sub_name) -> const fsm::ir::FsmIr* {
        if (!is_valid_path_string(sub_name) || sub_name.find("..") != std::string::npos) {
            return nullptr;
        }
        auto it = loaded_submachines->find(sub_name);
        if (it != loaded_submachines->end()) {
            return &it->second;
        }

        fs::path search_dir;
        if (!submachine_dir.empty()) {
            search_dir = fs::path(submachine_dir);
        } else if (!input_file.empty() && !is_stdin_path(input_file)) {
            search_dir = fs::path(input_file).parent_path();
        }
        if (search_dir.empty()) {
            std::error_code ec;
            search_dir = fs::current_path(ec);
        }

        static constexpr const char* kExtensions[] = {".sysml", ".puml",      ".plantuml", ".mmd", ".mermaid",
                                                      ".xmi",   ".scxml",     ".json",     ".dot", ".gv",
                                                      ".sfx",   ".stateflow", ".slx",      ".smv"};

        std::vector<fs::path> candidates;
        candidates.push_back(search_dir / sub_name);
        for (const char* ext : kExtensions) {
            candidates.push_back(search_dir / (sub_name + ext));
        }

        for (const auto& candidate : candidates) {
            std::error_code ec;
            if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
                std::string read_err;
                std::string sub_content = read_file_content(candidate.string(), read_err);
                if (read_err.empty()) {
                    auto sub_parser = fsm::frontend::ParserFactory::create(candidate.string(), "auto");
                    if (sub_parser) {
                        fsm::ir::FsmIr sub_ir;
                        fsm::diagnostic::DiagnosticEngine sub_diag;
                        if (sub_parser->parse(sub_content, sub_ir, sub_diag)) {
                            if (sub_ir.name.empty() || sub_ir.name == "Fsm" || sub_ir.name == "MyStateMachine") {
                                sub_ir.name = sub_name;
                            }
                            if (loaded_files != nullptr) {
                                loaded_files->push_back(candidate.string());
                            }
                            sub_ir.normalize_hierarchy();
                            (*loaded_submachines)[sub_name] = std::move(sub_ir);
                            return &(*loaded_submachines)[sub_name];
                        }
                    }
                }
            }
        }
        return nullptr;
    };
}

}  // namespace fsm::tools
