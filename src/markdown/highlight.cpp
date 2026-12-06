#include <algorithm>
#include <cstdint>
#include <notaker/markdown.hpp>

extern "C" bool notaker_highlight(const char*, std::size_t, const char*, std::size_t, void*,
                                  void (*)(void*, std::size_t, std::size_t, std::uint32_t));

namespace notaker {
std::vector<SyntaxSpan> highlight_code(std::string_view source, std::string_view language) {
    if (source.empty() || language.empty())
        return {};

    struct Result {
        std::vector<SyntaxSpan> spans;
        bool failed{};
    } result;

    static_assert(static_cast<unsigned>(SyntaxKind::type) == 5);
    const bool success = notaker_highlight(
        source.data(), source.size(), language.data(), language.size(), &result,
        [](void* context, std::size_t begin, std::size_t end, std::uint32_t kind) noexcept {
            auto& out = *static_cast<Result*>(context);
            if (out.failed)
                return;
            try {
                out.spans.push_back({begin, end, static_cast<SyntaxKind>(kind)});
            } catch (...) {
                out.failed = true;
            }
        });
    if (!success || result.failed)
        return {};
    return std::move(result.spans);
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
