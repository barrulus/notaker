#include <algorithm>
#include <cctype>
#include <fstream>
#include <nlohmann/json.hpp>
#include <notaker/tools.hpp>
#include <stdexcept>

namespace notaker {
std::string canonical_language(std::string_view label) {
    const auto first = label.find_first_not_of(" \t\r\n");
    if (first == label.npos)
        return {};
    const auto last = label.find_last_not_of(" \t\r\n");
    std::string s(label.substr(first, last - first + 1));
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (s == "py" || s == "python3" || s == "pyi")
        return "python";
    if (s == "c++" || s == "cc" || s == "cxx" || s == "h" || s == "hpp" || s == "hh" || s == "hxx")
        return "cpp";
    if (s == "js" || s == "mjs" || s == "cjs" || s == "javascriptreact")
        return s == "javascriptreact" ? "jsx" : "javascript";
    if (s == "ts" || s == "mts" || s == "cts" || s == "typescriptreact")
        return s == "typescriptreact" ? "tsx" : "typescript";
    if (s == "rs")
        return "rust";
    if (s == "sh" || s == "shell" || s == "shellscript")
        return "bash";
    if (s == "rb")
        return "ruby";
    if (s == "cs" || s == "c#")
        return "csharp";
    if (s == "yml")
        return "yaml";
    return s;
}

bool supported_formatter(std::string_view language) {
    const auto s = canonical_language(language);
    return s == "c" || s == "cpp" || s == "python" || s == "javascript" || s == "jsx" ||
           s == "typescript" || s == "tsx" || s == "rust" || s == "zig" || s == "nix" ||
           s == "bash" || s == "lua";
}

std::string language_extension(std::string_view language) {
    const auto s = canonical_language(language);
    if (s == "python")
        return ".py";
    if (s == "javascript")
        return ".js";
    if (s == "typescript")
        return ".ts";
    if (s == "rust")
        return ".rs";
    if (s == "bash")
        return ".sh";
    if (supported_formatter(s))
        return "." + s;
    return {};
}

std::string language_for_path(const std::filesystem::path& path) {
    const auto extension = path.extension().string();
    if (extension == ".C" || extension == ".H")
        return "cpp";
    if (extension.size() < 2)
        return {};
    const auto language = canonical_language(std::string_view(extension).substr(1));
    if (language == "md" || language == "markdown" || language == "txt")
        return {};
    return language;
}

namespace {
bool valid_arg(const std::string& arg) {
    return !arg.empty() && arg.size() <= 8192 && arg.find('\0') == std::string::npos;
}
}  // namespace

ToolOptions load_tool_options(const std::filesystem::path& config_path,
                              const std::filesystem::path& library_root) {
    return parse_tool_options(read_tool_configuration(config_path), library_root);
}

std::string read_tool_configuration(const std::filesystem::path& config_path) {
    if (!std::filesystem::exists(config_path))
        return "{}";
    if (!std::filesystem::is_regular_file(config_path))
        throw std::runtime_error("tools.json must be a regular file");
    std::ifstream input(config_path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot read tools.json");
    // Bound the actual read, rather than trusting a separate, racy file-size check.
    std::string bytes(64 * 1024 + 1, '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(input.gcount()));
    if (bytes.size() > 64 * 1024)
        throw std::runtime_error("tools.json exceeds 64 KiB");
    return bytes;
}

ToolOptions parse_tool_options(std::string_view bytes, const std::filesystem::path& library_root) {
    ToolOptions options;
    options.require_configured_formatter = true;
    options.working_directory = library_root;
    if (bytes.size() > 64 * 1024)
        throw std::runtime_error("tools.json exceeds 64 KiB");
    const auto config = nlohmann::json::parse(bytes);
    if (!config.is_object())
        throw std::runtime_error("tools.json must contain an object");
    for (auto [key, target] : {std::pair{"clang_format", &options.clang_format},
                               {"ruff", &options.ruff},
                               {"biome", &options.biome},
                               {"rustfmt", &options.rustfmt},
                               {"zig", &options.zig},
                               {"nixfmt", &options.nixfmt},
                               {"shfmt", &options.shfmt},
                               {"stylua", &options.stylua}}) {
        if (config.contains(key))
            *target = config.at(key).get<std::string>();
        if (!valid_arg(*target))
            throw std::runtime_error("Invalid tool executable in tools.json: " + std::string(key));
    }
    if (config.contains("timeout_ms")) {
        const auto& timeout = config.at("timeout_ms");
        if (!timeout.is_number_integer() || timeout < 100 || timeout > 120000)
            throw std::runtime_error("timeout_ms must be an integer between 100 and 120000");
        options.timeout = std::chrono::milliseconds(timeout.get<int>());
    }
    if (config.contains("working_directory")) {
        const auto path = config.at("working_directory").get<std::string>();
        if (!valid_arg(path))
            throw std::runtime_error("Invalid working_directory in tools.json");
        options.working_directory = path;
        if (options.working_directory.is_relative())
            options.working_directory = library_root / options.working_directory;
    }
    if (config.contains("formatters")) {
        const auto& formatters = config.at("formatters");
        if (!formatters.is_object() || formatters.size() > 64)
            throw std::runtime_error("formatters must be an object with at most 64 languages");
        for (const auto& [label, value] : formatters.items()) {
            const auto language = canonical_language(label);
            if (language.empty() || language.size() > 128 ||
                !std::all_of(language.begin(), language.end(),
                             [](unsigned char c) { return c > ' ' && c != 127; }))
                throw std::runtime_error("Invalid formatter language in tools.json");
            const auto command = value.get<std::vector<std::string>>();
            if (command.empty() || command.size() > 32 ||
                !std::all_of(command.begin(), command.end(), valid_arg))
                throw std::runtime_error(
                    "Formatter command must be a nonempty array of at most 32 valid arguments");
            if (!options.formatters.emplace(language, command).second)
                throw std::runtime_error("Duplicate formatter aliases for " + language);
        }
    }
    if (config.contains("adapters")) {
        const auto& adapters = config.at("adapters");
        if (!adapters.is_object() || adapters.size() > 64)
            throw std::runtime_error("adapters must be an object with at most 64 languages");
        for (const auto& [label, value] : adapters.items()) {
            const auto language = canonical_language(label);
            const auto executable = value.get<std::string>();
            if (!supported_formatter(language) || !valid_arg(executable))
                throw std::runtime_error("Invalid formatter adapter in tools.json");
            if (!options.adapters.emplace(language, executable).second)
                throw std::runtime_error("Duplicate adapter aliases for " + language);
        }
    }
    return options;
}
}  // namespace notaker
