#include <cctype>
#include <cstdlib>
#include <notaker/tools.hpp>
#include <stdexcept>
#include <unistd.h>

namespace notaker {
bool formatter_configured(std::string_view language, const ToolOptions& options) {
    const auto canonical = canonical_language(language);
    return options.formatters.contains(canonical) || options.adapters.contains(canonical) ||
           (!options.require_configured_formatter && supported_formatter(canonical));
}

std::map<std::string, std::string> scan_formatters(const ToolOptions& options) {
    std::map<std::string, std::string> found;
    for (const auto& [language, command] : formatter_presets(options)) {
        if (options.formatters.contains(language) || options.adapters.contains(language))
            continue;
        const auto executable = find_tool_executable(command.front(), options.working_directory);
        if (!executable.empty())
            found.emplace(language, executable.string());
    }
    return found;
}

std::vector<std::string> parse_formatter_command(std::string_view command) {
    std::vector<std::string> result;
    std::string argument;
    char quote = 0;
    bool started = false, escape = false;
    auto append = [&] {
        if (!started)
            return;
        if (argument.empty() || argument.size() > 8192 || argument.find('\0') != argument.npos)
            throw std::invalid_argument("Arguments must contain 1–8192 characters");
        result.push_back(argument);
        if (result.size() > 32)
            throw std::invalid_argument("Use at most 32 command arguments");
        argument.clear();
        started = false;
    };
    for (char c : command) {
        if (escape) {
            argument += c;
            escape = false;
        } else if (c == '\\' && quote != '\'') {
            escape = true;
            started = true;
        } else if (quote) {
            if (c == quote)
                quote = 0;
            else
                argument += c;
        } else if (c == '\'' || c == '"') {
            quote = c;
            started = true;
        } else if (std::isspace(static_cast<unsigned char>(c)))
            append();
        else {
            argument += c;
            started = true;
        }
    }
    if (quote || escape)
        throw std::invalid_argument("Close the quote or finish the escaped character");
    append();
    return result;
}

std::string display_formatter_command(const std::vector<std::string>& command) {
    std::string result;
    for (const auto& arg : command) {
        if (!result.empty())
            result += ' ';
        if (arg.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./:=,+-@%") ==
                arg.npos &&
            !arg.empty()) {
            result += arg;
            continue;
        }
        result += '\'';
        for (char c : arg)
            result += c == '\'' ? "'\\''" : std::string(1, c);
        result += '\'';
    }
    return result;
}

std::filesystem::path find_tool_executable(std::string_view executable,
                                           const std::filesystem::path& directory) {
    namespace fs = std::filesystem;
    if (executable.empty() || executable.find('\0') != executable.npos)
        return {};
    const auto cwd = directory.empty() ? fs::current_path() : directory;
    auto check = [&](fs::path candidate) -> fs::path {
        if (candidate.is_relative())
            candidate = cwd / candidate;
        std::error_code ec;
        return fs::is_regular_file(candidate, ec) && ::access(candidate.c_str(), X_OK) == 0
                   ? candidate.lexically_normal()
                   : fs::path{};
    };
    if (executable.find('/') != executable.npos)
        return check(fs::path(executable));
    const char* environment = std::getenv("PATH");
    const std::string path = environment ? environment : "/bin:/usr/bin";
    for (std::size_t start = 0; start <= path.size();) {
        const auto end = path.find(':', start);
        auto found = check(fs::path(path.substr(start, end - start)) / executable);
        if (!found.empty())
            return found;
        if (end == path.npos)
            break;
        start = end + 1;
    }
    return {};
}

std::map<std::string, std::vector<std::string>> formatter_presets(const ToolOptions& o) {
    return {
        {"c", {o.clang_format, "--style=LLVM", "--assume-filename=snippet.c"}},
        {"cpp", {o.clang_format, "--style=LLVM", "--assume-filename=snippet.cpp"}},
        {"python", {o.ruff, "format", "--isolated", "--stdin-filename=snippet.py", "-"}},
        {"javascript", {o.biome, "format", "--stdin-file-path=snippet.js"}},
        {"jsx", {o.biome, "format", "--stdin-file-path=snippet.jsx"}},
        {"typescript", {o.biome, "format", "--stdin-file-path=snippet.ts"}},
        {"tsx", {o.biome, "format", "--stdin-file-path=snippet.tsx"}},
        {"rust",
         {o.rustfmt, "--emit", "stdout", "--edition", "2024", "--config", "skip_children=true"}},
        {"zig", {o.zig, "fmt", "--stdin"}},
        {"nix", {o.nixfmt}},
        {"bash", {o.shfmt, "-ln", "bash", "-i", "2"}},
        {"lua", {o.stylua, "--verify", "-"}},
    };
}
}  // namespace notaker
