#include <algorithm>
#include <cctype>
#include <limits>
#include <map>
#include <md4c-html.h>
#include <md4c.h>
#include <notaker/markdown.hpp>
#include <stdexcept>
#include <utf8proc.h>
#include <utility>

namespace notaker {
namespace {
// MD4C's public companion renderer supplies the complete HTML entity table.
// Only parser-recognized entity tokens enter this helper, never document HTML;
// its fixed paragraph wrapper is discarded and its text escapes decoded once.
std::string entity(std::string_view token) {
    std::string rendered;
    const auto output = [](const char* text, MD_SIZE size, void* data) {
        static_cast<std::string*>(data)->append(text, size);
    };
    if (md_html(token.data(), static_cast<MD_SIZE>(token.size()), output, &rendered, MD_FLAG_NOHTML,
                0) != 0 ||
        !rendered.starts_with("<p>") || !rendered.ends_with("</p>\n"))
        return std::string(token);
    const auto text = std::string_view(rendered).substr(3, rendered.size() - 8);
    std::string decoded;
    for (std::size_t i = 0; i < text.size();) {
        const auto remaining = text.substr(i);
        if (remaining.starts_with("&amp;")) {
            decoded += '&';
            i += 5;
        } else if (remaining.starts_with("&lt;")) {
            decoded += '<';
            i += 4;
        } else if (remaining.starts_with("&gt;")) {
            decoded += '>';
            i += 4;
        } else if (remaining.starts_with("&quot;")) {
            decoded += '\"';
            i += 6;
        } else {
            decoded += text[i];
            ++i;
        }
    }
    return decoded;
}

std::string attribute(const MD_ATTRIBUTE& a) {
    if (!a.text)
        return {};
    if (!a.substr_types || !a.substr_offsets)
        return std::string(a.text, a.size);
    std::string result;
    for (std::size_t i = 0; a.substr_offsets[i] < a.size; ++i) {
        const auto text = std::string_view(a.text + a.substr_offsets[i],
                                           a.substr_offsets[i + 1] - a.substr_offsets[i]);
        if (a.substr_types[i] == MD_TEXT_ENTITY)
            result += entity(text);
        else if (a.substr_types[i] == MD_TEXT_NULLCHAR)
            result += "\xef\xbf\xbd";
        else
            result += text;
    }
    return result;
}

std::string language_name(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == s.npos)
        return {};
    s.remove_prefix(first);
    s = s.substr(0, s.find_first_of(" \t\r\n"));
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

struct Span {
    unsigned flags{};
    std::string target;
    std::optional<std::size_t> begin{};
    std::size_t end{};
    MD_SPANTYPE kind{};
};

struct ImageToken {
    std::size_t begin{}, alt_begin{}, alt_end{}, end{};
    std::optional<std::size_t> destination;
};

// MD4C supplies source pointers for image text/destinations, but not the image
// delimiters. Recover only tokens anchored to those pointers; do not match an
// image merely by its label or URL (both may occur elsewhere in the note).
std::optional<ImageToken> image_token(std::string_view source, std::size_t begin) {
    if (source.substr(begin, 2) != "![")
        return {};
    auto at = begin + 2;
    unsigned depth = 1;
    for (; at < source.size(); ++at) {
        if (source[at] == '\\' && at + 1 < source.size()) {
            ++at;
        } else if (source[at] == '`') {
            auto stop = at;
            while (stop < source.size() && source[stop] == '`')
                ++stop;
            const auto marker = source.substr(at, stop - at);
            auto close = source.find(marker, stop);
            while (close != source.npos &&
                   ((close && source[close - 1] == '`') || (close + marker.size() < source.size() &&
                                                            source[close + marker.size()] == '`')))
                close = source.find(marker, close + marker.size());
            if (close != source.npos)
                at = close + marker.size() - 1;
        } else if (source[at] == '[') {
            ++depth;
        } else if (source[at] == ']' && --depth == 0) {
            break;
        }
    }
    if (at == source.size())
        return {};
    ImageToken token{begin, begin + 2, at, at + 1, {}};
    auto suffix = at + 1;
    if (suffix < source.size() && source[suffix] == '(') {
        ++suffix;
        auto skip_space = [&] {
            while (suffix < source.size() &&
                   std::string_view(" \t\r\n").find(source[suffix]) != std::string_view::npos)
                ++suffix;
        };
        skip_space();
        token.destination = suffix;
        if (suffix < source.size() && source[suffix] == '<') {
            token.destination = ++suffix;
            while (suffix < source.size() && source[suffix] != '>' && source[suffix] != '\n') {
                if (source[suffix] == '\\' && suffix + 1 < source.size())
                    ++suffix;
                ++suffix;
            }
            if (suffix == source.size() || source[suffix] != '>')
                return {};
            ++suffix;
        } else {
            unsigned parentheses = 0;
            while (suffix < source.size()) {
                const auto c = source[suffix];
                if (c == '\\' && suffix + 1 < source.size()) {
                    suffix += 2;
                    continue;
                }
                if (c == '(')
                    ++parentheses;
                else if (c == ')') {
                    if (!parentheses)
                        break;
                    --parentheses;
                } else if (std::string_view(" \t\r\n").find(c) != std::string_view::npos)
                    break;
                ++suffix;
            }
        }
        skip_space();
        if (suffix < source.size() &&
            (source[suffix] == '"' || source[suffix] == '\'' || source[suffix] == '(')) {
            const char close = source[suffix] == '(' ? ')' : source[suffix];
            ++suffix;
            while (suffix < source.size() && source[suffix] != close) {
                if (source[suffix] == '\\' && suffix + 1 < source.size())
                    ++suffix;
                ++suffix;
            }
            if (suffix == source.size())
                return {};
            ++suffix;
            skip_space();
        }
        if (suffix < source.size() && source[suffix] == ')')
            token.end = suffix + 1;
        else
            return {};
    } else if (suffix < source.size() && source[suffix] == '[') {
        for (++suffix; suffix < source.size(); ++suffix) {
            if (source[suffix] == '\\' && suffix + 1 < source.size())
                ++suffix;
            else if (source[suffix] == ']') {
                token.end = suffix + 1;
                break;
            } else if (source[suffix] == '[')
                break;
        }
    }
    return token;
}

struct Parser {
    std::string_view source;
    MarkdownDocument doc;
    std::vector<Span> spans{{}};
    std::vector<std::optional<unsigned>> ordered;
    unsigned quote_depth{}, list_depth{};
    bool item_pending{};
    unsigned image_depth{};
    std::string image_text;
    std::size_t source_cursor{}, image_search_begin{};
    std::optional<std::size_t> image_first{}, image_last{}, image_destination{};
    std::size_t active{std::numeric_limits<std::size_t>::max()};

    void block(BlockKind kind, unsigned level = 0) {
        item_pending = false;
        doc.blocks.push_back({kind, level, {}, {}, {}, {}});
        active = doc.blocks.size() - 1;
    }

    void append(std::string_view text, std::optional<std::size_t> begin = {}, std::size_t end = 0) {
        item_pending = false;
        if (image_depth) {
            image_text.append(text);
            if (begin) {
                image_first = image_first ? std::min(*image_first, *begin) : *begin;
                image_last = image_last ? std::max(*image_last, end) : end;
            }
            return;
        }
        if (active >= doc.blocks.size())
            block(BlockKind::paragraph);
        auto& b = doc.blocks[active];
        const auto& s = spans.back();
        b.text.append(text);
        if (begin) {
            if (!b.runs.empty()) {
                auto& previous = b.runs.back();
                if ((previous.flags & image) && previous.source_begin &&
                    *begin >= *previous.source_begin && *begin < previous.source_end) {
                    // An unresolved suffix can follow a valid shortcut image.
                    // MD4C's next text callback proves the suffix is ordinary
                    // text; discard the candidate rather than consuming it.
                    previous.source_begin.reset();
                    previous.source_end = 0;
                    source_cursor = *begin;
                }
            }
            source_cursor = std::max(source_cursor, end);
            if (!b.source_begin)
                b.source_begin = *begin;
            b.source_end = end;
            if (!spans.back().begin)
                spans.back().begin = *begin;
            spans.back().end = end;
        }
        if (!begin && !(s.flags & image) && !b.runs.empty() && !b.runs.back().source_begin &&
            b.runs.back().flags == s.flags && b.runs.back().target == s.target)
            b.runs.back().text.append(text);
        else
            b.runs.push_back({std::string(text), s.flags, s.target, begin, end});
    }

    std::optional<ImageToken> image_source() const {
        std::optional<ImageToken> found;
        const auto limit = image_first.value_or(image_destination.value_or(image_search_begin));
        for (auto at = source.find("![", image_search_begin); at != source.npos && at <= limit;
             at = source.find("![", at + 2)) {
            std::size_t slashes = 0;
            for (auto before = at; before && source[before - 1] == '\\'; --before)
                ++slashes;
            if (slashes % 2)
                continue;
            const auto token = image_token(source, at);
            if (!token)
                continue;
            if (image_first && (*image_first < token->alt_begin || *image_last > token->alt_end))
                continue;
            const bool destination_matches =
                token->destination && image_destination && token->destination == image_destination;
            if (token->destination && image_destination && !destination_matches)
                continue;
            if (!image_first && !destination_matches)
                continue;
            if (found)
                return {};  // Ambiguous nested markup stays protected in Source mode.
            found = token;
        }
        return found;
    }
};

int enter_block(MD_BLOCKTYPE kind, void* detail, void* user) {
    auto& p = *static_cast<Parser*>(user);
    switch (kind) {
        case MD_BLOCK_QUOTE:
            ++p.quote_depth;
            break;
        case MD_BLOCK_UL:
            ++p.list_depth;
            p.ordered.push_back(std::nullopt);
            break;
        case MD_BLOCK_OL:
            ++p.list_depth;
            p.ordered.push_back(static_cast<MD_BLOCK_OL_DETAIL*>(detail)->start);
            break;
        case MD_BLOCK_LI: {
            // Tight lists omit MD_BLOCK_P callbacks. Start the item here so its
            // inline content cannot be appended to the preceding paragraph/item.
            p.block(BlockKind::list_item, p.list_depth);
            const auto& d = *static_cast<MD_BLOCK_LI_DETAIL*>(detail);
            if (d.is_task) {
                p.doc.blocks.back().task_checked = d.task_mark == 'x' || d.task_mark == 'X';
                p.doc.blocks.back().task_marker = d.task_mark_offset;
            } else if (!p.ordered.empty() && p.ordered.back())
                p.append(std::to_string(*p.ordered.back()) + ". ");
            else
                p.append("• ");
            if (!p.ordered.empty() && p.ordered.back())
                ++*p.ordered.back();
            p.item_pending = true;
            break;
        }
        case MD_BLOCK_P:
            // Loose lists emit a paragraph for their first item body; reuse the
            // item block. Later paragraphs remain distinct blocks.
            if (!p.item_pending)
                p.block(p.quote_depth ? BlockKind::quote : BlockKind::paragraph, p.quote_depth);
            p.item_pending = false;
            break;
        case MD_BLOCK_H:
            p.block(BlockKind::heading, static_cast<MD_BLOCK_H_DETAIL*>(detail)->level);
            break;
        case MD_BLOCK_CODE:
            p.block(BlockKind::code);
            p.doc.blocks.back().language =
                attribute(static_cast<MD_BLOCK_CODE_DETAIL*>(detail)->lang);
            break;
        case MD_BLOCK_HTML:
            p.block(BlockKind::paragraph);
            break;
        case MD_BLOCK_HR:
            p.block(BlockKind::rule);
            break;
        case MD_BLOCK_TR:
            p.block(BlockKind::table_row);
            break;
        case MD_BLOCK_TD:
        case MD_BLOCK_TH:
            if (p.active < p.doc.blocks.size() && !p.doc.blocks[p.active].text.empty())
                p.append("  |  ");
            break;
        default:
            break;
    }
    return 0;
}

int leave_block(MD_BLOCKTYPE kind, void*, void* user) {
    auto& p = *static_cast<Parser*>(user);
    if (kind == MD_BLOCK_QUOTE && p.quote_depth)
        --p.quote_depth;
    if ((kind == MD_BLOCK_UL || kind == MD_BLOCK_OL) && p.list_depth) {
        --p.list_depth;
        p.ordered.pop_back();
    }
    if (kind == MD_BLOCK_LI)
        p.item_pending = false;
    return 0;
}

int enter_span(MD_SPANTYPE kind, void* detail, void* user) {
    auto& p = *static_cast<Parser*>(user);
    auto s = p.spans.back();
    s.begin.reset();
    s.end = 0;
    s.kind = kind;
    switch (kind) {
        case MD_SPAN_EM:
            s.flags |= emphasis;
            break;
        case MD_SPAN_STRONG:
            s.flags |= strong;
            break;
        case MD_SPAN_CODE:
            s.flags |= inline_code;
            break;
        case MD_SPAN_DEL:
            s.flags |= strike;
            break;
        case MD_SPAN_A:
            s.flags |= link;
            s.target = attribute(static_cast<MD_SPAN_A_DETAIL*>(detail)->href);
            break;
        case MD_SPAN_IMG:
            s.flags |= image;
            s.target = attribute(static_cast<MD_SPAN_IMG_DETAIL*>(detail)->src);
            if (p.image_depth++ == 0) {
                p.image_text.clear();
                p.image_search_begin = p.source_cursor;
                p.image_first.reset();
                p.image_last.reset();
                p.image_destination.reset();
                const auto& src = static_cast<MD_SPAN_IMG_DETAIL*>(detail)->src;
                const auto address = reinterpret_cast<std::uintptr_t>(src.text);
                const auto base = reinterpret_cast<std::uintptr_t>(p.source.data());
                if (address >= base && address - base <= p.source.size() &&
                    src.size <= p.source.size() - (address - base))
                    p.image_destination = address - base;
            }
            break;
        default:
            break;
    }
    p.spans.push_back(std::move(s));
    // Preserve images whose alternate text is empty as a resource-bearing run.
    if (kind == MD_SPAN_IMG)
        p.append("");
    return 0;
}

int leave_span(MD_SPANTYPE kind, void*, void* user) {
    auto& p = *static_cast<Parser*>(user);
    if (kind == MD_SPAN_IMG && p.image_depth && --p.image_depth == 0) {
        auto alt = std::move(p.image_text);
        if (const auto token = p.image_source())
            p.append(alt, token->begin, token->end);
        else
            p.append(alt);
    }
    if (p.spans.size() > 1) {
        const auto span = p.spans.back();
        p.spans.pop_back();
        if (span.begin) {
            auto begin = *span.begin, end = span.end;
            auto outer_begin = begin, outer_end = end;
            if (kind == MD_SPAN_EM || kind == MD_SPAN_STRONG || kind == MD_SPAN_DEL ||
                kind == MD_SPAN_CODE) {
                std::size_t count = kind == MD_SPAN_STRONG || kind == MD_SPAN_DEL ? 2 : 1;
                if (kind == MD_SPAN_CODE)
                    while (begin > count && p.source[begin - count - 1] == '`' &&
                           end + count < p.source.size() && p.source[end + count] == '`')
                        ++count;
                if (begin >= count && end + count <= p.source.size()) {
                    const auto opening = p.source.substr(begin - count, count);
                    const auto closing = p.source.substr(end, count);
                    if (opening == closing && (opening[0] == '*' || opening[0] == '_' ||
                                               opening[0] == '~' || opening[0] == '`')) {
                        outer_begin -= count;
                        outer_end += count;
                    }
                }
            } else if (kind == MD_SPAN_A && begin && p.source[begin - 1] == '[' &&
                       end < p.source.size() && p.source[end] == ']') {
                outer_begin = begin - 1;
                outer_end = end + 1;
                if (outer_end < p.source.size() && p.source[outer_end] == '(') {
                    unsigned depth = 1;
                    for (auto at = outer_end + 1; at < p.source.size(); ++at) {
                        if (p.source[at] == '\\') {
                            ++at;
                            continue;
                        }
                        if (p.source[at] == '(')
                            ++depth;
                        else if (p.source[at] == ')' && --depth == 0) {
                            outer_end = at + 1;
                            break;
                        }
                    }
                } else if (outer_end < p.source.size() && p.source[outer_end] == '[') {
                    const auto close = p.source.find(']', outer_end + 1);
                    if (close != p.source.npos)
                        outer_end = close + 1;
                }
            }
            if (outer_begin != begin && outer_end != end)
                p.doc.inline_sources.push_back({outer_begin, begin, end, outer_end});
            if (!p.spans.back().begin)
                p.spans.back().begin = outer_begin;
            p.spans.back().end = outer_end;
        }
    }
    return 0;
}

int text_callback(MD_TEXTTYPE kind, const MD_CHAR* text, MD_SIZE size, void* user) {
    auto& p = *static_cast<Parser*>(user);
    std::optional<std::size_t> begin;
    std::size_t end = 0;
    const auto address = reinterpret_cast<std::uintptr_t>(text);
    const auto base = reinterpret_cast<std::uintptr_t>(p.source.data());
    if (address >= base && address - base <= p.source.size() &&
        size <= p.source.size() - (address - base)) {
        begin = address - base;
        end = *begin + size;
        // MD4C reports the escaped punctuation without its backslash.
        if (kind == MD_TEXT_NORMAL && size == 1 && *begin > 0 && p.source[*begin - 1] == '\\' &&
            std::ispunct(static_cast<unsigned char>(*text)))
            --*begin;
    }
    if ((kind == MD_TEXT_SOFTBR || kind == MD_TEXT_BR) && (!begin || size == 0) &&
        p.active < p.doc.blocks.size()) {
        const auto previous = p.doc.blocks[p.active].source_end;
        const auto newline = p.source.find('\n', previous);
        if (newline != p.source.npos) {
            begin = previous;
            end = newline + 1;
        }
    }
    if (kind == MD_TEXT_NULLCHAR)
        p.append("\xef\xbf\xbd", begin, end);
    else if (kind == MD_TEXT_ENTITY)
        p.append(entity(std::string_view(text, size)), begin, end);
    else if (kind == MD_TEXT_BR)
        p.append("\n", begin, end);
    else if (kind == MD_TEXT_SOFTBR)
        p.append(" ", begin, end);
    else
        p.append(std::string_view(text, size), begin, end);
    return 0;
}

struct Line {
    std::size_t begin, end, next;
    std::string_view text;
};

Line line_at(std::string_view source, std::size_t at) {
    const auto end = source.find('\n', at);
    const auto stop = end == source.npos ? source.size() : end;
    auto text = source.substr(at, stop - at);
    if (!text.empty() && text.back() == '\r')
        text.remove_suffix(1);
    return {at, stop, end == source.npos ? source.size() : end + 1, text};
}

struct FenceMark {
    char mark{};
    std::size_t length{}, indent{};
    std::string_view info;
};

FenceMark fence_mark(std::string_view line) {
    std::size_t i = 0;
    while (i < line.size() && line[i] == ' ' && i < 4)
        ++i;
    if (i > 3 || i == line.size() || (line[i] != '`' && line[i] != '~'))
        return {};
    auto start = i;
    while (i < line.size() && line[i] == line[start])
        ++i;
    if (i - start < 3)
        return {};
    return {line[start], i - start, start, line.substr(i)};
}
}  // namespace

namespace {
struct FenceCandidate {
    std::size_t line{}, marker{};
    FenceMark mark;
    std::string prefix;
    bool list_marker{};
};

// Candidate recognition is intentionally permissive. MD4C alone decides which
// lines open blocks; this scan only locates their delimiters in the source.
std::optional<FenceCandidate> candidate(const Line& line, std::size_t index) {
    std::size_t i = 0;
    std::string prefix;
    bool list_marker = false;
    while (i < line.text.size()) {
        const auto c = line.text[i];
        if (c == ' ' || c == '\t' || c == '>') {
            prefix += c;
            ++i;
        } else if ((c == '-' || c == '+' || c == '*') && i + 1 < line.text.size() &&
                   (line.text[i + 1] == ' ' || line.text[i + 1] == '\t')) {
            list_marker = true;
            prefix += ' ';
            ++i;
        } else if (c >= '0' && c <= '9') {
            auto end = i;
            while (end < line.text.size() && line.text[end] >= '0' && line.text[end] <= '9')
                ++end;
            if (end - i > 9 || end + 1 >= line.text.size() ||
                (line.text[end] != '.' && line.text[end] != ')') ||
                (line.text[end + 1] != ' ' && line.text[end + 1] != '\t'))
                return {};
            list_marker = true;
            prefix.append(end + 1 - i, ' ');
            i = end + 1;
        } else {
            break;
        }
    }
    auto mark = fence_mark(line.text.substr(i));
    if (!mark.mark)
        return {};
    return FenceCandidate{index, line.begin + i, mark, std::move(prefix), list_marker};
}

struct CodeChunk {
    std::string text;
    std::optional<std::size_t> offset;
};

struct ParsedFence {
    char marker{};
    std::string language;
    bool innermost_quote{};
    std::optional<std::size_t> info;
    std::size_t preceding{}, lists{}, quotes{};
    std::vector<std::vector<CodeChunk>> lines;
    std::vector<CodeChunk> pending;
};

std::optional<std::size_t> pointer_offset(std::string_view source, const char* ptr,
                                          std::size_t size = 0) {
    const auto p = reinterpret_cast<std::uintptr_t>(ptr);
    const auto base = reinterpret_cast<std::uintptr_t>(source.data());
    if (p < base || p >= base + source.size() || size > base + source.size() - p)
        return {};
    return p - base;
}

std::size_t column(std::string_view text, std::size_t end) {
    std::size_t col = 0;
    for (std::size_t i = 0; i < end; ++i)
        col += text[i] == '\t' ? 4 - col % 4 : 1;
    return col;
}

// Map expanded indentation back to the original spaces/tab. A tab can cover
// several normalized bytes; each of those bytes maps to the original tab.
std::size_t whitespace_start(const Line& line, std::size_t end, std::size_t width) {
    if (!width)
        return end;
    auto start = end;
    while (start > line.begin &&
           (line.text[start - line.begin - 1] == ' ' || line.text[start - line.begin - 1] == '\t'))
        --start;
    const auto end_column = column(line.text, end - line.begin);
    const auto target = end_column > width ? end_column - width : 0;
    auto col = column(line.text, start - line.begin);
    while (start < end) {
        const auto next = col + (line.text[start - line.begin] == '\t' ? 4 - col % 4 : 1);
        if (next > target)
            break;
        col = next;
        ++start;
    }
    return start;
}
}  // namespace

std::vector<CodeFence> code_fences(std::string_view source) {
    if (source.size() > std::numeric_limits<MD_SIZE>::max())
        return {};
    std::vector<Line> lines;
    std::vector<FenceCandidate> candidates;
    for (std::size_t at = 0; at < source.size();) {
        const auto line = line_at(source, at);
        if (auto c = candidate(line, lines.size()))
            candidates.push_back(std::move(*c));
        lines.push_back(line);
        at = line.next;
    }
    auto source_line = [&](std::size_t offset) {
        const auto it = std::upper_bound(
            lines.begin(), lines.end(), offset,
            [](std::size_t value, const Line& line) { return value < line.begin; });
        return it == lines.begin() ? std::size_t{0}
                                   : static_cast<std::size_t>(it - lines.begin() - 1);
    };

    struct Collector {
        std::string_view source;
        std::vector<ParsedFence> fences;
        std::optional<ParsedFence> active;
        std::size_t cursor{}, lists{}, quotes{};
        std::vector<MD_BLOCKTYPE> containers;

        void seen(const char* ptr, std::size_t size) {
            if (const auto at = pointer_offset(source, ptr, size))
                cursor = std::max(cursor, *at + size);
        }
    } collector{source, {}, {}, 0, 0, 0, {}};

    MD_PARSER parser{};
    parser.flags = MD_FLAG_TABLES | MD_FLAG_TASKLISTS | MD_FLAG_STRIKETHROUGH |
                   MD_FLAG_PERMISSIVEAUTOLINKS | MD_FLAG_NOHTML;
    parser.enter_block = [](MD_BLOCKTYPE type, void* detail, void* user) {
        auto& c = *static_cast<Collector*>(user);
        if (type == MD_BLOCK_UL || type == MD_BLOCK_OL)
            ++c.lists;
        if (type == MD_BLOCK_QUOTE)
            ++c.quotes;
        if (type == MD_BLOCK_UL || type == MD_BLOCK_OL || type == MD_BLOCK_QUOTE)
            c.containers.push_back(type);
        if (type == MD_BLOCK_CODE) {
            const auto& d = *static_cast<MD_BLOCK_CODE_DETAIL*>(detail);
            if (d.fence_char)
                c.active =
                    ParsedFence{d.fence_char,
                                language_name(attribute(d.lang)),
                                !c.containers.empty() && c.containers.back() == MD_BLOCK_QUOTE,
                                pointer_offset(c.source, d.info.text),
                                c.cursor,
                                c.lists,
                                c.quotes,
                                {},
                                {}};
        }
        return 0;
    };
    parser.leave_block = [](MD_BLOCKTYPE type, void*, void* user) {
        auto& c = *static_cast<Collector*>(user);
        if (type == MD_BLOCK_CODE && c.active) {
            if (!c.active->pending.empty())
                c.active->lines.push_back(std::move(c.active->pending));
            c.fences.push_back(std::move(*c.active));
            c.active.reset();
        }
        if (type == MD_BLOCK_UL || type == MD_BLOCK_OL)
            --c.lists;
        if (type == MD_BLOCK_QUOTE)
            --c.quotes;
        if (type == MD_BLOCK_UL || type == MD_BLOCK_OL || type == MD_BLOCK_QUOTE)
            c.containers.pop_back();
        return 0;
    };
    parser.enter_span = [](MD_SPANTYPE, void*, void*) { return 0; };
    parser.leave_span = [](MD_SPANTYPE, void*, void*) { return 0; };
    parser.text = [](MD_TEXTTYPE type, const char* text, MD_SIZE size, void* user) {
        auto& c = *static_cast<Collector*>(user);
        if (c.active) {
            std::string_view chunk(text, size);
            if (type == MD_TEXT_NULLCHAR) {
                c.active->pending.push_back({"\xef\xbf\xbd", pointer_offset(c.source, text)});
            } else {
                while (!chunk.empty()) {
                    const auto eol = chunk.find('\n');
                    const auto length = eol == chunk.npos ? chunk.size() : eol;
                    if (length)
                        c.active->pending.push_back(
                            {std::string(chunk.substr(0, length)),
                             pointer_offset(c.source, chunk.data(), length)});
                    if (eol == chunk.npos)
                        break;
                    c.active->lines.push_back(std::move(c.active->pending));
                    c.active->pending.clear();
                    chunk.remove_prefix(length + 1);
                }
            }
        }
        c.seen(text, size);
        return 0;
    };
    if (md_parse(source.data(), static_cast<MD_SIZE>(source.size()), &parser, &collector) != 0)
        return {};

    // Source-backed callbacks identify the opener even when the first several
    // lines are empty. Info-less empty fences use the parser's document order.
    std::vector<std::optional<std::size_t>> openings;
    for (const auto& parsed : collector.fences) {
        auto opening = parsed.info ? std::optional(source_line(*parsed.info)) : std::nullopt;
        for (std::size_t n = 0; !opening && n < parsed.lines.size(); ++n)
            for (const auto& chunk : parsed.lines[n])
                if (chunk.offset) {
                    const auto line = source_line(*chunk.offset);
                    if (line > n)
                        opening = line - n - 1;
                    break;
                }
        openings.push_back(opening);
    }
    const auto quote_indentation = [](std::string_view prefix) {
        std::vector<std::size_t> positions;
        std::size_t indent = 0;
        for (std::size_t i = 0; i < prefix.size(); ++i) {
            if (prefix[i] == '>') {
                positions.push_back(indent);
                if (i + 1 < prefix.size() && prefix[i + 1] == ' ')
                    ++i;
            } else
                indent += prefix[i] == '\t' ? 4 - indent % 4 : 1;
        }
        return positions;
    };
    std::vector<CodeFence> result;
    std::size_t cursor = 0;
    for (std::size_t f = 0; f < collector.fences.size(); ++f) {
        const auto& parsed = collector.fences[f];
        auto it = candidates.end();
        if (openings[f]) {
            it = std::lower_bound(
                candidates.begin(), candidates.end(), *openings[f],
                [](const FenceCandidate& c, std::size_t line) { return c.line < line; });
            if (it == candidates.end() || it->line != *openings[f])
                continue;
        } else {
            it = std::lower_bound(candidates.begin(), candidates.end(),
                                  std::max(cursor, parsed.preceding),
                                  [&](const FenceCandidate& c, std::size_t offset) {
                                      return lines[c.line].begin < offset;
                                  });
            while (it != candidates.end()) {
                const auto quotes =
                    static_cast<std::size_t>(std::count(it->prefix.begin(), it->prefix.end(), '>'));
                const bool wrong_container =
                    quotes != parsed.quotes || (!parsed.lists && it->list_marker) ||
                    (!parsed.lists && !parsed.quotes && column(it->prefix, it->prefix.size()) > 3);
                if (!wrong_container && it->mark.mark == parsed.marker &&
                    (it->mark.mark != '`' || it->mark.info.find('`') == it->mark.info.npos))
                    break;
                ++it;
            }
            if (it == candidates.end())
                continue;
        }
        const auto& opening = *it;
        const auto& first = lines[opening.line];
        const auto end_line = opening.line + 1 + parsed.lines.size();
        if (end_line > lines.size())
            continue;
        CodeFence fence;
        fence.language = parsed.language;
        fence.nested = parsed.lists != 0 || parsed.quotes != 0;
        fence.source_verified = openings[f].has_value();
        fence.open_begin = first.begin;
        fence.content_begin = first.next;
        fence.content_end = end_line < lines.size() ? lines[end_line].begin : source.size();
        fence.close_end = fence.content_end;
        fence.continuation_prefix = opening.prefix;
        // After the innermost quote marker MD4C retains extra opener spaces as
        // code indentation. New payload lines need only the quote's optional
        // separator, not that extra indentation (especially for empty fences).
        if (parsed.innermost_quote) {
            const auto quote = fence.continuation_prefix.rfind('>');
            if (quote != std::string::npos) {
                fence.continuation_prefix.resize(quote + 1);
                fence.continuation_prefix += ' ';
            }
        }
        fence.indent = static_cast<unsigned>(opening.prefix.size());
        if (first.end > first.begin && source[first.end - 1] == '\r')
            fence.newline = "\r\n";
        const auto closing = std::lower_bound(
            candidates.begin(), candidates.end(), end_line,
            [](const FenceCandidate& c, std::size_t line) { return c.line < line; });
        const bool another_opening = f + 1 < openings.size() && openings[f + 1] == end_line;
        bool matching_quotes = true;
        if (closing != candidates.end()) {
            const auto opened = quote_indentation(opening.prefix);
            const auto ended = quote_indentation(closing->prefix);
            matching_quotes = ended.size() <= opened.size();
            for (std::size_t q = 0; matching_quotes && parsed.lists && q < ended.size(); ++q)
                matching_quotes = ended[q] >= opened[q];
        }
        if (!another_opening && matching_quotes && closing != candidates.end() &&
            closing->line == end_line && !closing->list_marker &&
            closing->mark.mark == opening.mark.mark &&
            closing->mark.length >= opening.mark.length &&
            closing->mark.info.find_first_not_of(" \t") == closing->mark.info.npos) {
            fence.closed = true;
            fence.close_end = lines[end_line].next;
        }
        fence.original_content = std::string(
            source.substr(fence.content_begin, fence.content_end - fence.content_begin));
        for (std::size_t n = 0; n < parsed.lines.size(); ++n) {
            const auto& raw = lines[opening.line + 1 + n];
            const auto& chunks = parsed.lines[n];
            std::size_t synthetic = 0, prefix_end = raw.begin;
            for (const auto& chunk : chunks) {
                if (chunk.offset) {
                    prefix_end = whitespace_start(raw, *chunk.offset, synthetic);
                    break;
                }
                synthetic += chunk.text.size();
            }
            const bool raw_text = std::any_of(chunks.begin(), chunks.end(), [](const CodeChunk& c) {
                return c.offset.has_value();
            });
            std::string prefix = raw_text
                                     ? std::string(source.substr(raw.begin, prefix_end - raw.begin))
                                     : fence.continuation_prefix;
            // A container boundary can split a tab. Preserve its structural
            // columns as spaces before adding the formatter's code indentation.
            if (raw_text && synthetic) {
                const auto first_source =
                    std::find_if(chunks.begin(), chunks.end(),
                                 [](const CodeChunk& c) { return c.offset.has_value(); });
                const auto payload_column = column(raw.text, *first_source->offset - raw.begin);
                const auto prefix_column = column(raw.text, prefix_end - raw.begin);
                if (payload_column >= synthetic && payload_column - synthetic > prefix_column)
                    prefix.append(payload_column - synthetic - prefix_column, ' ');
            }
            fence.line_prefixes.push_back(std::move(prefix));
            std::size_t synthetic_source = prefix_end;
            for (const auto& chunk : chunks) {
                const auto begin = fence.text.size();
                fence.text += chunk.text;
                if (chunk.offset) {
                    const bool linear =
                        source.substr(*chunk.offset, chunk.text.size()) == chunk.text;
                    fence.source_ranges.push_back(
                        {begin, fence.text.size(), *chunk.offset, linear});
                } else {
                    for (std::size_t j = 0; j < chunk.text.size(); ++j) {
                        fence.source_ranges.push_back(
                            {begin + j, begin + j + 1, synthetic_source, false});
                        if (synthetic_source < raw.begin + raw.text.size() &&
                            source[synthetic_source] == '\t') {
                            const auto width =
                                4 - column(raw.text, synthetic_source - raw.begin) % 4;
                            const auto count = std::min(width, chunk.text.size() - j);
                            fence.source_ranges.back().end = begin + j + count;
                            j += count - 1;
                        }
                        if (synthetic_source < raw.begin + raw.text.size())
                            ++synthetic_source;
                    }
                }
            }
            const auto newline_at = raw.begin + raw.text.size();
            fence.source_ranges.push_back(
                {fence.text.size(), fence.text.size() + 1, newline_at, false});
            fence.text += '\n';
        }
        cursor = fence.close_end;
        result.push_back(std::move(fence));
    }
    return result;
}

std::optional<CodeFence> code_fence_at(std::string_view source, std::size_t byte) {
    for (auto& fence : code_fences(source))
        if (byte >= fence.open_begin &&
            (byte < fence.close_end ||
             (!fence.closed && fence.close_end == source.size() && byte == fence.close_end)))
            return fence;
    return std::nullopt;
}

std::string fence_text(std::string_view source, const CodeFence& fence) {
    if (fence.content_end > source.size() || fence.content_begin > fence.content_end)
        return {};
    return fence.text;
}

std::size_t fence_source_offset(std::string_view source, const CodeFence& fence,
                                std::size_t offset) {
    if (fence.content_end > source.size() || fence.content_begin > fence.content_end)
        return source.size();
    const auto it = std::upper_bound(
        fence.source_ranges.begin(), fence.source_ranges.end(), offset,
        [](std::size_t byte, const CodeSourceRange& range) { return byte < range.end; });
    if (it == fence.source_ranges.end())
        return fence.content_end;
    return std::min(source.size(), it->source_begin + (it->linear ? offset - it->begin : 0));
}

std::string fence_replacement(const CodeFence& fence, std::string_view formatted) {
    // Preserve even unusual quote spacing, tabs, CRLF and an absent final LF
    // when the tool reports no change.
    if (formatted == fence.text)
        return fence.original_content;
    if (!fence.source_verified)
        throw std::runtime_error(
            "Cannot safely replace an empty unlabelled code fence; add a language label first");
    std::string out;
    std::size_t index = 0;
    for (std::size_t at = 0; at < formatted.size();) {
        const auto line = line_at(formatted, at);
        out += index < fence.line_prefixes.size() ? fence.line_prefixes[index]
                                                  : fence.continuation_prefix;
        out += line.text;
        out += fence.newline;
        at = line.next;
        ++index;
    }
    return out;
}

std::string heading_anchor(std::string_view text) {
    std::string out;
    bool separator = false;
    for (std::size_t at = 0; at < text.size();) {
        utf8proc_int32_t cp;
        const auto length =
            utf8proc_iterate(reinterpret_cast<const utf8proc_uint8_t*>(text.data() + at),
                             static_cast<utf8proc_ssize_t>(text.size() - at), &cp);
        if (length <= 0) {
            ++at;
            continue;
        }
        at += static_cast<std::size_t>(length);
        const auto category = utf8proc_category(cp);
        if (category == UTF8PROC_CATEGORY_ZS || category == UTF8PROC_CATEGORY_ZL ||
            category == UTF8PROC_CATEGORY_ZP || cp == '\t' || cp == '\n' || cp == '\r') {
            separator = !out.empty();
            continue;
        }
        const bool word = (category >= UTF8PROC_CATEGORY_LU && category <= UTF8PROC_CATEGORY_NO);
        if (!word && cp != '-' && cp != '_')
            continue;
        if (separator)
            out += '-';
        separator = false;
        utf8proc_uint8_t bytes[4];
        const auto count = utf8proc_encode_char(utf8proc_tolower(cp), bytes);
        if (count > 0)
            out.append(reinterpret_cast<const char*>(bytes), static_cast<std::size_t>(count));
    }
    return out.empty() ? "section" : out;
}

std::optional<std::size_t> find_heading(const MarkdownDocument& document,
                                        std::string_view fragment) {
    if (fragment.starts_with('#'))
        fragment.remove_prefix(1);
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    std::string decoded;
    for (std::size_t i = 0; i < fragment.size(); ++i) {
        if (fragment[i] == '%') {
            if (i + 2 >= fragment.size() || hex(fragment[i + 1]) < 0 || hex(fragment[i + 2]) < 0)
                return {};
            decoded += static_cast<char>((hex(fragment[i + 1]) << 4) | hex(fragment[i + 2]));
            i += 2;
        } else
            decoded += fragment[i];
    }
    if (decoded.empty())
        return {};
    for (std::size_t i = 0; i < document.blocks.size(); ++i)
        if (document.blocks[i].kind == BlockKind::heading && document.blocks[i].id == decoded)
            return i;
    return {};
}

std::string fenced_code(std::string_view code, std::string_view language) {
    std::size_t longest = 0, run = 0;
    for (char c : code) {
        if (c == '`')
            longest = std::max(longest, ++run);
        else
            run = 0;
    }
    const std::string fence(std::max<std::size_t>(3, longest + 1), '`');
    std::string clean_language;
    for (unsigned char c : language)
        if (std::isalnum(c) || c == '+' || c == '-' || c == '_')
            clean_language += static_cast<char>(c);
    std::string result = fence + clean_language + "\n" + std::string(code);
    if (result.back() != '\n')
        result += '\n';
    return result + fence + "\n";
}

MarkdownDocument parse_markdown(std::string_view source) {
    if (source.size() > std::numeric_limits<MD_SIZE>::max())
        throw std::length_error("Markdown document exceeds parser limit");
    Parser p;
    p.source = source;
    MD_PARSER parser{};
    parser.flags = MD_FLAG_TABLES | MD_FLAG_TASKLISTS | MD_FLAG_STRIKETHROUGH |
                   MD_FLAG_PERMISSIVEAUTOLINKS | MD_FLAG_NOHTML;
    parser.enter_block = enter_block;
    parser.leave_block = leave_block;
    parser.enter_span = enter_span;
    parser.leave_span = leave_span;
    parser.text = text_callback;
    if (md_parse(source.data(), static_cast<MD_SIZE>(source.size()), &parser, &p) != 0)
        throw std::runtime_error("Markdown parser failed");
    std::map<std::string, unsigned> ids;
    for (auto& block : p.doc.blocks) {
        if (block.kind != BlockKind::heading)
            continue;
        const auto base = heading_anchor(block.text);
        const auto found = ids.find(base);
        unsigned suffix = found == ids.end() ? 0 : found->second;
        auto id = suffix ? base + "-" + std::to_string(suffix) : base;
        while (ids.contains(id))
            id = base + "-" + std::to_string(++suffix);
        ids.emplace(id, 1);
        ids[base] = suffix + 1;
        block.id = std::move(id);
    }
    p.doc.fences = code_fences(source);
    for (auto& block : p.doc.blocks)
        if (block.kind == BlockKind::code && block.source_begin)
            for (const auto& fence : p.doc.fences)
                if (*block.source_begin >= fence.content_begin &&
                    *block.source_begin <= fence.content_end) {
                    block.source_begin = fence.open_begin;
                    block.source_end = fence.close_end;
                    break;
                }
    return std::move(p.doc);
}
}  // namespace notaker
