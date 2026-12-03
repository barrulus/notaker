#include <algorithm>
#include <cctype>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <notaker/tools.hpp>

namespace notaker {
namespace {
std::string normalized(std::string_view language) {
    std::string s(language);
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool python(std::string_view s) { return s == "python" || s == "py" || s == "python3"; }

bool cpp(std::string_view s) {
    return s == "c" || s == "cpp" || s == "c++" || s == "cc" || s == "cxx" || s == "h" ||
           s == "hpp";
}

bool valid_utf8(std::string_view text) {
    for (std::size_t at = 0; at < text.size();) {
        const auto lead = static_cast<unsigned char>(text[at]);
        if (lead < 0x80) {
            ++at;
            continue;
        }
        const unsigned length = lead >= 0xc2 && lead <= 0xdf   ? 2
                                : lead >= 0xe0 && lead <= 0xef ? 3
                                : lead >= 0xf0 && lead <= 0xf4 ? 4
                                                               : 0;
        if (!length || length > text.size() - at)
            return false;
        std::uint32_t codepoint = lead & ((1U << (7U - length)) - 1U);
        for (unsigned i = 1; i < length; ++i) {
            const auto byte = static_cast<unsigned char>(text[at + i]);
            if ((byte & 0xc0) != 0x80)
                return false;
            codepoint = (codepoint << 6) | (byte & 0x3f);
        }
        if ((length == 3 && codepoint < 0x800) || (length == 4 && codepoint < 0x10000) ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff) || codepoint > 0x10ffff)
            return false;
        at += length;
    }
    return true;
}

std::string failure(const ProcessResult& p) {
    if (!p.error.empty())
        return p.error;
    if (!p.error_output.empty())
        return p.error_output;
    return "Tool exited with status " + std::to_string(p.exit_code);
}
}  // namespace

std::size_t source_offset(std::string_view source, std::size_t row, std::size_t column,
                          PositionEncoding encoding) {
    std::size_t at = 0;
    for (std::size_t line = 0; line < row; ++line) {
        const auto end = source.find('\n', at);
        if (end == source.npos)
            return source.size();
        at = end + 1;
    }
    auto end = source.find_first_of("\r\n", at);
    if (end == source.npos)
        end = source.size();
    if (encoding == PositionEncoding::utf8) {
        at += std::min(column, end - at);
        while (at < end && at > 0 && (static_cast<unsigned char>(source[at]) & 0xc0) == 0x80)
            --at;
        return at;
    }
    std::size_t consumed = 0;
    while (at < end && consumed < column) {
        const auto c = static_cast<unsigned char>(source[at]);
        std::size_t bytes = c < 0x80             ? 1
                            : (c & 0xe0) == 0xc0 ? 2
                            : (c & 0xf0) == 0xe0 ? 3
                            : (c & 0xf8) == 0xf0 ? 4
                                                 : 1;
        bool valid = bytes <= end - at;
        for (std::size_t i = 1; valid && i < bytes; ++i)
            valid = (static_cast<unsigned char>(source[at + i]) & 0xc0) == 0x80;
        if (!valid)
            bytes = 1;
        const std::size_t units = encoding == PositionEncoding::utf16 && bytes == 4 ? 2 : 1;
        if (consumed + units > column)
            break;
        consumed += units;
        at += bytes;
    }
    return at;
}

ToolResult format_code(std::string_view language, std::string_view source,
                       const ToolOptions& options, std::stop_token stop) {
    ToolResult result;
    ProcessRequest request;
    request.input = source;
    request.timeout = options.timeout;
    request.working_directory = options.working_directory;
    const auto lang = normalized(language);
    if (python(lang)) {
        result.tool = "Ruff";
        request.argv = {options.ruff,       "format",     "--isolated",
                        "--stdin-filename", "snippet.py", "-"};
    } else if (cpp(lang)) {
        result.tool = "clang-format";
        request.argv = {
            options.clang_format, "--style=LLVM",
            "--assume-filename=" + std::string(lang == "c" ? "snippet.c" : "snippet.cpp")};
    } else {
        result.message = "No formatter configured for " + std::string(language);
        return result;
    }
    auto process = run_process(request, stop);
    if (!process.ok()) {
        result.message = failure(process);
        return result;
    }
    if (!valid_utf8(process.output)) {
        result.message = "Formatter returned invalid UTF-8; no changes can be applied";
        return result;
    }
    result.success = true;
    result.formatted = std::move(process.output);
    result.message =
        result.formatted == source ? "Already formatted" : "Formatting ready to review";
    return result;
}

ToolResult check_code(std::string_view language, std::string_view source,
                      const ToolOptions& options, std::stop_token stop) {
    ToolResult result;
    const auto lang = normalized(language);
    if (!python(lang)) {
        result.message = cpp(lang) ? "C/C++ semantic checks require project context and a language "
                                     "server; formatting is available now."
                                   : "No checker configured for " + std::string(language);
        return result;
    }
    result.tool = "Ruff";
    ProcessRequest request;
    request.argv = {options.ruff,       "check",      "--isolated", "--output-format", "json",
                    "--stdin-filename", "snippet.py", "-"};
    request.input = source;
    request.timeout = options.timeout;
    request.working_directory = options.working_directory;
    const auto process = run_process(request, stop);
    if (!process.error.empty() || (process.exit_code != 0 && process.exit_code != 1)) {
        result.message = failure(process);
        return result;
    }
    try {
        const auto items = nlohmann::json::parse(process.output);
        if (!items.is_array())
            throw std::runtime_error("Expected a diagnostic array");
        for (const auto& item : items) {
            const auto& begin = item.at("location");
            const auto& end = item.at("end_location");
            const auto row = begin.at("row").get<std::size_t>();
            const auto column = begin.at("column").get<std::size_t>();
            const auto end_row = end.at("row").get<std::size_t>();
            const auto end_column = end.at("column").get<std::size_t>();
            Diagnostic diagnostic;
            diagnostic.begin = source_offset(source, row ? row - 1 : 0, column ? column - 1 : 0);
            diagnostic.end =
                source_offset(source, end_row ? end_row - 1 : 0, end_column ? end_column - 1 : 0);
            diagnostic.end = std::max(diagnostic.begin, diagnostic.end);
            diagnostic.message = item.at("message").get<std::string>();
            if (!item.at("code").is_null())
                diagnostic.code = item.at("code").get<std::string>();
            if (item.value("severity", "warning") == "error" ||
                diagnostic.code == "invalid-syntax" || diagnostic.code.empty())
                diagnostic.severity = Diagnostic::Severity::error;
            result.diagnostics.push_back(std::move(diagnostic));
        }
        result.success = true;
        result.message = result.diagnostics.empty()
                             ? "No issues reported"
                             : std::to_string(result.diagnostics.size()) + " issue(s) reported";
    } catch (const std::exception& error) {
        result.message = "Invalid Ruff output: " + std::string(error.what());
    }
    return result;
}
}  // namespace notaker
