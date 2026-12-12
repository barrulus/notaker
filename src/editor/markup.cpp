#include "markup.hpp"

#include <algorithm>
#include <notaker/markdown.hpp>
#include <regex>
#include <vector>

namespace notaker {
namespace {
std::size_t line_start(std::string_view text, std::size_t at) {
    const auto before = at ? text.rfind('\n', at - 1) : text.npos;
    return before == text.npos ? 0 : before + 1;
}

std::size_t line_end(std::string_view text, std::size_t at) {
    auto end = text.find('\n', at);
    if (end == text.npos)
        end = text.size();
    if (end > at && text[end - 1] == '\r')
        --end;
    return end;
}

unsigned inline_flag(Markup action) {
    return action == Markup::bold            ? strong
           : action == Markup::italic        ? emphasis
           : action == Markup::strikethrough ? strike
           : action == Markup::code          ? inline_code
                                             : 0;
}

std::string escape_label(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (c == '[' || c == ']' || c == '\\')
            out += '\\';
        out += c;
    }
    return out;
}

std::string destination(std::string_view text) {
    std::string out;
    for (unsigned char c : text) {
        if (c <= 32 || c == '(' || c == ')' || c == '\\' || c == '<' || c == '>' || c == '|') {
            constexpr char hex[] = "0123456789ABCDEF";
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        } else
            out += static_cast<char>(c);
    }
    return out;
}

bool marker_matches(Markup action, std::string_view marker) {
    return action == Markup::bold            ? marker == "**" || marker == "__"
           : action == Markup::italic        ? marker == "*" || marker == "_"
           : action == Markup::strikethrough ? marker == "~~"
           : action == Markup::code          ? marker.starts_with('`')
                                             : false;
}

std::string escaped_prose(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (std::string_view("\\`*_[]<>&#~").find(c) != std::string_view::npos)
            result += '\\';
        result += c;
    }
    return result;
}

std::optional<std::string> plain_selection(const MarkdownDocument& parsed, std::size_t begin,
                                           std::size_t end) {
    std::string plain;
    for (const auto& block : parsed.blocks)
        for (const auto& run : block.runs)
            if (run.source_begin && *run.source_begin < end && run.source_end > begin) {
                if (run.flags & image)
                    return {};
                const auto a = std::max(begin, *run.source_begin),
                           b = std::min(end, run.source_end);
                if (run.text.size() == run.source_end - *run.source_begin)
                    plain += run.text.substr(a - *run.source_begin, b - a);
                else if (a == *run.source_begin && b == run.source_end)
                    plain += run.text;
                else
                    return {};
            }
    return plain;
}

struct Prefix {
    std::string indent, quotes, list, heading;
    std::size_t length{};
    bool numbered{}, checked{};
};

Prefix prefix(std::string_view line) {
    Prefix p;
    while (p.length < line.size() && (line[p.length] == ' ' || line[p.length] == '\t'))
        p.indent += line[p.length++];
    while (p.length < line.size() && line[p.length] == '>') {
        p.quotes += line[p.length++];
        if (p.length < line.size() && line[p.length] == ' ')
            p.quotes += line[p.length++];
    }
    static const std::regex list(R"(^([-+*]|[0-9]{1,9}[.)])[ \t]+(\[[ xX]\][ \t]+)?)");
    static const std::regex heading(R"(^(#{1,6})[ \t]+)");
    std::smatch match;
    auto rest = std::string(line.substr(p.length));
    if (std::regex_search(rest, match, list)) {
        p.list = match.str();
        p.numbered = p.list[0] >= '0' && p.list[0] <= '9';
        p.checked = match[2].matched;
        p.length += match.length();
        rest = std::string(line.substr(p.length));
    }
    if (std::regex_search(rest, match, heading)) {
        p.heading = match.str(1);
        p.length += match.length();
    }
    return p;
}
}  // namespace

const char* markup_label(Markup a) {
    switch (a) {
        case Markup::paragraph:
            return "Paragraph";
        case Markup::heading1:
            return "Heading 1";
        case Markup::heading2:
            return "Heading 2";
        case Markup::heading3:
            return "Heading 3";
        case Markup::heading4:
            return "Heading 4";
        case Markup::heading5:
            return "Heading 5";
        case Markup::heading6:
            return "Heading 6";
        case Markup::bold:
            return "Bold";
        case Markup::italic:
            return "Italic";
        case Markup::strikethrough:
            return "Strikethrough";
        case Markup::code:
            return "Inline code";
        case Markup::link:
            return "Link…";
        case Markup::image:
            return "Image reference…";
        case Markup::bullets:
            return "Bulleted list";
        case Markup::numbers:
            return "Numbered list";
        case Markup::checklist:
            return "Checklist";
        case Markup::quote:
            return "Block quote";
        case Markup::code_block:
            return "Code block…";
        case Markup::rule:
            return "Horizontal divider";
        case Markup::indent:
            return "Increase indent";
        case Markup::outdent:
            return "Decrease indent";
        case Markup::clear:
            return "Clear inline formatting";
        case Markup::table:
            return "Table…";
        case Markup::attachment:
            return "Import image or file…";
        case Markup::undo:
            return "Undo";
        case Markup::redo:
            return "Redo";
    }
    return "Formatting";
}

bool MarkupState::active(Markup a) const {
    if (const auto flag = inline_flag(a))
        return inline_flags & flag;
    if (a >= Markup::heading1 && a <= Markup::heading6)
        return heading == static_cast<unsigned>(a) - static_cast<unsigned>(Markup::heading1) + 1;
    switch (a) {
        case Markup::paragraph:
            return !heading && !bullets && !numbers && !checklist && !quote && !code_block;
        case Markup::bullets:
            return bullets;
        case Markup::numbers:
            return numbers;
        case Markup::checklist:
            return checklist;
        case Markup::quote:
            return quote;
        case Markup::code_block:
            return code_block;
        default:
            return false;
    }
}

MarkupState markup_state(std::string_view source, std::size_t begin, std::size_t end) {
    MarkupState state;
    begin = std::min(begin, source.size());
    end = std::clamp(end, begin, source.size());
    const auto p = prefix(source.substr(line_start(source, begin),
                                        line_end(source, begin) - line_start(source, begin)));
    state.heading = p.heading.size();
    state.checklist = p.checked;
    state.bullets = !p.list.empty() && !p.numbered && !p.checked;
    state.numbers = p.numbered && !p.checked;
    state.quote = !p.quotes.empty();
    bool found = false;
    const auto parsed = parse_markdown(source);
    for (const auto& block : parsed.blocks) {
        if (block.kind == BlockKind::heading && block.source_begin &&
            begin >= *block.source_begin && begin <= block.source_end)
            state.heading = block.level;
        for (const auto& run : block.runs)
            if (run.source_begin &&
                (begin == end ? begin >= *run.source_begin && begin <= run.source_end
                              : begin < run.source_end && end > *run.source_begin)) {
                state.inline_flags = found ? state.inline_flags & run.flags : run.flags;
                found = true;
            }
    }
    for (const auto& fence : parsed.fences)
        if (begin >= fence.open_begin && begin < fence.close_end)
            state.code_block = true;
    return state;
}

static MarkupEdit make_markup_edit(std::string_view source, std::size_t begin, std::size_t end,
                                   Markup action, std::string_view argument) {
    begin = std::min(begin, source.size());
    end = std::clamp(end, begin, source.size());
    auto fail = [](std::string error) {
        MarkupEdit edit;
        edit.error = std::move(error);
        return edit;
    };
    auto edit = [](std::size_t a, std::size_t b, std::string text, std::size_t anchor,
                   std::size_t cursor) {
        return MarkupEdit{a, b - a, anchor, cursor, std::move(text), {}};
    };
    if (action >= Markup::table)
        return fail("This action is handled by the editor controls.");
    if (argument.find_first_of("\r\n\0", 0, 3) != argument.npos)
        return fail("Enter a single-line value.");
    const auto parsed = parse_markdown(source);
    const std::string newline = source.find("\r\n") == source.npos ? "\n" : "\r\n";
    const bool inline_action = inline_flag(action) || action == Markup::link ||
                               action == Markup::image || action == Markup::clear;
    for (const auto& fence : parsed.fences)
        if ((begin == end ? begin >= fence.open_begin && begin < fence.close_end
                          : begin < fence.close_end && end > fence.open_begin)) {
            if (action == Markup::code_block && !fence.nested && fence.language != "task") {
                if (argument.find_first_of("`~ \t") != argument.npos)
                    return fail("Use a single language name, such as python or cpp.");
                const auto line =
                    source.substr(fence.open_begin, fence.content_begin - fence.open_begin);
                const auto mark = line.find_first_not_of(' ');
                const auto after = line.find_first_not_of(line[mark], mark);
                auto opening = std::string(line.substr(0, after)) + std::string(argument) + newline;
                auto remap = [&](std::size_t at) {
                    return at < fence.content_begin
                               ? fence.open_begin + opening.size()
                               : at - (fence.content_begin - fence.open_begin) + opening.size();
                };
                return edit(fence.open_begin, fence.content_begin, opening, remap(begin),
                            remap(end));
            }
            return fail("Move outside the code block before applying Markdown formatting.");
        }
    for (const auto& block : parsed.blocks) {
        if (!block.source_begin)
            continue;
        const bool overlaps = begin == end
                                  ? begin >= *block.source_begin && begin <= block.source_end
                                  : begin < block.source_end && end > *block.source_begin;
        if (overlaps && block.kind == BlockKind::code)
            return fail("Move outside the code block before applying Markdown formatting.");
        if (overlaps && block.kind == BlockKind::table_row && inline_action) {
            for (auto at = begin; at < end; ++at) {
                if (source[at] == '\\' && at + 1 < end)
                    ++at;
                else if (source[at] == '|')
                    return fail("Select text within one table cell.");
            }
            if (action == Markup::image)
                return fail("Insert images outside tables.");
        }
    }
    if (inline_action) {
        if (source.substr(begin, end - begin).find_first_of("\r\n") != source.npos)
            return fail("Select text within one line for inline formatting.");
        const auto flag = inline_flag(action);
        // Selections in Live mode refer to content; Source mode can include delimiters.
        for (const auto& span : parsed.inline_sources) {
            const bool content = span.content_begin == begin && span.content_end == end;
            const bool entire = span.begin == begin && span.end == end;
            const bool caret =
                begin == end && begin >= span.content_begin && begin <= span.content_end;
            const bool contained =
                begin < end && begin >= span.content_begin && end <= span.content_end;
            if (!content && !entire && !caret && !contained)
                continue;
            const auto marker = source.substr(span.begin, span.content_begin - span.begin);
            if (marker_matches(action, marker)) {
                if (contained && !content && action != Markup::code) {
                    const auto before =
                        source.substr(span.content_begin, begin - span.content_begin);
                    const auto after = source.substr(end, span.content_end - end);
                    const std::string delimiter = action == Markup::bold     ? "**"
                                                  : action == Markup::italic ? "*"
                                                                             : "~~";
                    const auto left =
                        before.empty() ? "" : delimiter + std::string(before) + delimiter;
                    const auto middle = std::string(source.substr(begin, end - begin));
                    const auto right =
                        after.empty() ? "" : delimiter + std::string(after) + delimiter;
                    return edit(span.begin, span.end, left + middle + right,
                                span.begin + left.size(), span.begin + left.size() + middle.size());
                }
                auto body = std::string(
                    source.substr(span.content_begin, span.content_end - span.content_begin));
                if (action == Markup::code)
                    body = escaped_prose(body);
                return edit(span.begin, span.end, body, span.begin, span.begin + body.size());
            }
            if (action == Markup::link && marker == "[") {
                begin = span.content_begin;
                end = span.content_end;
                const auto label = std::string(source.substr(begin, end - begin));
                const auto next =
                    argument.empty() ? label : "[" + label + "](" + destination(argument) + ")";
                const auto first = span.begin + (argument.empty() ? 0 : 1);
                return edit(span.begin, span.end, next, first, first + label.size());
            }
        }
        if (action == Markup::clear) {
            if (begin == end)
                return fail("Select text to clear its formatting.");
            // Expand fully selected wrappers so their hidden delimiters are removed too.
            bool expanded;
            do {
                expanded = false;
                for (const auto& span : parsed.inline_sources)
                    if (span.content_begin >= begin && span.content_end <= end &&
                        (span.begin < begin || span.end > end)) {
                        begin = std::min(begin, span.begin);
                        end = std::max(end, span.end);
                        expanded = true;
                    }
            } while (expanded);
            std::string plain;
            for (const auto& block : parsed.blocks)
                for (const auto& run : block.runs)
                    if (run.source_begin && *run.source_begin < end && run.source_end > begin) {
                        if (run.flags & image)
                            return fail("Select text without images to clear formatting.");
                        const auto a = std::max(begin, *run.source_begin),
                                   b = std::min(end, run.source_end);
                        if (run.text.size() == run.source_end - *run.source_begin)
                            plain += run.text.substr(a - *run.source_begin, b - a);
                        else if (a == *run.source_begin && b == run.source_end)
                            plain += run.text;
                        else
                            return fail(
                                "Select the complete escaped character to clear formatting.");
                    }
            if (plain.empty())
                return fail("Select complete formatted text to clear it.");
            std::string escaped;
            for (char c : plain) {
                if (std::string_view("\\`*_[]<>&#~").find(c) != std::string_view::npos)
                    escaped += '\\';
                escaped += c;
            }
            return edit(begin, end, escaped, begin, begin + escaped.size());
        }
        if (flag && (markup_state(source, begin, end).inline_flags & inline_code))
            return fail("Remove inline code before applying another text style.");
        auto body = std::string(source.substr(begin, end - begin));
        const bool empty = body.empty();
        if (empty)
            body = action == Markup::image  ? "Image"
                   : action == Markup::link ? "Link text"
                                            : "text";
        std::string open, close;
        if (action == Markup::link || action == Markup::image) {
            if (argument.find_first_of("\r\n") != argument.npos)
                return fail("Enter a single-line destination.");
            if (argument.empty())
                return fail("Enter a destination for the new link or image.");
            open = action == Markup::image ? "![" : "[";
            close = "](" + destination(argument) + ")";
            if (action == Markup::image)
                body = escape_label(body);
        } else if (action == Markup::code) {
            if (!empty) {
                const auto plain = plain_selection(parsed, begin, end);
                if (!plain || plain->empty())
                    return fail("Select complete text for inline code.");
                body = *plain;
            }
            std::size_t longest = 0, run = 0;
            for (char c : body) {
                run = c == '`' ? run + 1 : 0;
                longest = std::max(longest, run);
            }
            open = close = std::string(longest + 1, '`');
            if (body.front() == '`' || body.back() == '`' ||
                (body.front() == ' ' && body.back() == ' ' &&
                 body.find_first_not_of(' ') != body.npos)) {
                open += ' ';
                close.insert(0, " ");
            }
        } else {
            open = close = action == Markup::bold ? "**" : action == Markup::italic ? "*" : "~~";
            // Delimiters next to whitespace do not form valid Markdown emphasis.
            if (!empty) {
                while (begin < end && (source[begin] == ' ' || source[begin] == '\t'))
                    ++begin;
                while (end > begin && (source[end - 1] == ' ' || source[end - 1] == '\t'))
                    --end;
                if (begin == end)
                    return fail("Select some text, rather than only spaces.");
                for (const auto& span : parsed.inline_sources) {
                    if (!marker_matches(action,
                                        source.substr(span.begin, span.content_begin - span.begin)))
                        continue;
                    if (begin == span.content_begin && end > span.content_end)
                        begin = span.begin;
                    if (end == span.content_end && begin < span.content_begin)
                        end = span.end;
                    if ((begin > span.content_begin && begin < span.content_end &&
                         end > span.content_end) ||
                        (end > span.content_begin && end < span.content_end &&
                         begin < span.content_begin))
                        return fail("Include the complete styled span when combining text styles.");
                }
                body = std::string(source.substr(begin, end - begin));
                std::vector<std::pair<std::size_t, std::size_t>> delimiters;
                for (const auto& span : parsed.inline_sources)
                    if (span.begin >= begin && span.end <= end &&
                        marker_matches(
                            action, source.substr(span.begin, span.content_begin - span.begin))) {
                        delimiters.emplace_back(span.begin - begin,
                                                span.content_begin - span.begin);
                        delimiters.emplace_back(span.content_end - begin,
                                                span.end - span.content_end);
                    }
                std::sort(delimiters.rbegin(), delimiters.rend());
                for (const auto& [at, size] : delimiters)
                    body.erase(at, size);
            }
        }
        return edit(begin, end, open + body + close, begin + open.size(),
                    begin + open.size() + body.size());
    }
    auto first = line_start(source, begin);
    auto last = line_end(source, end > begin ? end - 1 : end);
    // Block operations must not rewrite table rows or nested task metadata.
    for (const auto& block : parsed.blocks)
        if (block.kind == BlockKind::table_row && block.source_begin && first <= block.source_end &&
            last >= *block.source_begin)
            return fail("Use the table controls to change table structure.");
    if (action == Markup::rule) {
        const auto at = last;
        const auto before = at ? newline + newline : std::string{};
        const auto text = before + "---" + newline + newline;
        return edit(at, at, text, at + text.size(), at + text.size());
    }
    if (action == Markup::code_block) {
        if (argument.find_first_of("\r\n`~ \t") != argument.npos)
            return fail("Use a single language name, such as python or cpp.");
        auto body = std::string(source.substr(first, last - first));
        if (body.empty())
            body = "code";
        const auto fenced = fenced_code(body, argument);
        std::string text;
        for (char c : fenced) {
            if (c == '\n')
                text += newline;
            else if (c != '\r')
                text += c;
        }
        const auto opening = text.find('\n') + 1;
        const auto prefix = first ? newline : std::string{};
        text = prefix + text;
        // The helper chooses a delimiter longer than any fence in the selection.
        return edit(first, last, text, first + prefix.size() + opening,
                    first + prefix.size() + opening + body.size());
    }
    // Convert a setext heading together with its underline.
    bool setext = false;
    for (const auto& block : parsed.blocks)
        if (block.kind == BlockKind::heading && block.source_begin &&
            line_start(source, *block.source_begin) == first && last == line_end(source, first)) {
            const auto next = source.find('\n', last);
            if (next != source.npos) {
                const auto stop = line_end(source, next + 1);
                const auto underline = source.substr(next + 1, stop - next - 1);
                if (!underline.empty() && (underline.find_first_not_of("= \t") == underline.npos ||
                                           underline.find_first_not_of("- \t") == underline.npos)) {
                    last = stop;
                    setext = true;
                }
            }
        }
    std::vector<std::pair<std::string, std::string>> lines;
    for (auto at = first;;) {
        const auto stop = line_end(source, at);
        const auto next = source.find('\n', at);
        lines.emplace_back(source.substr(at, std::min(stop, last) - at),
                           !setext && next != source.npos && next < last ? newline : "");
        if (setext || next == source.npos || next >= last)
            break;
        at = next + 1;
    }
    bool remove = action == Markup::quote || action == Markup::bullets ||
                  action == Markup::numbers || action == Markup::checklist;
    for (const auto& [line, eol] : lines) {
        const auto p = prefix(line);
        remove &= action == Markup::quote       ? !p.quotes.empty()
                  : action == Markup::numbers   ? p.numbered && !p.checked
                  : action == Markup::checklist ? p.checked
                                                : !p.list.empty() && !p.numbered && !p.checked;
    }
    std::string text;
    std::size_t cursor = first, anchor = first, number = 1;
    auto remap = [&](std::size_t point, std::size_t old_start, const Prefix& p,
                     const std::string& head, std::size_t new_start, std::size_t line_size) {
        return new_start + head.size() +
               std::clamp(point - std::min(point, old_start + p.length), std::size_t{0},
                          line_size - p.length);
    };
    auto old_at = first;
    for (const auto& [line, eol] : lines) {
        const auto p = prefix(line);
        std::string head = p.indent + p.quotes;
        auto content = line.substr(p.length);
        if (action == Markup::indent || action == Markup::outdent) {
            head = p.indent;
            if (action == Markup::indent)
                head = "  " + head;
            else if (head.starts_with('\t'))
                head.erase(0, 1);
            else
                head.erase(0, std::min<std::size_t>(2, head.size()));
            head += p.quotes + p.list + (p.heading.empty() ? "" : p.heading + " ");
        } else if (action == Markup::paragraph)
            head = p.indent;
        else if (action >= Markup::heading1 && action <= Markup::heading6)
            head += std::string(
                        static_cast<unsigned>(action) - static_cast<unsigned>(Markup::heading1) + 1,
                        '#') +
                    " ";
        else if (action == Markup::quote) {
            head = p.indent +
                   (remove ? p.quotes.substr(p.quotes.starts_with("> ") ? 2 : 1) : "> " + p.quotes);
            head += p.list + (p.heading.empty() ? "" : p.heading + " ");
        } else if (!remove) {
            head += action == Markup::numbers     ? std::to_string(number++) + ". "
                    : action == Markup::checklist ? "- [ ] "
                                                  : "- ";
        }
        const auto new_at = first + text.size();
        if (begin >= old_at && begin <= old_at + line.size())
            anchor = remap(begin, old_at, p, head, new_at, line.size());
        if (end >= old_at && end <= old_at + line.size())
            cursor = remap(end, old_at, p, head, new_at, line.size());
        text += head + content + eol;
        old_at += line.size() + eol.size();
    }
    if (end > last)
        cursor = first + text.size();
    if (begin == end)
        anchor = cursor;
    return edit(first, last, text, anchor, cursor);
}

MarkupEdit markup_edit(std::string_view source, std::size_t begin, std::size_t end, Markup action,
                       std::string_view argument) {
    auto change = make_markup_edit(source, begin, end, action, argument);
    if (!change.error.empty())
        return change;
    // Inline syntax must not change a table's row/column boundaries. This also
    // protects source selections that accidentally include a cell separator.
    auto shape = [](const MarkdownDocument& parsed) {
        std::vector<std::size_t> rows;
        for (const auto& block : parsed.blocks)
            if (block.kind == BlockKind::table_row)
                rows.push_back(
                    1 + std::count_if(block.runs.begin(), block.runs.end(), [](const auto& run) {
                        return !run.source_begin && run.text == "  |  ";
                    }));
        return rows;
    };
    const auto before = shape(parse_markdown(source));
    if (!before.empty()) {
        auto next = std::string(source);
        next.replace(change.begin, change.count, change.text);
        if (shape(parse_markdown(next)) != before)
            change.error =
                "Select text within one table cell; use table controls for structural changes.";
    }
    return change;
}
}  // namespace notaker
