#pragma once
#include <cstddef>
#include <notaker/tools.hpp>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace notaker {
struct FormatIssue {
    std::string language, message;
    std::size_t line{1};  // one-based opening line (1 for a standalone source file)
};

struct TextReplacement {
    std::size_t begin{}, end{};  // half-open UTF-8 byte range in the ORIGINAL source
    std::string text;
};

struct FormatPageResult {
    std::string formatted;
    std::vector<FormatIssue> issues;
    std::vector<TextReplacement> replacements;  // ascending, non-overlapping original ranges
    std::size_t formatted_blocks{}, changed_blocks{}, skipped_blocks{};
    bool cancelled{};
};

// Worker-only synchronous operation. Failed/unsupported fences retain their exact bytes;
// cancellation returns the original page with no replacements, even after earlier success.
FormatPageResult format_page(std::string_view source, std::string_view language, bool markdown,
                             const ToolOptions& options = {}, std::stop_token stop = {});

// Maps a caret/selection endpoint through replacements. Exact unchanged text and matching
// non-whitespace Unicode scalars are anchored; changed tokens use bounded look-ahead (32
// scalars, at most 65,536 comparisons), then a proportional fallback. O(input length +
// fixed comparison budget), constant alignment scratch space, always a UTF-8 boundary.
// Formatting may alter tokens, so mapping is a best-effort logical position, not identity.
std::size_t mapped_offset(std::string_view old_source,
                          const std::vector<TextReplacement>& replacements, std::size_t position);
}  // namespace notaker
