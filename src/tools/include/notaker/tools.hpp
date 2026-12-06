#pragma once
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace notaker {
struct ProcessRequest {
    std::vector<std::string> argv;
    std::string input;
    std::filesystem::path working_directory;
    std::chrono::milliseconds timeout{10000};
    std::size_t output_limit{4 * 1024 * 1024};
};

struct ProcessResult {
    int exit_code{-1};
    std::string output, error_output, error;
    bool timed_out{}, cancelled{}, output_limit_exceeded{};

    bool ok() const { return error.empty() && exit_code == 0; }
};

ProcessResult run_process(const ProcessRequest& request, std::stop_token stop = {});

enum class PositionEncoding { utf8, utf16, unicode_scalar };
// Zero-based row and column; invalid/out-of-range positions clamp to valid boundaries.
std::size_t source_offset(std::string_view source, std::size_t row, std::size_t column,
                          PositionEncoding encoding = PositionEncoding::unicode_scalar);

struct Diagnostic {
    std::size_t begin{}, end{};
    std::string message, code;
    enum class Severity { error, warning, information } severity{Severity::warning};
};

struct ToolOptions {
    std::string clang_format{"clang-format"};
    std::string ruff{"ruff"};
    std::filesystem::path working_directory;
    std::chrono::milliseconds timeout{10000};
    std::string biome{"biome"}, rustfmt{"rustfmt"}, zig{"zig"}, nixfmt{"nixfmt"};
    std::string shfmt{"shfmt"}, stylua{"stylua"};
    // Canonical language => executable and arguments. Source is stdin, result is stdout.
    std::map<std::string, std::vector<std::string>> formatters;
    // Explicitly selected isolated adapters (language => executable).
    std::map<std::string, std::string> adapters;
    // Low-level callers may exercise adapters directly; library configuration is opt-in.
    bool require_configured_formatter{};
};

// Unknown labels are lowercased and retained so custom formatter languages work.
std::string canonical_language(std::string_view label);
std::string language_for_path(const std::filesystem::path& path);
// Includes the leading dot; unknown languages return an empty string.
std::string language_extension(std::string_view language);
bool supported_formatter(std::string_view language);
// Library configuration enables only explicitly selected formatters/adapters.
// Missing configuration enables none. Invalid/oversized configuration throws.
ToolOptions load_tool_options(const std::filesystem::path& config_path,
                              const std::filesystem::path& library_root);
std::string read_tool_configuration(const std::filesystem::path& config_path);
ToolOptions parse_tool_options(std::string_view bytes, const std::filesystem::path& library_root);
// Command-line quoting only; never invokes a shell or expands variables.
std::vector<std::string> parse_formatter_command(std::string_view command);
std::string display_formatter_command(const std::vector<std::string>& command);
std::filesystem::path find_tool_executable(std::string_view executable,
                                           const std::filesystem::path& working_directory);
// Editable starting commands for built-in adapters. Custom commands run as written.
std::map<std::string, std::vector<std::string>> formatter_presets(const ToolOptions& options);
std::map<std::string, std::string> scan_formatters(const ToolOptions& options);
bool formatter_configured(std::string_view language, const ToolOptions& options);

struct ToolResult {
    bool success{};
    std::string tool, message, formatted;
    std::vector<Diagnostic> diagnostics;
};

// Synchronous: run on a worker; caller must reject stale document-version results.
ToolResult format_code(std::string_view language, std::string_view source,
                       const ToolOptions& options = {}, std::stop_token stop = {});
ToolResult check_code(std::string_view language, std::string_view source,
                      const ToolOptions& options = {}, std::stop_token stop = {});
}  // namespace notaker

namespace notaker {
struct LspOptions {
    std::vector<std::string> argv{"clangd"};
    // Real document path supplies compilation/project context. No file is written.
    std::filesystem::path document_path;
    std::filesystem::path working_directory;
    std::chrono::milliseconds timeout{10000};
    std::size_t output_limit{4 * 1024 * 1024};
};

// On-demand isolated sessions: initialize, didOpen, request/results, shutdown/exit.
// A fresh process per action prevents stale notifications from a previous source
// version; continuous/incremental language-server sessions are a later UI feature.
ToolResult lsp_check(std::string_view language, std::string_view source,
                     const LspOptions& options = {}, std::stop_token stop = {});
ToolResult lsp_format(std::string_view language, std::string_view source,
                      const LspOptions& options = {}, std::stop_token stop = {});
}  // namespace notaker

#include <cstdint>
#include <memory>

namespace notaker {
// Call methods serially from a worker. Each instance owns at most one server and
// one document. On failures it discards the process; the next request restarts it.
class LanguageServerSession {
public:
    LanguageServerSession(std::string language, LspOptions options = {});
    ~LanguageServerSession();
    LanguageServerSession(const LanguageServerSession&) = delete;
    LanguageServerSession& operator=(const LanguageServerSession&) = delete;
    ToolResult check(std::string_view source, std::uint64_t document_version,
                     std::stop_token stop = {});
    ToolResult format(std::string_view source, std::uint64_t document_version,
                      std::stop_token stop = {});
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace notaker
