#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace notaker {
enum class BlockKind { paragraph, heading, code, quote, list_item, rule, table_row };

enum RunFlag : unsigned {
    emphasis = 1,
    strong = 2,
    inline_code = 4,
    link = 8,
    image = 16,
    strike = 32
};

struct MarkdownRun {
    std::string text;
    unsigned flags{};
    std::string target;
};

struct MarkdownBlock {
    BlockKind kind{BlockKind::paragraph};
    unsigned level{};
    std::string text;
    std::vector<MarkdownRun> runs;
    std::string language;
};

struct CodeFence {
    std::string language;
    std::size_t open_begin{}, content_begin{}, content_end{}, close_end{};
    unsigned indent{};
    bool closed{};
};

struct MarkdownDocument {
    std::vector<MarkdownBlock> blocks;
    std::vector<CodeFence> fences;
};

// CommonMark plus tables, task lists, strikethrough and autolinks. No HTML execution.
MarkdownDocument parse_markdown(std::string_view source);
// Tool editing is deliberately limited to top-level fenced blocks (up to 3 spaces).
std::vector<CodeFence> code_fences(std::string_view source);
std::optional<CodeFence> code_fence_at(std::string_view source, std::size_t byte);
std::string fence_text(std::string_view source, const CodeFence& fence);
std::size_t fence_source_offset(std::string_view source, const CodeFence& fence,
                                std::size_t normalized_offset);
std::string fence_replacement(const CodeFence& fence, std::string_view formatted);
// Paste arbitrary code without allowing an embedded backtick fence to terminate it.
std::string fenced_code(std::string_view code, std::string_view language);
}  // namespace notaker

namespace notaker {
enum class SyntaxKind { plain, keyword, string, comment, number, type };

struct SyntaxSpan {
    std::size_t begin{}, end{};
    SyntaxKind kind{SyntaxKind::plain};
};

// Byte ranges are sorted and non-overlapping. Cache by source version/language.
std::vector<SyntaxSpan> highlight_code(std::string_view source, std::string_view language);
std::vector<SyntaxSpan> highlight_document(std::string_view source,
                                           std::string_view language = "markdown");
}  // namespace notaker
