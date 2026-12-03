#include <algorithm>
#include <cctype>
#include <limits>
#include <map>
#include <md4c.h>
#include <notaker/markdown.hpp>
#include <stdexcept>
#include <utility>

namespace notaker {
namespace {
std::string attribute(const MD_ATTRIBUTE& a) {
    return a.text ? std::string(a.text, a.size) : std::string{};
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
};

struct Parser {
    MarkdownDocument doc;
    std::vector<Span> spans{{}};
    std::vector<unsigned> ordered;
    unsigned quote_depth{}, list_depth{};
    bool item_pending{}, task{}, checked{};
    unsigned image_depth{};
    std::string image_text;
    std::size_t active{std::numeric_limits<std::size_t>::max()};

    void block(BlockKind kind, unsigned level = 0) {
        doc.blocks.push_back({kind, level, {}, {}, {}});
        active = doc.blocks.size() - 1;
    }

    void append(std::string_view text) {
        if (image_depth) {
            image_text.append(text);
            return;
        }
        if (active >= doc.blocks.size())
            block(BlockKind::paragraph);
        auto& b = doc.blocks[active];
        const auto& s = spans.back();
        b.text.append(text);
        if (!b.runs.empty() && b.runs.back().flags == s.flags && b.runs.back().target == s.target)
            b.runs.back().text.append(text);
        else
            b.runs.push_back({std::string(text), s.flags, s.target});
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
            p.ordered.push_back(0);
            break;
        case MD_BLOCK_OL:
            ++p.list_depth;
            p.ordered.push_back(static_cast<MD_BLOCK_OL_DETAIL*>(detail)->start);
            break;
        case MD_BLOCK_LI: {
            p.item_pending = true;
            const auto& d = *static_cast<MD_BLOCK_LI_DETAIL*>(detail);
            p.task = d.is_task != 0;
            p.checked = d.task_mark == 'x' || d.task_mark == 'X';
            break;
        }
        case MD_BLOCK_P:
            p.block(p.item_pending  ? BlockKind::list_item
                    : p.quote_depth ? BlockKind::quote
                                    : BlockKind::paragraph,
                    p.item_pending ? p.list_depth : p.quote_depth);
            if (p.item_pending) {
                if (p.task)
                    p.append(p.checked ? "[x] " : "[ ] ");
                else if (!p.ordered.empty() && p.ordered.back())
                    p.append(std::to_string(p.ordered.back()++) + ". ");
                else
                    p.append("• ");
                p.item_pending = false;
            }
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
            if (p.image_depth++ == 0)
                p.image_text.clear();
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
        p.append(alt);
    }
    if (p.spans.size() > 1)
        p.spans.pop_back();
    return 0;
}

int text_callback(MD_TEXTTYPE kind, const MD_CHAR* text, MD_SIZE size, void* user) {
    auto& p = *static_cast<Parser*>(user);
    if (kind == MD_TEXT_NULLCHAR)
        p.append("\xef\xbf\xbd");
    else if (kind == MD_TEXT_BR)
        p.append("\n");
    else if (kind == MD_TEXT_SOFTBR)
        p.append(" ");
    else
        p.append(std::string_view(text, size));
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

std::vector<CodeFence> code_fences(std::string_view source) {
    struct MarkedLine {
        Line line;
        FenceMark mark;
    };

    std::vector<MarkedLine> marked;
    for (std::size_t at = 0; at < source.size();) {
        auto line = line_at(source, at);
        at = line.next;
        auto mark = fence_mark(line.text);
        if (mark.mark)
            marked.push_back({line, mark});
    }
    std::vector<CodeFence> result;
    // Reverse skyline of eligible closing lengths: an earlier closer dominates
    // later closers of equal or shorter length. This avoids rescanning the whole
    // remaining document for every fence-like line in an unfinished code block.
    std::map<std::size_t, std::size_t> backticks, tildes;
    for (std::size_t n = marked.size(); n > 0; --n) {
        const auto index = n - 1;
        const auto& entry = marked[index];
        const auto& mark = entry.mark;
        auto& closers = mark.mark == '`' ? backticks : tildes;
        if (mark.mark != '`' || mark.info.find('`') == mark.info.npos) {
            CodeFence fence{language_name(mark.info),
                            entry.line.begin,
                            entry.line.next,
                            source.size(),
                            source.size(),
                            static_cast<unsigned>(mark.indent),
                            false};
            if (auto closing = closers.lower_bound(mark.length); closing != closers.end()) {
                const auto& line = marked[closing->second].line;
                fence.content_end = line.begin;
                fence.close_end = line.next;
                fence.closed = true;
            }
            result.push_back(std::move(fence));
        }
        if (mark.info.find_first_not_of(" \t") == mark.info.npos) {
            closers.erase(closers.begin(), closers.upper_bound(mark.length));
            closers[mark.length] = index;
        }
    }
    std::reverse(result.begin(), result.end());

    // The scanner supplies exact editable ranges. MD4C decides whether these are
    // actual top-level code blocks, excluding fence-like lines inside lists,
    // block quotes and other code blocks.
    struct Validation {
        std::string_view source;
        std::vector<CodeFence>* candidates;
        std::vector<bool> accepted;
        unsigned containers{};
        bool code{};

        bool accept(const char* ptr, bool opening = false) {
            const auto address = reinterpret_cast<std::uintptr_t>(ptr);
            const auto base = reinterpret_cast<std::uintptr_t>(source.data());
            if (address < base || address >= base + source.size())
                return false;
            const auto offset = address - base;
            const auto found = std::upper_bound(
                candidates->begin(), candidates->end(), offset,
                [opening](std::size_t value, const CodeFence& fence) {
                    return value < (opening ? fence.open_begin : fence.content_begin);
                });
            if (found == candidates->begin())
                return true;
            const auto candidate = std::prev(found);
            const auto index = static_cast<std::size_t>(candidate - candidates->begin());
            const auto& f = *candidate;
            if (opening) {
                if (offset >= f.open_begin && offset < f.content_begin)
                    accepted[index] = true;
            } else {
                auto expected = f.content_begin;
                while (expected < f.content_end) {
                    const auto line = line_at(source, expected);
                    if (line.text.find_first_not_of(" \t") != line.text.npos)
                        break;
                    expected = line.next;
                }
                std::size_t skip = 0;
                while (skip < f.indent && expected + skip < f.content_end &&
                       source[expected + skip] == ' ')
                    ++skip;
                if (offset == expected + skip)
                    accepted[index] = true;
            }
            return true;
        }
    } validation{source, &result, std::vector<bool>(result.size())};

    MD_PARSER parser{};
    parser.flags = MD_FLAG_NOHTML;
    parser.enter_block = [](MD_BLOCKTYPE type, void* detail, void* data) {
        auto& v = *static_cast<Validation*>(data);
        if (type == MD_BLOCK_UL || type == MD_BLOCK_OL || type == MD_BLOCK_QUOTE)
            ++v.containers;
        if (type == MD_BLOCK_CODE) {
            const auto& d = *static_cast<MD_BLOCK_CODE_DETAIL*>(detail);
            v.code = v.containers == 0 && d.fence_char != 0;
            if (v.code && d.info.text && v.accept(d.info.text, true))
                v.code = false;
        }
        return 0;
    };
    parser.leave_block = [](MD_BLOCKTYPE type, void*, void* data) {
        auto& v = *static_cast<Validation*>(data);
        if (type == MD_BLOCK_UL || type == MD_BLOCK_OL || type == MD_BLOCK_QUOTE)
            --v.containers;
        if (type == MD_BLOCK_CODE)
            v.code = false;
        return 0;
    };
    parser.enter_span = [](MD_SPANTYPE, void*, void*) { return 0; };
    parser.leave_span = [](MD_SPANTYPE, void*, void*) { return 0; };
    parser.text = [](MD_TEXTTYPE, const MD_CHAR* ptr, MD_SIZE, void* data) {
        auto& v = *static_cast<Validation*>(data);
        if (v.code && v.accept(ptr))
            v.code = false;
        return 0;
    };
    if (source.size() > std::numeric_limits<MD_SIZE>::max() ||
        md_parse(source.data(), static_cast<MD_SIZE>(source.size()), &parser, &validation) != 0)
        return {};
    std::vector<CodeFence> valid;
    for (std::size_t i = 0; i < result.size(); ++i)
        if (validation.accepted[i])
            valid.push_back(std::move(result[i]));
    return valid;
}

std::optional<CodeFence> code_fence_at(std::string_view source, std::size_t byte) {
    for (auto& fence : code_fences(source))
        if (byte >= fence.open_begin &&
            (byte < fence.close_end || (!fence.closed && byte == fence.close_end)))
            return fence;
    return std::nullopt;
}

std::string fence_text(std::string_view source, const CodeFence& fence) {
    if (fence.content_end > source.size() || fence.content_begin > fence.content_end)
        return {};
    std::string out;
    for (auto at = fence.content_begin; at < fence.content_end;) {
        auto line = line_at(source, at);
        std::size_t skip = 0;
        while (skip < fence.indent && skip < line.text.size() && line.text[skip] == ' ')
            ++skip;
        out.append(source.substr(at + skip, std::min(line.next, fence.content_end) - at - skip));
        at = line.next;
    }
    return out;
}

std::size_t fence_source_offset(std::string_view source, const CodeFence& fence,
                                std::size_t offset) {
    if (fence.content_end > source.size() || fence.content_begin > fence.content_end)
        return source.size();
    for (auto at = fence.content_begin; at < fence.content_end;) {
        auto line = line_at(source, at);
        std::size_t skip = 0;
        while (skip < fence.indent && skip < line.text.size() && line.text[skip] == ' ')
            ++skip;
        const auto length = std::min(line.next, fence.content_end) - at - skip;
        if (offset < length)
            return at + skip + offset;
        offset -= length;
        at = line.next;
    }
    return fence.content_end;
}

std::string fence_replacement(const CodeFence& fence, std::string_view formatted) {
    std::string out;
    for (std::size_t at = 0; at < formatted.size();) {
        auto line = line_at(formatted, at);
        out.append(fence.indent, ' ');
        out.append(formatted.substr(at, line.next - at));
        at = line.next;
    }
    if (!out.empty() && out.back() != '\n')
        out.push_back('\n');
    return out;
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
    p.doc.fences = code_fences(source);
    return std::move(p.doc);
}
}  // namespace notaker
