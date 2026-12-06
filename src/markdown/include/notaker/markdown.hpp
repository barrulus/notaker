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
    std::optional<std::size_t> source_begin{};
    std::size_t source_end{};
};

struct MarkdownInlineSource {
    std::size_t begin{}, content_begin{}, content_end{}, end{};
};

struct MarkdownBlock {
    BlockKind kind{BlockKind::paragraph};
    unsigned level{};
    std::string text;
    std::vector<MarkdownRun> runs;
    std::string language;
    std::string id;  // Heading fragment identifier; empty for other blocks.
    std::optional<bool> task_checked{};  // Checklist marker, separate from inline text.
    std::optional<std::size_t> task_marker{};
    std::optional<std::size_t> source_begin{};
    std::size_t source_end{};
};

struct CodeSourceRange {
    std::size_t begin{}, end{}, source_begin{};
    bool linear{true};
};

struct CodeFence {
    std::string language;
    std::size_t open_begin{}, content_begin{}, content_end{}, close_end{};
    unsigned indent{};
    bool closed{};
    // Empty unlabelled blocks may have no parser-backed source location. They can
    // be displayed, but changing their payload is refused rather than guessing.
    bool source_verified{};
    // Parser-derived container context; indentation alone cannot distinguish a
    // top-level fence from a continuation inside a list.
    bool nested{};
    // Parser-derived payload and byte mapping, including nested container prefixes.
    std::string text, original_content, continuation_prefix, newline{"\n"};
    std::vector<CodeSourceRange> source_ranges;
    std::vector<std::string> line_prefixes;
};

struct MarkdownDocument {
    std::vector<MarkdownBlock> blocks;
    std::vector<CodeFence> fences;
    std::vector<MarkdownInlineSource> inline_sources;
};

// CommonMark plus tables, task lists, strikethrough and autolinks. No HTML execution.
MarkdownDocument parse_markdown(std::string_view source);
// All CommonMark fenced blocks, including nested lists and quotes.
std::vector<CodeFence> code_fences(std::string_view source);
std::optional<CodeFence> code_fence_at(std::string_view source, std::size_t byte);
std::string fence_text(std::string_view source, const CodeFence& fence);
std::size_t fence_source_offset(std::string_view source, const CodeFence& fence,
                                std::size_t normalized_offset);
std::string fence_replacement(const CodeFence& fence, std::string_view formatted);
// Stable heading IDs preserve Unicode letters/numbers and lowercase Unicode.
std::string heading_anchor(std::string_view text);
// Fragment may include a leading # and URI percent escapes. Returns a block index.
std::optional<std::size_t> find_heading(const MarkdownDocument& document,
                                        std::string_view fragment);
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
