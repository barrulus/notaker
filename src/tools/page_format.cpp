#include <algorithm>
#include <array>
#include <cstdint>
#include <notaker/document.hpp>
#include <notaker/markdown.hpp>
#include <notaker/page_format.hpp>
#include <stdexcept>

namespace notaker {
namespace {
bool space(char value) {
    return value == ' ' || value == '\t' || value == '\r' || value == '\n' || value == '\f' ||
           value == '\v';
}

bool content(std::string_view text) {
    return std::any_of(text.begin(), text.end(), [](char c) { return !space(c); });
}

std::size_t boundary(std::string_view text, std::size_t at) {
    at = std::min(at, text.size());
    while (at > 0 && at < text.size() && (static_cast<unsigned char>(text[at]) & 0xc0U) == 0x80U)
        --at;
    return at;
}

struct Scalar {
    std::size_t begin{}, end{};
};

Scalar next(std::string_view text, std::size_t at) {
    while (at < text.size() && space(text[at]))
        ++at;
    auto end = at;
    if (end < text.size()) {
        ++end;
        while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0U) == 0x80U)
            ++end;
    }
    return {at, end};
}

bool equal(std::string_view a, Scalar x, std::string_view b, Scalar y) {
    return x.begin < x.end && y.begin < y.end &&
           a.substr(x.begin, x.end - x.begin) == b.substr(y.begin, y.end - y.begin);
}

std::size_t gap(std::string_view replacement, std::size_t old_begin, std::size_t old_end,
                std::size_t new_begin, std::size_t new_end, std::size_t position) {
    if (position >= old_end)
        return boundary(replacement, new_end);
    const auto length = old_end - old_begin;
    const auto relative = position > old_begin ? position - old_begin : 0;
    const auto mapped = length ? static_cast<std::size_t>(static_cast<long double>(relative) *
                                                          (new_end - new_begin) / length)
                               : 0;
    return boundary(replacement, new_begin + mapped);
}

std::size_t map_inner(std::string_view old, std::string_view fresh, std::size_t position) {
    position = boundary(old, position);
    if (position == old.size())
        return fresh.size();
    std::size_t prefix = 0;
    while (prefix < old.size() && prefix < fresh.size() && old[prefix] == fresh[prefix])
        ++prefix;
    prefix = std::min(boundary(old, prefix), boundary(fresh, prefix));
    if (prefix && position <= prefix)
        return position;
    std::size_t suffix = 0;
    while (suffix < old.size() - prefix && suffix < fresh.size() - prefix &&
           old[old.size() - suffix - 1] == fresh[fresh.size() - suffix - 1])
        ++suffix;
    // A byte-equal suffix can start in the middle of a scalar; advance to its next boundary.
    while (suffix &&
           ((old.size() > suffix &&
             (static_cast<unsigned char>(old[old.size() - suffix]) & 0xc0U) == 0x80U) ||
            (fresh.size() > suffix &&
             (static_cast<unsigned char>(fresh[fresh.size() - suffix]) & 0xc0U) == 0x80U)))
        --suffix;
    if (position >= old.size() - suffix)
        return fresh.size() - (old.size() - position);
    const auto old_end = old.size() - suffix, new_end = fresh.size() - suffix;
    const auto a = old.substr(0, old_end), b = fresh.substr(0, new_end);
    std::size_t left = prefix, right = prefix, budget = 65536;
    for (;;) {
        const auto x = next(a, left), y = next(b, right);
        if (position <= x.begin)
            return gap(fresh, left, x.begin, right, y.begin, position);
        if (x.begin == x.end || y.begin == y.end)
            return gap(fresh, left, old_end, right, new_end, position);
        if (equal(a, x, b, y)) {
            if (position < x.end)
                return y.begin;
            left = x.end;
            right = y.end;
            continue;
        }
        std::array<Scalar, 32> xs{}, ys{};
        std::size_t nx = 0, ny = 0, at = left;
        while (nx < xs.size()) {
            const auto unit = next(a, at);
            if (unit.begin == unit.end)
                break;
            xs[nx++] = unit;
            at = unit.end;
        }
        at = right;
        while (ny < ys.size()) {
            const auto unit = next(b, at);
            if (unit.begin == unit.end)
                break;
            ys[ny++] = unit;
            at = unit.end;
        }
        bool anchored = false;
        for (std::size_t distance = 1; distance < nx + ny && !anchored && budget; ++distance) {
            for (std::size_t i = 0; i < nx && i <= distance && budget; ++i) {
                const auto j = distance - i;
                if (j >= ny)
                    continue;
                --budget;
                if (!equal(a, xs[i], b, ys[j]))
                    continue;
                if (position <= xs[i].begin)
                    return gap(fresh, left, xs[i].begin, right, ys[j].begin, position);
                left = xs[i].begin;
                right = ys[j].begin;
                anchored = true;
                break;
            }
        }
        if (!anchored)
            return gap(fresh, left, old_end, right, new_end, position);
    }
}

bool breaks_fence(std::string_view source, const CodeFence& fence, std::string_view formatted) {
    const auto opener = source.substr(fence.open_begin, fence.content_begin - fence.open_begin);
    std::size_t at = 0;
    while (at < opener.size()) {
        if (opener[at] != '`' && opener[at] != '~') {
            ++at;
            continue;
        }
        const auto marker = opener[at];
        auto end = at;
        while (end < opener.size() && opener[end] == marker)
            ++end;
        if (end - at < 3) {
            at = end;
            continue;
        }
        const auto required = end - at;
        for (std::size_t start = 0; start < formatted.size();) {
            auto stop = formatted.find('\n', start);
            if (stop == formatted.npos)
                stop = formatted.size();
            auto line = formatted.substr(start, stop - start);
            while (!line.empty() && space(line.front()))
                line.remove_prefix(1);
            std::size_t count = 0;
            while (count < line.size() && line[count] == marker)
                ++count;
            if (count >= required && !content(line.substr(count)))
                return true;
            start = stop < formatted.size() ? stop + 1 : stop;
        }
        return false;
    }
    return true;  // Never edit a payload whose opener cannot be verified.
}

std::string preserve_crlf(std::string_view old, std::string text) {
    bool crlf = false;
    for (std::size_t i = 0; i < old.size(); ++i)
        if (old[i] == '\n') {
            if (i == 0 || old[i - 1] != '\r')
                return text;
            crlf = true;
        }
    if (!crlf)
        return text;
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n' && (i == 0 || text[i - 1] != '\r'))
            result += '\r';
        result += text[i];
    }
    return result;
}
}  // namespace

FormatPageResult format_page(std::string_view source, std::string_view language, bool markdown,
                             const ToolOptions& options, std::stop_token stop) {
    FormatPageResult result;
    result.formatted = source;
    auto cancel = [&] {
        if (!stop.stop_requested())
            return false;
        result.cancelled = true;
        result.formatted = source;
        result.replacements.clear();
        result.changed_blocks = 0;
        return true;
    };
    if (cancel())
        return result;
    if (!Document::valid_utf8(source) || source.find('\0') != source.npos) {
        result.issues.push_back(
            {std::string(language), "Source must be UTF-8 text without NUL bytes", 1});
        result.skipped_blocks = 1;
        return result;
    }
    auto format = [&](std::string_view lang, std::string_view code, std::size_t begin,
                      std::size_t end, std::size_t line, const CodeFence* fence) {
        auto skip = [&](std::string message) {
            ++result.skipped_blocks;
            result.issues.push_back({std::string(lang), std::move(message), line});
        };
        const auto canonical = canonical_language(lang);
        if (lang.empty()) {
            skip("Unlabelled code block kept unchanged; add a language label");
            return;
        }
        if (!formatter_configured(canonical, options)) {
            skip("No formatter configured for " + std::string(lang) +
                 "; scan or add one in Settings → Code");
            return;
        }
        if (fence && !fence->source_verified) {
            skip("Code block source range cannot be verified; kept unchanged");
            return;
        }
        try {
            const auto formatted = format_code(canonical, code, options, stop);
            if (stop.stop_requested())
                return;
            if (!formatted.success) {
                skip(formatted.message.empty() ? "Formatter failed; block kept unchanged"
                                               : formatted.message);
                return;
            }
            if (!Document::valid_utf8(formatted.formatted) ||
                formatted.formatted.find('\0') != std::string::npos) {
                skip("Formatter returned invalid text; block kept unchanged");
                return;
            }
            if (content(code) && !content(formatted.formatted)) {
                skip("Formatter returned empty content for a nonempty block; block kept unchanged");
                return;
            }
            if (fence && formatted.formatted != code &&
                breaks_fence(source, *fence, formatted.formatted)) {
                skip("Formatter output could close the Markdown fence; block kept unchanged");
                return;
            }
            auto replacement = fence ? fence_replacement(*fence, formatted.formatted)
                                     : preserve_crlf(code, formatted.formatted);
            ++result.formatted_blocks;
            if (replacement != source.substr(begin, end - begin)) {
                result.replacements.push_back({begin, end, std::move(replacement)});
                ++result.changed_blocks;
            }
        } catch (const std::exception& error) {
            skip(error.what());
        }
    };
    if (!markdown) {
        format(language, source, 0, source.size(), 1, nullptr);
    } else {
        const auto fences = code_fences(source);
        std::size_t scanned = 0, line = 1;
        for (const auto& fence : fences) {
            if (cancel())
                return result;
            // Task blocks are application metadata. Even an explicit external
            // formatter configuration must not rewrite their IDs or fields.
            if (canonical_language(fence.language) == "task")
                continue;
            while (scanned < fence.open_begin)
                if (source[scanned++] == '\n')
                    ++line;
            format(fence.language, fence.text, fence.content_begin, fence.content_end, line,
                   &fence);
        }
    }
    if (cancel())
        return result;
    for (auto it = result.replacements.rbegin(); it != result.replacements.rend(); ++it)
        result.formatted.replace(it->begin, it->end - it->begin, it->text);
    return result;
}

std::size_t mapped_offset(std::string_view old_source,
                          const std::vector<TextReplacement>& replacements, std::size_t position) {
    position = boundary(old_source, position);
    std::size_t previous = 0;
    for (const auto& replacement : replacements) {
        if (replacement.begin < previous || replacement.begin > replacement.end ||
            replacement.end > old_source.size() ||
            boundary(old_source, replacement.begin) != replacement.begin ||
            boundary(old_source, replacement.end) != replacement.end)
            throw std::invalid_argument(
                "Formatting replacements must be sorted non-overlapping UTF-8 source ranges");
        previous = replacement.end;
    }
    previous = 0;
    std::size_t mapped = 0;
    for (const auto& replacement : replacements) {
        if (position < replacement.begin)
            return mapped + position - previous;
        mapped += replacement.begin - previous;
        if (position < replacement.end ||
            (position == replacement.begin && replacement.begin == replacement.end))
            return mapped + map_inner(old_source.substr(replacement.begin,
                                                        replacement.end - replacement.begin),
                                      replacement.text, position - replacement.begin);
        mapped += replacement.text.size();
        previous = replacement.end;
    }
    return mapped + position - previous;
}
}  // namespace notaker
