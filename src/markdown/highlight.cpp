#include <algorithm>
#include <cctype>
#include <notaker/markdown.hpp>
#include <string>
#include <unordered_set>

namespace notaker {
namespace {
bool ident(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 128; }

bool alpha(unsigned char c) { return std::isalpha(c) || c == '_' || c >= 128; }

std::size_t quoted(std::string_view s, std::size_t at, bool triple) {
    const char quote = s[at];
    const std::size_t width = triple ? 3 : 1;
    at += width;
    while (at < s.size()) {
        if (s[at] == '\\') {
            at = std::min(s.size(), at + 2);
            continue;
        }
        if (s[at] == quote && (!triple || s.substr(at, 3) == std::string(3, quote)))
            return at + width;
        if (!triple && (s[at] == '\n' || s[at] == '\r'))
            return at;
        ++at;
    }
    return at;
}
}  // namespace

std::vector<SyntaxSpan> highlight_code(std::string_view source, std::string_view language) {
    std::string lang(language);
    std::transform(lang.begin(), lang.end(), lang.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool py = lang == "python" || lang == "py" || lang == "python3";
    const bool hash_comments = py || lang == "bash" || lang == "sh" || lang == "shell" ||
                               lang == "nix" || lang == "yaml" || lang == "toml" || lang == "ruby";
    static const std::unordered_set<std::string_view> keywords{
        "alignas",      "alignof",   "and",     "as",        "asm",       "assert",    "async",
        "await",        "auto",      "break",   "case",      "catch",     "class",     "co_await",
        "co_return",    "co_yield",  "concept", "const",     "consteval", "constexpr", "constinit",
        "continue",     "def",       "default", "del",       "delete",    "do",        "elif",
        "else",         "enum",      "except",  "explicit",  "export",    "extern",    "False",
        "false",        "final",     "finally", "for",       "friend",    "from",      "global",
        "goto",         "if",        "import",  "in",        "inline",    "is",        "lambda",
        "match",        "module",    "mutable", "namespace", "new",       "noexcept",  "None",
        "nonlocal",     "not",       "nullptr", "operator",  "or",        "override",  "pass",
        "private",      "protected", "public",  "raise",     "register",  "requires",  "return",
        "sizeof",       "static",    "struct",  "super",     "switch",    "template",  "this",
        "thread_local", "throw",     "True",    "true",      "try",       "typedef",   "typename",
        "union",        "using",     "virtual", "volatile",  "while",     "with",      "yield"};
    static const std::unordered_set<std::string_view> types{
        "bool",   "char",        "char8_t", "char16_t", "char32_t", "double", "float",
        "int",    "long",        "short",   "signed",   "unsigned", "void",   "wchar_t",
        "str",    "list",        "dict",    "set",      "tuple",    "bytes",  "size_t",
        "string", "string_view", "vector",  "optional"};
    std::vector<SyntaxSpan> spans;
    for (std::size_t at = 0; at < source.size();) {
        const auto begin = at;
        SyntaxKind kind = SyntaxKind::plain;
        if ((hash_comments && source[at] == '#') ||
            (!hash_comments && source.substr(at, 2) == "//")) {
            at = source.find('\n', at);
            if (at == source.npos)
                at = source.size();
            kind = SyntaxKind::comment;
        } else if (!hash_comments && source.substr(at, 2) == "/*") {
            at = source.find("*/", at + 2);
            at = at == source.npos ? source.size() : at + 2;
            kind = SyntaxKind::comment;
        } else if (!py && source.substr(at, 2) == "R\"") {
            const auto paren = source.find('(', at + 2);
            if (paren != source.npos && paren - at <= 18) {
                const auto marker = ")" + std::string(source.substr(at + 2, paren - at - 2)) + "\"";
                const auto end = source.find(marker, paren + 1);
                at = end == source.npos ? source.size() : end + marker.size();
                kind = SyntaxKind::string;
            } else
                ++at;
        } else if (source[at] == '\'' || source[at] == '"') {
            const bool triple = py && source.substr(at, 3) == std::string(3, source[at]);
            at = quoted(source, at, triple);
            kind = SyntaxKind::string;
        } else if (std::isdigit(static_cast<unsigned char>(source[at]))) {
            ++at;
            while (at < source.size() &&
                   (std::isalnum(static_cast<unsigned char>(source[at])) || source[at] == '.' ||
                    source[at] == '_' || source[at] == '\''))
                ++at;
            kind = SyntaxKind::number;
        } else if (alpha(static_cast<unsigned char>(source[at]))) {
            ++at;
            while (at < source.size() && ident(static_cast<unsigned char>(source[at])))
                ++at;
            const auto word = source.substr(begin, at - begin);
            if (keywords.contains(word))
                kind = SyntaxKind::keyword;
            else if (types.contains(word))
                kind = SyntaxKind::type;
        } else
            ++at;
        if (kind != SyntaxKind::plain)
            spans.push_back({begin, at, kind});
    }
    return spans;
}

std::vector<SyntaxSpan> highlight_document(std::string_view source, std::string_view language) {
    if (language != "markdown" && language != "md" && !language.empty())
        return highlight_code(source, language);
    auto fences = code_fences(source);
    std::vector<SyntaxSpan> spans;
    for (const auto& fence : fences) {
        spans.push_back({fence.open_begin, fence.content_begin, SyntaxKind::comment});
        for (auto span : highlight_code(fence_text(source, fence), fence.language)) {
            span.begin = fence_source_offset(source, fence, span.begin);
            span.end = fence_source_offset(source, fence, span.end);
            spans.push_back(span);
        }
        if (fence.closed)
            spans.push_back({fence.content_end, fence.close_end, SyntaxKind::comment});
    }
    for (std::size_t at = 0; at < source.size();) {
        const auto end = source.find('\n', at);
        const auto next = end == source.npos ? source.size() : end + 1;
        bool code = false;
        for (const auto& f : fences)
            if (at >= f.open_begin && at < f.close_end) {
                code = true;
                break;
            }
        if (!code) {
            auto first = at;
            while (first < next && source[first] == ' ')
                ++first;
            if (first < next && source[first] == '#')
                spans.push_back({first, next, SyntaxKind::keyword});
            else {
                for (auto i = first; i < next;) {
                    if (source[i] == '`') {
                        const auto close = source.find('`', i + 1);
                        if (close != source.npos && close < next) {
                            spans.push_back({i, close + 1, SyntaxKind::string});
                            i = close + 1;
                            continue;
                        }
                    }
                    ++i;
                }
            }
        }
        at = next;
    }
    std::sort(spans.begin(), spans.end(),
              [](const auto& a, const auto& b) { return a.begin < b.begin; });
    return spans;
}
}  // namespace notaker
