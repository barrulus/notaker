#include "formatted_editor.hpp"

#include <algorithm>
#include <numeric>
#include <regex>
#include <tuple>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "app/task_card.hpp"
#include "prose_paste.hpp"

namespace notaker {
namespace {
std::string escaped(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (std::string_view("\\`*_[]<>&#~").find(c) != std::string_view::npos)
            result += '\\';
        result += c;
    }
    return result;
}

std::string normalized_newlines(std::string_view text, std::string_view newline) {
    std::string result;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' || text[i] == '\n') {
            if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
            result += newline;
        } else
            result += text[i];
    }
    return result;
}

bool fence_input(std::string_view prefix, std::string_view value) {
    const auto first = prefix.find_first_not_of(" ");
    if (first == prefix.npos)
        return prefix.size() <= 3 && !value.empty() && (value[0] == '`' || value[0] == '~');
    return first <= 3 && (prefix[first] == '`' || prefix[first] == '~') &&
           prefix.find_first_not_of(prefix[first], first) == prefix.npos;
}

struct TableRowSource {
    std::size_t begin{}, end{}, table{};
    bool header{};
    std::vector<std::pair<std::size_t, std::size_t>> cells;
};

// MD4C identifies table rows, but its text callbacks omit empty cells. Recover
// cell boundaries only on those verified rows; escaped pipes are cell content,
// including inside code spans. Container tables retain the Source-mode fallback.
std::vector<std::pair<std::size_t, std::size_t>> table_cells(std::string_view source,
                                                           std::size_t begin,
                                                           std::size_t end) {
    const auto first = source.find_first_not_of(" \t\r", begin);
    if (first == source.npos || first >= end || first - begin > 3 || source[first] == '>')
        return {};
    static const std::regex list_prefix(R"(^ {0,3}([-+*]|[0-9]{1,9}[.)])[ \t]+)");
    if (std::regex_search(std::string(source.substr(begin, end - begin)), list_prefix))
        return {};
    std::vector<std::size_t> pipes;
    for (auto at = begin; at < end; ++at) {
        if (source[at] == '\\' && at + 1 < end)
            ++at;
        else if (source[at] == '|')
            pipes.push_back(at);
    }
    if (pipes.empty())
        return {};
    auto content_begin = begin, content_end = end;
    if (pipes.front() == first) {
        content_begin = pipes.front() + 1;
        pipes.erase(pipes.begin());
    }
    if (!pipes.empty() && source.substr(pipes.back() + 1, end - pipes.back() - 1)
                                 .find_first_not_of(" \t\r") == source.npos) {
        content_end = pipes.back();
        pipes.pop_back();
    }
    std::vector<std::pair<std::size_t, std::size_t>> cells;
    auto append = [&](std::size_t a, std::size_t b) {
        while (a < b && (source[a] == ' ' || source[a] == '\t'))
            ++a;
        while (b > a && (source[b - 1] == ' ' || source[b - 1] == '\t' || source[b - 1] == '\r'))
            --b;
        cells.emplace_back(a, b);
    };
    for (const auto pipe : pipes) {
        append(content_begin, pipe);
        content_begin = pipe + 1;
    }
    append(content_begin, content_end);
    return cells;
}

bool delimiter_row(std::string_view source, std::size_t begin, std::size_t end) {
    const auto cells = table_cells(source, begin, end);
    return !cells.empty() && std::all_of(cells.begin(), cells.end(), [&](auto cell) {
        auto text = source.substr(cell.first, cell.second - cell.first);
        if (text.starts_with(':'))
            text.remove_prefix(1);
        if (text.ends_with(':'))
            text.remove_suffix(1);
        return !text.empty() && text.find_first_not_of('-') == text.npos;
    });
}

std::vector<std::optional<TableRowSource>> table_sources(const MarkdownDocument& parsed,
                                                        std::string_view source) {
    std::vector<std::optional<TableRowSource>> rows(parsed.blocks.size());
    std::size_t previous_end = 0, table = 0, columns = 0;
    bool in_table = false, previous_header = false;
    auto line_end = [&](std::size_t begin) {
        const auto end = source.find('\n', begin);
        return end == source.npos ? source.size() : end;
    };
    for (std::size_t i = 0; i < parsed.blocks.size(); ++i) {
        const auto& block = parsed.blocks[i];
        if (block.kind != BlockKind::table_row) {
            previous_end = block.source_end;
            in_table = false;
            continue;
        }
        std::size_t begin;
        if (block.source_begin) {
            const auto before = *block.source_begin ? source.rfind('\n', *block.source_begin - 1)
                                                    : source.npos;
            begin = before == source.npos ? 0 : before + 1;
        } else {
            begin = previous_end;
            while (begin < source.size() && (source[begin] == '\n' || source[begin] == '\r'))
                ++begin;
            if (in_table && previous_header && delimiter_row(source, begin, line_end(begin)))
                begin = std::min(source.size(), line_end(begin) + 1);
        }
        const auto end = line_end(begin);
        const auto next = std::min(source.size(), end + 1);
        auto expected_begin = std::min(source.size(), previous_end + 1);
        if (previous_header)
            expected_begin = std::min(source.size(), line_end(expected_begin) + 1);
        const bool continuation = in_table && begin == expected_begin;
        const bool header = !continuation && delimiter_row(source, next, line_end(next));
        auto cells = table_cells(source, begin, end);
        if (!continuation) {
            ++table;
            columns = cells.size();
        }
        const bool mapped = (header || continuation) && !cells.empty() && cells.size() == columns &&
                            (!block.source_begin || (*block.source_begin >= begin &&
                                                     block.source_end <= end)) &&
                            std::none_of(block.runs.begin(), block.runs.end(),
                                         [](const auto& run) {
                                             return (run.flags & image) ||
                                                    ((run.flags & inline_code) &&
                                                     run.text.find('|') != std::string::npos);
                                         });
        if (mapped)
            rows[i] = TableRowSource{begin, end, table - 1, header, std::move(cells)};
        previous_end = end;
        in_table = true;
        previous_header = header;
    }
    // Keep an irregular table as one Source-mode object rather than allowing a
    // navigation action to accidentally skip its unsupported rows.
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (parsed.blocks[i].kind == BlockKind::table_row && !rows[i]) {
            for (auto j = i; j > 0 && parsed.blocks[j - 1].kind == BlockKind::table_row; --j)
                rows[j - 1].reset();
            for (auto j = i + 1; j < rows.size() && parsed.blocks[j].kind == BlockKind::table_row; ++j)
                rows[j].reset();
        }
    return rows;
}
}  // namespace

FormattedEditor::FormattedEditor(std::shared_ptr<Document> source)
    : editor(std::make_shared<Document>()), source_(std::move(source)) {
    editor.formatted = true;
    editor.can_edit = [this] { return !can_edit || can_edit(); };
    editor.replace_text = [this](auto at, auto count, const auto& value, bool group) {
        return replace(at, count, value, group);
    };
    editor.undo_text = [this](bool redo) -> std::optional<std::size_t> {
        refresh();
        if (!(redo ? source_->redo() : source_->undo()))
            return {};
        const auto caret = source_->edit_caret();
        build();
        if (changed)
            changed();
        return visible_offset(caret);
    };
    refresh();
}

std::size_t FormattedEditor::whitespace_offset(const Mapping& map, std::size_t at) const {
    auto source = map.source_begin;
    for (auto visible = map.begin; visible < at && source < map.source_end; ++visible) {
        if (original_[source] == '\r' && source + 1 < map.source_end &&
            original_[source + 1] == '\n')
            ++source;
        ++source;
    }
    return source;
}

std::size_t FormattedEditor::source_offset(std::size_t at, bool right) const {
    std::optional<std::size_t> edge;
    for (const auto& map : mappings_)
        if (at >= map.begin && at <= map.end) {
            if (right && at == map.end) {
                edge = map.source_end;
                continue;
            }
            if (map.whitespace)
                return whitespace_offset(map, at);
            if (map.end - map.begin == map.source_end - map.source_begin)
                return map.source_begin + at - map.begin;
            return at == map.end ? map.source_end : map.source_begin;
        }
    return edge.value_or(original_.size());
}

std::size_t FormattedEditor::visible_offset(std::size_t at) const {
    std::size_t closest = 0;
    for (const auto& map : mappings_) {
        if (at < map.source_begin)
            return map.begin;
        if (at <= map.source_end) {
            if (map.whitespace) {
                auto visible = map.begin;
                for (auto source = map.source_begin; source < at; ++source, ++visible)
                    if (original_[source] == '\r' && source + 1 < map.source_end &&
                        original_[source + 1] == '\n')
                        ++source;
                return visible;
            }
            if (!map.editable) {
                if (at == map.source_end)
                    for (const auto& cell : cells_)
                        if (cell.begin == map.end)
                            return cell.begin;
                for (const auto& cell : cells_) {
                    if (cell.begin == map.end)
                        return cell.begin;
                    if (cell.end == map.begin)
                        return cell.end;
                }
            }
            if (map.end - map.begin == map.source_end - map.source_begin)
                return map.begin + at - map.source_begin;
            return at == map.source_end ? map.end : map.begin;
        }
        closest = map.end;
    }
    return closest;
}

void FormattedEditor::refresh() {
    if (version_ == source_->version())
        return;
    const auto current = source_->text();
    std::size_t first = 0, old_end = original_.size(), new_end = current.size();
    while (first < old_end && first < new_end && original_[first] == current[first])
        ++first;
    while (old_end > first && new_end > first && original_[old_end - 1] == current[new_end - 1]) {
        --old_end;
        --new_end;
    }
    auto remap = [&](std::size_t offset) {
        if (offset <= first)
            return offset;
        return offset < old_end ? new_end : offset - old_end + new_end;
    };
    const auto cursor = remap(source_offset(editor.cursor)),
               anchor = remap(source_offset(editor.anchor));
    const bool composing = editor.composing();
    build();
    editor.cursor = visible_offset(std::min(cursor, original_.size()));
    editor.anchor = visible_offset(std::min(anchor, original_.size()));
    if (composing) {
        editor.key({.input_edit = ui::TextInputEdit{}});
        error = "The note changed. Text composition was cancelled; please type it again.";
    }
}

void FormattedEditor::build() {
    original_ = source_->text();
    version_ = source_->version();
    parsed_ = parse_markdown(original_);
    const auto tasks = parse_tasks(original_);
    const auto table_rows = table_sources(parsed_, original_);
    visible_.clear();
    mappings_.clear();
    controls_.clear();
    images_.clear();
    image_hits_.clear();
    cells_.clear();
    tables_.clear();
    table_rows_.clear();
    cell_hits_.clear();
    table_hits_.clear();
    dragging_cell_.reset();
    measured_version_ = ~std::uint64_t{0};
    editor.spacers.clear();
    editor.unwrapped_lines.clear();
    hits_.clear();
    focused_control_.reset();
    insertion_caret_.reset();
    editor.formats.clear();
    auto append = [&](std::string_view text, std::size_t begin, std::size_t end, unsigned flags = 0,
                      bool editable = true, bool verbatim = false) {
        const auto at = visible_.size();
        visible_ += text;
        mappings_.push_back({at, visible_.size(), begin, end, editable, verbatim});
        if (flags)
            editor.formats.push_back({at, visible_.size(), flags});
    };
    std::size_t previous_end = 0;
    BlockKind previous_kind = BlockKind::paragraph;
    std::size_t block_index = 0;
    for (const auto& block : parsed_.blocks) {
        const auto& table_row = table_rows[block_index++];
        auto raw_begin = block.source_begin.value_or(previous_end);
        auto raw_end = block.source_end;
        if (block.kind == BlockKind::code) {
            for (const auto& fence : parsed_.fences)
                if ((block.source_begin && *block.source_begin == fence.open_begin) ||
                    (!block.source_begin && fence.open_begin >= previous_end)) {
                    raw_begin = fence.open_begin;
                    raw_end = fence.close_end;
                    // Keep the final line break in the ordinary editable gap.
                    const bool task =
                        std::any_of(tasks.blocks.begin(), tasks.blocks.end(),
                                    [&](const auto& item) { return item.begin == raw_begin; });
                    if (!task && raw_end > raw_begin && original_[raw_end - 1] == '\n') {
                        --raw_end;
                        if (raw_end > raw_begin && original_[raw_end - 1] == '\r')
                            --raw_end;
                    }
                    break;
                }
        }
        if (block.kind == BlockKind::rule) {
            static const std::regex rule(
                R"(^ {0,3}(?:\*(?:[ \t]*\*){2,}|-(?:[ \t]*-){2,}|_(?:[ \t]*_){2,})[ \t]*\r?$)");
            auto at = previous_end;
            while (at < original_.size()) {
                const auto end = original_.find('\n', at);
                const auto stop = end == std::string::npos ? original_.size() : end;
                if (std::regex_match(original_.substr(at, stop - at), rule)) {
                    raw_begin = at;
                    raw_end = stop - (stop > at && original_[stop - 1] == '\r' ? 1 : 0);
                    break;
                }
                if (end == std::string::npos)
                    break;
                at = end + 1;
            }
        }
        if (table_row) {
            raw_begin = table_row->begin;
            raw_end = table_row->end;
        }
        if (!block.source_begin && block.task_marker)
            raw_begin = raw_end = std::min(*block.task_marker + 3, original_.size());
        else if (!block.source_begin && block.kind == BlockKind::list_item) {
            auto start = previous_end ? original_.find('\n', previous_end) : 0;
            if (previous_end && start != std::string::npos)
                ++start;
            static const std::regex prefix(R"(^[ \t]*([-+*]|[0-9]{1,9}[.)])[ \t]+)");
            if (start != std::string::npos) {
                std::smatch match;
                const auto rest = original_.substr(start);
                if (std::regex_search(rest, match, prefix))
                    raw_begin = raw_end = start + match.length();
            }
        }
        if (!block.source_begin && block.kind == BlockKind::heading) {
            const auto marker = original_.find('#', previous_end);
            if (marker != std::string::npos) {
                raw_begin = original_.find_first_not_of("# \t", marker);
                if (raw_begin == std::string::npos)
                    raw_begin = original_.size();
                raw_end = raw_begin;
            }
        }
        raw_begin = std::min(raw_begin, original_.size());
        raw_end = std::clamp(raw_end, raw_begin, original_.size());
        for (const auto& span : parsed_.inline_sources)
            if (span.content_begin >= raw_begin && span.content_end <= raw_end) {
                raw_begin = std::min(raw_begin, span.begin);
                raw_end = std::max(raw_end, span.end);
            }
        const auto line_start = original_.rfind('\n', raw_begin ? raw_begin - 1 : 0);
        auto line_begin = line_start == std::string::npos ? 0 : line_start + 1;
        if (block.kind == BlockKind::code)
            line_begin = raw_begin;
        const auto gap_end = std::max(previous_end, line_begin);
        const auto gap = std::string_view(original_).substr(previous_end, gap_end - previous_end);
        if (table_row && !table_rows_.empty() && table_rows_.back().table == table_row->table) {
            // Table chrome reserves two text lines per row. Keep that padding
            // in the projection for every row, not just the hidden delimiter
            // between header and body. It is decoration, not editable source.
            append("\n\n", previous_end, gap_end, 0, false);
            mappings_.back().separator = true;
        } else if (gap.find_first_not_of(" \t\r\n") == std::string_view::npos) {
            // Blank source lines remain editable space. Collapsing them as in
            // a read-only Markdown view makes text jump up as soon as it is typed.
            std::string spacing;
            for (std::size_t i = 0; i < gap.size(); ++i) {
                if (gap[i] == '\r' && i + 1 < gap.size() && gap[i + 1] == '\n')
                    ++i;
                spacing += gap[i];
            }
            const bool between_blocks = !visible_.empty();
            append(spacing, previous_end, gap_end);
            mappings_.back().whitespace = true;
            mappings_.back().separator = between_blocks;
            mappings_.back().previous_heading = previous_kind == BlockKind::heading;
            mappings_.back().next_heading = block.kind == BlockKind::heading;
        } else if (!visible_.empty()) {
            const auto separator =
                (previous_kind == BlockKind::list_item && block.kind == BlockKind::list_item)
                    ? "\n"
                    : "\n\n";
            append(
                separator, previous_end,
                std::max(previous_end, block.kind == BlockKind::heading ? raw_begin : line_begin));
            mappings_.back().separator = true;
        }
        const auto at = visible_.size();
        const auto task =
            std::find_if(tasks.blocks.begin(), tasks.blocks.end(), [&](const TaskBlock& item) {
                return block.kind == BlockKind::code && item.begin == raw_begin;
            });
        if (task != tasks.blocks.end()) {
            std::string label = "Task: " + task->task.title;
            if (task->task.target)
                label += " · " + *task->task.target;
            const std::string marker = task->task.done ? "☑ " : "☐ ";
            append(marker + label, task->begin, task->end, strong, false);
            controls_.push_back({at,
                                 at + marker.size(),
                                 task->task.id,
                                 "Completed: " + task->task.title,
                                 {},
                                 task->task.done,
                                 false,
                                 true});
            controls_.push_back({at + marker.size(), visible_.size(), task->task.id, label});
        } else if (block.kind == BlockKind::rule) {
            append(std::string_view(original_).substr(raw_begin, raw_end - raw_begin), raw_begin,
                   raw_end, 0, true, true);
        } else if (block.kind == BlockKind::code) {
            // Fence markers stay editable in Live mode, including an unfinished
            // opener and empty code lines. One CRLF maps to one displayed break.
            append(normalized_newlines(
                       std::string_view(original_).substr(raw_begin, raw_end - raw_begin), "\n"),
                   raw_begin, raw_end, inline_code, true, true);
            mappings_.back().whitespace = true;
        } else if (table_row) {
            if (tables_.size() <= table_row->table)
                tables_.resize(table_row->table + 1);
            auto& table = tables_[table_row->table];
            if (table_row->header)
                table.begin = at;
            table.source_end = table_row->end;
            table.columns = table_row->cells.size();
            const auto first_cell = cells_.size();
            append(" ", raw_begin, table_row->cells.front().first, 0, false);
            for (std::size_t column = 0; column < table_row->cells.size(); ++column) {
                const auto [first, last] = table_row->cells[column];
                const auto begin = visible_.size();
                for (const auto& run : block.runs)
                    if (run.source_begin && *run.source_begin >= first && run.source_end <= last)
                        append(run.text, *run.source_begin, run.source_end,
                               run.flags | (table_row->header ? strong : 0), true,
                               run.flags & inline_code);
                if (visible_.size() == begin)
                    append(" ", first, last, table_row->header ? strong : 0);
                cells_.push_back({begin, visible_.size(), first, last, table_row->table, column});
                const auto next = column + 1 < table_row->cells.size()
                                      ? table_row->cells[column + 1].first
                                      : raw_end;
                append(" ", last, next, 0, false);
            }
            table.end = visible_.size();
            table_rows_.push_back({at, table.end, table_row->table, first_cell, cells_.size(),
                                   table_row->header});
        } else if (block.kind == BlockKind::table_row ||
                   std::any_of(block.runs.begin(), block.runs.end(), [](const MarkdownRun& run) {
                       return (run.flags & image) && !run.source_begin;
                   })) {
            append(block.kind == BlockKind::table_row ? "[Table — edit in Source]"
                                                      : "[Image — edit in Source]",
                   raw_begin, raw_end, link, false);
            controls_.push_back({at, visible_.size(), {}, "Edit in Source", {}, false, true});
        } else {
            if (block.kind == BlockKind::quote && raw_begin > line_begin)
                append("│ ", line_begin, raw_begin, 0, false);
            if (block.kind == BlockKind::list_item) {
                std::string marker((block.level > 0 ? block.level - 1 : 0) * 2, ' ');
                if (block.task_checked)
                    marker += *block.task_checked ? "☑ " : "☐ ";
                else if (!block.runs.empty() && !block.runs.front().source_begin)
                    marker += block.runs.front().text;
                else
                    marker += "• ";
                const auto prefix_end = raw_begin;
                append(marker, line_begin, prefix_end, 0, false);
                if (block.task_marker)
                    controls_.push_back({at,
                                         visible_.size(),
                                         {},
                                         "Toggle checklist item",
                                         block.task_marker,
                                         *block.task_checked});
            }
            for (const auto& run : block.runs) {
                if (!run.source_begin)
                    continue;
                if (run.flags & image) {
                    const auto first = visible_.size();
                    const auto prefix = first > at ? "\n" : "";
                    std::string placeholder = std::string(prefix) + "Open image   Remove   Source";
                    const auto buttons = first + std::string_view(prefix).size();
                    const auto picture_begin = first + placeholder.size() + 1;
                    // Reserve a stable image area, so asynchronous decoding never
                    // moves the caret or changes the source-to-text mapping.
                    for (int row = 0; row < 8; ++row)
                        placeholder += "\n ";
                    const auto picture_end = first + placeholder.size();
                    placeholder += '\n';
                    append(placeholder, *run.source_begin, run.source_end, 0, false);
                    const auto image_index = images_.size();
                    images_.push_back({picture_begin, picture_end, run});
                    for (const auto [begin, end, action] :
                         {std::tuple<std::size_t, std::size_t, unsigned>{0, 10, 0},
                          {13, 19, 1},
                          {22, 28, 2}}) {
                        Control control{buttons + begin,
                                        buttons + end,
                                        {},
                                        action == 0   ? "Open image: " + run.text
                                        : action == 1 ? "Remove image from note"
                                                      : "Edit image in Source"};
                        control.image = image_index;
                        control.image_action = action;
                        controls_.push_back(std::move(control));
                    }
                    continue;
                }
                unsigned flags = run.flags;
                if (block.kind == BlockKind::heading)
                    flags |= strong | link;
                if (block.kind == BlockKind::code)
                    flags |= inline_code;
                const auto raw = std::string_view(original_).substr(
                    *run.source_begin, run.source_end - *run.source_begin);
                // Read mode folds soft breaks into spaces; an editor must keep
                // each source line reachable, even after deleting a blank line.
                const bool line_break = (run.text == " " || run.text == "\n") &&
                                        raw.find('\n') != std::string_view::npos;
                append(line_break ? "\n" : run.text, *run.source_begin, run.source_end, flags, true,
                       run.flags & inline_code);
            }
            if (visible_.size() == at || (block.kind == BlockKind::list_item && block.runs.empty()))
                append("", raw_begin, raw_begin);
        }
        previous_end = std::max(previous_end, raw_end);
        previous_kind = block.kind;
    }
    if (previous_end < original_.size() &&
        original_.find_first_not_of(" \t\r\n", previous_end) == std::string::npos) {
        for (auto at = previous_end; at < original_.size(); ++at) {
            if (original_[at] == '\r' && at + 1 < original_.size() && original_[at + 1] == '\n') {
                append("\n", at, at + 2);
                ++at;
            } else
                append(std::string_view(original_).substr(at, 1), at, at + 1);
        }
    }
    if (mappings_.empty())
        append("", 0, original_.size());
    // Reserve the final row's bottom padding even when the file ends at the
    // table. This lets the editor scroll the whole cell into view.
    if (!table_rows_.empty() && table_rows_.back().end == visible_.size())
        append("\n", original_.size(), original_.size(), 0, false);
    editor.document->reset(visible_);
    editor.invalidate_layout();
}

void FormattedEditor::publish(const std::string& next, bool group) {
    error.clear();
    std::size_t begin = 0;
    while (begin < original_.size() && begin < next.size() && original_[begin] == next[begin])
        ++begin;
    while (begin && begin < original_.size() &&
           (static_cast<unsigned char>(original_[begin]) & 0xc0) == 0x80)
        --begin;
    auto old_end = original_.size(), new_end = next.size();
    while (old_end > begin && new_end > begin && original_[old_end - 1] == next[new_end - 1]) {
        --old_end;
        --new_end;
    }
    while (old_end < original_.size() &&
           (static_cast<unsigned char>(original_[old_end]) & 0xc0) == 0x80) {
        ++old_end;
        ++new_end;
    }
    source_->replace(begin, old_end - begin, next.substr(begin, new_end - begin), group);
    build();
    if (changed)
        changed();
}

std::optional<std::size_t> FormattedEditor::replace(std::size_t at, std::size_t count,
                                                    const std::string& value, bool group) {
    if (version_ != source_->version()) {
        refresh();
        error = "The note changed. Review the refreshed text before editing.";
        return {};
    }
    if (can_edit && !can_edit())
        return {};
    const auto end = at + count;
    if (count && at == 0 && end == visible_.size() &&
        (parsed_.blocks.size() > 1 || !cells_.empty())) {
        const auto newline = original_.find("\r\n") == std::string::npos ? "\n" : "\r\n";
        const auto next = !parse_markdown(value).fences.empty()
                              ? normalized_newlines(value, newline)
                              : formatted_prose_paste(value, newline);
        error.clear();
        source_->break_undo_group();
        publish(next, false);
        return visible_offset(next.size());
    }
    const auto cell = cell_at(at, end);
    if (!cell && std::any_of(tables_.begin(), tables_.end(), [&](const auto& table) {
            return table.columns && (count ? at < table.end && end > table.begin
                                           : at >= table.begin && at < table.end);
        })) {
        error = "Edit one table cell at a time. Use Tab to move between cells.";
        return {};
    }
    auto insertion = !count && insertion_caret_ && insertion_caret_->first == at
                         ? insertion_caret_->second
                         : source_offset(at);
    bool verbatim = false;
    std::vector<std::pair<std::size_t, std::size_t>> deletions;
    for (const auto& map : mappings_) {
        if (at >= map.begin && at <= map.end && map.editable)
            verbatim = map.verbatim;
        if (end <= map.begin || at >= map.end)
            continue;
        if (map.whitespace) {
            deletions.emplace_back(whitespace_offset(map, std::max(at, map.begin)),
                                   whitespace_offset(map, std::min(end, map.end)));
            continue;
        }
        if (map.separator) {
            deletions.emplace_back(map.source_begin, map.source_end);
            continue;
        }
        if (!map.editable) {
            const bool image = std::any_of(images_.begin(), images_.end(), [&](const auto& item) {
                return item.run.source_begin == map.source_begin &&
                       item.run.source_end == map.source_end;
            });
            if (image && (at > map.begin || end < map.end)) {
                error = "Use Remove to remove an image, or select the complete image.";
                return {};
            }
            const auto control = std::find_if(
                controls_.begin(), controls_.end(),
                [&](const Control& c) { return c.begin == map.begin && c.end <= map.end; });
            const bool atom = control != controls_.end() && !control->marker;
            if (atom && (control->source_only || at > map.begin || end < map.end)) {
                error = "Use the task button or Source mode to edit this item.";
                return {};
            }
            deletions.emplace_back(map.source_begin, map.source_end);
            continue;
        }
        auto from = std::max(at, map.begin), to = std::min(end, map.end);
        if (map.end - map.begin == map.source_end - map.source_begin)
            deletions.emplace_back(map.source_begin + from - map.begin,
                                   map.source_begin + to - map.begin);
        else if (from == map.begin && to == map.end)
            deletions.emplace_back(map.source_begin, map.source_end);
        else {
            error = "Select the complete escaped character, or edit it in Source mode.";
            return {};
        }
    }
    if (!count)
        for (const auto& map : mappings_)
            if ((!map.editable && at >= map.begin && at < map.end && !cell) ||
                (map.editable && !map.separator && !map.whitespace && at > map.begin &&
                 at < map.end && map.end - map.begin != map.source_end - map.source_begin)) {
                error = "Use the task button or Source mode to edit this item.";
                return {};
            }
    if (!cell)
        for (const auto& fence : parsed_.fences)
            if (insertion >= fence.content_begin && insertion <= fence.content_end)
                verbatim = true;
    const auto source_line = insertion ? original_.rfind('\n', insertion - 1) : std::string::npos;
    const auto line_begin = source_line == std::string::npos ? 0 : source_line + 1;
    const bool fence =
        !cell &&
        fence_input(std::string_view(original_).substr(line_begin, insertion - line_begin), value);
    const auto newline = original_.find("\r\n") == std::string::npos ? "\n" : "\r\n";
    const bool markdown_paste = !cell && value.find_first_of("\r\n") != std::string::npos &&
                                !parse_markdown(value).fences.empty();
    auto inserted =
        normalized_newlines(verbatim || fence || markdown_paste ? value : escaped(value), newline);
    if (cell) {
        if (verbatim && value.find_first_of("`|") != std::string::npos) {
            error = "Edit pipes and backticks inside code cells in Source mode.";
            return {};
        }
        // A table cell is one Markdown source line. Pasting several lines keeps
        // their words in this cell, and literal pipes never create extra columns.
        std::string single_line;
        for (std::size_t i = 0; i < inserted.size(); ++i) {
            if (inserted[i] == '\r' && i + 1 < inserted.size() && inserted[i + 1] == '\n')
                continue;
            if (inserted[i] == '\n' || inserted[i] == '\r' || inserted[i] == '\t')
                single_line += ' ';
            else {
                if (inserted[i] == '|' ||
                    (!verbatim && std::string_view("-+.)").find(inserted[i]) != std::string_view::npos))
                    single_line += '\\';
                single_line += inserted[i];
            }
        }
        inserted = std::move(single_line);
        // Empty cells expose a selectable space, but have no source payload.
        const auto& active = cells_[*cell];
        if (active.source_begin == active.source_end)
            insertion = active.source_begin;
    } else if (!verbatim && !markdown_paste && value != "\n" &&
               value.find_first_of("\r\n") != std::string::npos) {
        const auto before = at ? visible_.rfind('\n', at - 1) : std::string::npos;
        const auto line_begin = before == std::string::npos ? 0 : before + 1;
        const auto after = visible_.find('\n', end);
        const auto line_end = after == std::string::npos ? visible_.size() : after;
        inserted = formatted_prose_paste(
            value, original_.find("\r\n") == std::string::npos ? "\n" : "\r\n",
            std::string_view(visible_).substr(line_begin, at - line_begin),
            std::string_view(visible_).substr(end, line_end - end));
        // Markdown inline formatting cannot cross a paragraph boundary. Close
        // and reopen the containing spans while preserving the pasted spacing.
        std::vector<MarkdownInlineSource> inside;
        for (const auto& span : parsed_.inline_sources)
            if (insertion >= span.content_begin && insertion <= span.content_end)
                inside.push_back(span);
        std::sort(inside.begin(), inside.end(),
                  [](const auto& a, const auto& b) { return a.begin < b.begin; });
        std::string close, open;
        for (const auto& span : inside) {
            close = original_.substr(span.content_end, span.end - span.content_end) + close;
            open += original_.substr(span.begin, span.content_begin - span.begin);
        }
        if (!inside.empty()) {
            static const std::regex paragraph(R"(\r?\n(?:[ \t]*\r?\n)+)");
            std::string split;
            std::size_t copied = 0;
            for (std::sregex_iterator it(inserted.begin(), inserted.end(), paragraph), last;
                 it != last; ++it) {
                split +=
                    inserted.substr(copied, it->position() - copied) + close + it->str() + open;
                copied = it->position() + it->length();
            }
            split += inserted.substr(copied);
            inserted = std::move(split);
        }
    }
    std::size_t caret_trailing = 0;
    if (!count && !value.empty() && value.find('\n') == std::string::npos)
        for (const auto& map : mappings_)
            if (map.separator && at > map.begin && at < map.end) {
                const std::string newline =
                    original_.find("\r\n") == std::string::npos ? "\n" : "\r\n";
                if (map.whitespace) {
                    // Keep both sides of the blank gap. A single remaining
                    // newline needs Markdown's hard-break spaces to stay visible
                    // when typing turns the adjacent lines into one paragraph.
                    auto before = original_.substr(map.source_begin, insertion - map.source_begin);
                    auto after = original_.substr(insertion, map.source_end - insertion);
                    auto keep_line_break = [](std::string& spacing) {
                        if (std::count(spacing.begin(), spacing.end(), '\n') != 1)
                            return;
                        auto at = spacing.find('\n');
                        if (at && spacing[at - 1] == '\r')
                            --at;
                        spacing.insert(at, "  ");
                    };
                    if (!map.previous_heading)
                        keep_line_break(before);
                    if (!map.next_heading)
                        keep_line_break(after);
                    deletions.emplace_back(map.source_begin, map.source_end);
                    insertion = map.source_begin;
                    caret_trailing = after.size();
                    inserted = before + inserted + after;
                    break;
                }
                deletions.emplace_back(map.source_begin, map.source_end);
                insertion = map.source_begin;
                inserted = newline + newline + inserted + newline + newline;
                caret_trailing = newline.size() * 2;
                break;
            }
    if (value == "\n" && !verbatim && !cell) {
        const auto line_end = original_.find('\n', insertion);
        const auto before = original_.rfind('\n', insertion ? insertion - 1 : 0);
        const auto line_begin = before == std::string::npos ? 0 : before + 1;
        const auto line = original_.substr(
            line_begin, (line_end == std::string::npos ? original_.size() : line_end) - line_begin);
        static const std::regex list(
            R"(^([ \t]*)([-+*]|[0-9]{1,9}[.)])([ \t]+)(\[[ xX]\][ \t]+)?)");
        std::smatch match;
        std::string prefix;
        if (std::regex_search(line, match, list)) {
            prefix = match.str();
            if (match[4].matched)
                prefix.replace(prefix.find('[') + 1, 1, " ");
            if (std::isdigit(static_cast<unsigned char>(match.str(2)[0]))) {
                const auto number = std::stoul(match.str(2));
                prefix.replace(match.length(1), match.length(2) - 1, std::to_string(number + 1));
            }
        }
        const auto newline = original_.find("\r\n") == std::string::npos ? "\n" : "\r\n";
        inserted = std::string(newline) + prefix;
        if (!prefix.empty() &&
            line.find_first_not_of(" \t\r", match.length()) == std::string::npos) {
            deletions.emplace_back(line_begin, line_begin + match.length());
            insertion = line_begin;
            inserted = newline;
        }
        std::vector<MarkdownInlineSource> inside;
        for (const auto& span : parsed_.inline_sources)
            if (insertion >= span.content_begin && insertion <= span.content_end)
                inside.push_back(span);
        std::sort(inside.begin(), inside.end(),
                  [](const auto& a, const auto& b) { return a.begin < b.begin; });
        std::string close, open;
        for (const auto& span : inside) {
            if (insertion == span.content_end)
                insertion = std::max(insertion, span.end);
            else {
                close = original_.substr(span.content_end, span.end - span.content_end) + close;
                open += original_.substr(span.begin, span.content_begin - span.begin);
            }
        }
        inserted = close + inserted + open;
    }
    // Drop empty inline wrappers only when their entire visible content was
    // removed. Wrappers containing the replacement retain their original syntax.
    for (const auto& span : parsed_.inline_sources) {
        bool found = false, covered = true;
        for (const auto& map : mappings_)
            if (map.editable && map.source_begin >= span.content_begin &&
                map.source_end <= span.content_end) {
                found = true;
                covered &= at <= map.begin && end >= map.end;
            }
        if (found && covered &&
            (value.empty() || insertion < span.content_begin || insertion > span.content_end)) {
            deletions.emplace_back(span.begin, span.content_begin);
            deletions.emplace_back(span.content_end, span.end);
        }
    }
    std::sort(deletions.begin(), deletions.end());
    std::vector<std::pair<std::size_t, std::size_t>> merged;
    for (auto range : deletions)
        if (!merged.empty() && range.first <= merged.back().second)
            merged.back().second = std::max(merged.back().second, range.second);
        else
            merged.push_back(range);
    auto next = original_;
    auto caret = insertion;
    for (auto it = merged.rbegin(); it != merged.rend(); ++it) {
        next.erase(it->first, it->second - it->first);
        if (it->first < insertion)
            caret -= std::min(insertion, it->second) - it->first;
    }
    next.insert(caret, inserted);
    caret += inserted.size() - caret_trailing;
    if (cell) {
        // Markdown block syntax is context-sensitive, especially when a table
        // omits its outer pipes. Never accept a cell edit that changes the
        // table's shape or turns it into a list, code block, or paragraph.
        auto shape = [](const MarkdownDocument& parsed, const std::string& text) {
            const auto rows = table_sources(parsed, text);
            std::vector<std::pair<std::size_t, std::size_t>> result;
            for (std::size_t i = 0; i < rows.size(); ++i)
                if (parsed.blocks[i].kind == BlockKind::table_row)
                    result.emplace_back(rows[i] ? rows[i]->table + 1 : 0,
                                        rows[i] ? rows[i]->cells.size() : 0);
            return result;
        };
        if (shape(parsed_, original_) != shape(parse_markdown(next), next)) {
            error = "This edit would change the table structure. Use Source mode instead.";
            return {};
        }
    }
    error.clear();
    publish(next, group);
    const auto visible_caret = visible_offset(caret);
    insertion_caret_ = std::pair{visible_caret, caret};
    return visible_caret;
}

void FormattedEditor::select_source(std::size_t cursor, std::size_t anchor) {
    refresh();
    source_->break_undo_group();
    insertion_caret_.reset();
    editor.select(visible_offset(anchor), visible_offset(cursor));
    if (cursor == anchor && cursor <= original_.size())
        for (const auto& map : mappings_)
            if (map.editable && cursor >= map.source_begin && cursor <= map.source_end) {
                insertion_caret_ = std::pair{editor.cursor, cursor};
                break;
            }
}

std::size_t FormattedEditor::source_cursor() const {
    return insertion_caret_ && insertion_caret_->first == editor.cursor
               ? insertion_caret_->second
               : source_offset(editor.cursor);
}

std::size_t FormattedEditor::source_anchor() const {
    return editor.anchor == editor.cursor ? source_cursor() : source_offset(editor.anchor);
}

std::string FormattedEditor::selected() const {
    const auto [begin, end] = editor.selection();
    auto at = begin;
    std::string result;
    for (const auto& map : mappings_) {
        if (map.editable || map.end <= begin || map.begin >= end)
            continue;
        const bool image = std::any_of(images_.begin(), images_.end(), [&](const auto& item) {
            return item.run.source_begin == map.source_begin &&
                   item.run.source_end == map.source_end;
        });
        if (!image)
            continue;
        if (at < map.begin)
            result += visible_.substr(at, map.begin - at);
        result += original_.substr(map.source_begin, map.source_end - map.source_begin);
        at = std::min(end, map.end);
    }
    if (at < end)
        result += visible_.substr(at, end - at);
    return result;
}

void FormattedEditor::insert(const std::string& value) {
    refresh();
    editor.insert(value);
}

std::pair<std::size_t, std::size_t> FormattedEditor::source_selection() const {
    const auto [begin, end] = editor.selection();
    return begin == end ? std::pair{source_cursor(), source_cursor()}
                        : std::pair{source_offset(begin), source_offset(end, false)};
}

void FormattedEditor::apply_markup(Markup action, std::string_view argument) {
    if (version_ != source_->version()) {
        refresh();
        error = "The note changed. Select the text again.";
        return;
    }
    if (can_edit && !can_edit())
        return;
    if (editor.composing()) {
        error = "Finish composing text before formatting.";
        return;
    }
    const auto [begin, end] = editor.selection();
    const bool inline_action = action == Markup::bold || action == Markup::italic ||
                               action == Markup::strikethrough || action == Markup::code ||
                               action == Markup::link || action == Markup::image ||
                               action == Markup::clear;
    for (const auto& map : mappings_)
        if ((begin == end ? begin >= map.begin && begin < map.end
                          : begin < map.end && end > map.begin) &&
            !map.editable &&
            (inline_action || std::any_of(controls_.begin(), controls_.end(), [&](const auto& c) {
                 return c.begin == map.begin && !c.marker;
             }))) {
            error = "Select editable text to format.";
            return;
        }
    if (!inline_action && in_table()) {
        error = "Use the table controls to change table structure.";
        return;
    }
    const auto [first, last] = source_selection();
    const auto change = markup_edit(original_, first, last, action, argument);
    error = change.error;
    if (!error.empty())
        return;
    auto next = original_;
    next.replace(change.begin, change.count, change.text);
    source_->break_undo_group();
    publish(next, false);
    editor.select(visible_offset(change.anchor), visible_offset(change.cursor));
    if (change.anchor == change.cursor)
        insertion_caret_ = std::pair{editor.cursor, change.cursor};
}

void FormattedEditor::format(unsigned flag) {
    apply_markup(flag == strong        ? Markup::bold
                 : flag == strike      ? Markup::strikethrough
                 : flag == inline_code ? Markup::code
                                       : Markup::italic);
}

std::string FormattedEditor::link_target() {
    refresh();
    const auto at = source_offset(editor.selection().first);
    for (const auto& block : parsed_.blocks)
        for (const auto& run : block.runs)
            if ((run.flags & link) && run.source_begin && at >= *run.source_begin &&
                at <= run.source_end)
                return run.target;
    return {};
}

void FormattedEditor::set_link(const std::string& target) {
    refresh();
    if (can_edit && !can_edit())
        return;
    const auto [begin, end] = editor.selection();
    if (!Document::valid_utf8(target) || begin == end ||
        visible_.substr(begin, end - begin).find('\n') != std::string::npos ||
        target.find_first_of("\r\n\0", 0, 3) != std::string::npos) {
        error = "Select a single-line link label and enter a single-line destination.";
        return;
    }
    for (const auto& map : mappings_)
        if (map.begin < end && map.end > begin && (!map.editable || map.verbatim)) {
            error = "Select ordinary text for the link label.";
            return;
        }
    auto first = source_offset(begin), last = source_offset(end, false);
    std::string label = original_.substr(first, last - first);
    for (const auto& span : parsed_.inline_sources)
        if (span.content_begin == first && span.content_end == last &&
            original_[span.begin] == '[') {
            first = span.begin;
            last = span.end;
            break;
        }
    std::string destination;
    for (unsigned char c : target) {
        if (c <= 32 || c == '(' || c == ')' || c == '\\' || c == '<' || c == '>' || c == '|') {
            constexpr auto hex = "0123456789ABCDEF";
            destination += '%';
            destination += hex[c >> 4];
            destination += hex[c & 15];
        } else
            destination += static_cast<char>(c);
    }
    auto next = original_;
    next.replace(first, last - first,
                 destination.empty() ? label : "[" + label + "](" + destination + ")");
    source_->break_undo_group();
    publish(next, false);
    editor.select(begin, end);
}

std::optional<std::size_t> FormattedEditor::cell_at(std::size_t begin, std::size_t end) const {
    for (std::size_t i = 0; i < cells_.size(); ++i)
        if (begin >= cells_[i].begin && end <= cells_[i].end)
            return i;
    return {};
}

bool FormattedEditor::in_table() const {
    const auto [begin, end] = editor.selection();
    return cell_at(begin, end).has_value();
}

void FormattedEditor::edit_table(TableOperation operation) {
    if (version_ != source_->version()) {
        refresh();
        error = "The note changed. Select the table cell again.";
        return;
    }
    if (can_edit && !can_edit())
        return;
    if (editor.composing()) {
        error = "Finish composing text before changing the table.";
        return;
    }
    const auto [begin, end] = editor.selection();
    const auto current = cell_at(begin, end);
    if (!current) {
        error = "Select a table cell first.";
        return;
    }
    const auto result = edit_markdown_table(original_, cells_[*current].source_begin, operation);
    if (!result) {
        error = result.error;
        return;
    }
    source_->break_undo_group();
    publish(result.source, false);
    for (const auto& cell : cells_)
        if (cell.source_begin == result.selection_begin && cell.source_end == result.selection_end) {
            editor.select(cell.begin, cell.end);
            return;
        }
    select_source(result.selection_end, result.selection_begin);
}

bool FormattedEditor::next_cell(bool backwards) {
    const auto [begin, end] = editor.selection();
    const auto current = cell_at(begin, end);
    if (!current)
        return false;
    if (editor.composing()) {
        error = "Finish composing text before moving to another cell.";
        return true;
    }
    source_->break_undo_group();
    insertion_caret_.reset();
    focused_control_.reset();
    const auto table_id = cells_[*current].table;
    if (backwards) {
        if (*current && cells_[*current - 1].table == table_id)
            editor.select(cells_[*current - 1].begin, cells_[*current - 1].end);
        return true;
    }
    if (*current + 1 < cells_.size() && cells_[*current + 1].table == table_id) {
        editor.select(cells_[*current + 1].begin, cells_[*current + 1].end);
        return true;
    }
    if (can_edit && !can_edit())
        return true;
    const auto table = tables_[table_id];
    const std::string newline = original_.find("\r\n") == std::string::npos ? "\n" : "\r\n";
    auto at = table.source_end;
    if (at && original_[at - 1] == '\r')
        --at;
    // A header-only table ends after its delimiter, not after its header text.
    const auto next_line = original_.find('\n', at);
    if (next_line != std::string::npos) {
        auto delimiter_end = original_.find('\n', next_line + 1);
        if (delimiter_end == std::string::npos)
            delimiter_end = original_.size();
        if (delimiter_row(original_, next_line + 1, delimiter_end)) {
            at = delimiter_end;
            if (at && original_[at - 1] == '\r')
                --at;
        }
    }
    std::string row = "|";
    for (std::size_t column = 0; column < table.columns; ++column)
        row += "  |";
    auto next = original_;
    next.insert(at, newline + row);
    publish(next, false);
    // Select the empty first cell so the next typed character replaces its hint.
    const auto target = at + newline.size() + 1;
    for (const auto& cell : cells_)
        if (cell.source_begin >= target) {
            editor.select(cell.begin, cell.end);
            break;
        }
    return true;
}

void FormattedEditor::insert_table(std::size_t body_rows, std::size_t columns) {
    refresh();
    if (can_edit && !can_edit())
        return;
    if (body_rows < 1 || body_rows > 100 || columns < 1 || columns > 20) {
        error = "Choose 1–100 body rows and 1–20 columns. A header row is included.";
        return;
    }
    if (editor.composing()) {
        error = "Finish composing text before inserting a table.";
        return;
    }
    const std::string newline = original_.find("\r\n") == std::string::npos ? "\n" : "\r\n";
    // Insert after the current block instead of splitting inline formatting,
    // lists, an existing table, or a fenced block at the caret.
    const auto cursor = source_cursor();
    auto at = original_.size();
    const auto table_rows = table_sources(parsed_, original_);
    for (std::size_t i = 0; i < parsed_.blocks.size(); ++i) {
        const auto& block = parsed_.blocks[i];
        if (cursor <= block.source_end) {
            auto last = block.source_end;
            if (block.kind == BlockKind::list_item || block.kind == BlockKind::quote) {
                error = "Insert a table from a normal paragraph outside lists and quotes.";
                return;
            }
            if (block.kind == BlockKind::code &&
                std::any_of(parsed_.fences.begin(), parsed_.fences.end(), [&](const auto& fence) {
                    return !fence.closed && cursor >= fence.open_begin;
                })) {
                error = "Close the code fence before inserting a table after it.";
                return;
            }
            if (table_rows[i]) {
                const auto table = table_rows[i]->table;
                last = table_rows[i]->end;
                while (i + 1 < table_rows.size() && table_rows[i + 1] &&
                       table_rows[i + 1]->table == table)
                    last = table_rows[++i]->end;
                // Preserve the delimiter of a header-only table.
                const auto next_line = original_.find('\n', last);
                if (table_rows[i]->header && next_line != std::string::npos) {
                    const auto end = original_.find('\n', next_line + 1);
                    last = end == std::string::npos ? original_.size() : end;
                }
            } else if (block.kind == BlockKind::table_row) {
                error = "Insert a table outside this complex table, or use Source mode.";
                return;
            }
            if (last && original_[last - 1] == '\n')
                --last;
            auto end = original_.find('\n', last);
            if (block.kind == BlockKind::heading && end != std::string::npos) {
                const auto underline_end = original_.find('\n', end + 1);
                const auto underline = original_.substr(
                    end + 1, (underline_end == std::string::npos ? original_.size() : underline_end) - end - 1);
                static const std::regex setext(R"(^ {0,3}(=+|-+)[ \t\r]*$)");
                if (std::regex_match(underline, setext))
                    end = underline_end;
            }
            at = end == std::string::npos ? original_.size() : end;
            if (at && original_[at - 1] == '\r')
                --at;
            break;
        }
    }
    std::string table = "|";
    for (std::size_t column = 1; column <= columns; ++column)
        table += " Column " + std::to_string(column) + " |";
    table += newline + "|";
    for (std::size_t column = 0; column < columns; ++column)
        table += " --- |";
    for (std::size_t row = 0; row < body_rows; ++row) {
        table += newline + "|";
        for (std::size_t column = 0; column < columns; ++column)
            table += "  |";
    }
    const auto prefix = at ? newline + newline : std::string{};
    const auto suffix = newline + newline;
    auto next = original_;
    next.insert(at, prefix + table + suffix);
    source_->break_undo_group();
    publish(next, false);
    select_source(at + prefix.size() + 10, at + prefix.size() + 2);
}

bool FormattedEditor::key(const ui::KeyEvent& event) {
    refresh();
    if (!event.modifiers.ctrl && !event.modifiers.alt) {
        const auto selection = editor.selection();
        if (const auto current = cell_at(selection.first, selection.second)) {
            const auto& cell = cells_[*current];
            std::optional<std::size_t> destination;
            if (event.keysym == XKB_KEY_Home || event.keysym == XKB_KEY_End)
                destination = event.keysym == XKB_KEY_Home ? cell.begin : cell.end;
            else if (event.keysym == XKB_KEY_Up || event.keysym == XKB_KEY_Down) {
                const auto row = std::find_if(table_rows_.begin(), table_rows_.end(),
                                              [&](const auto& item) {
                                                  return *current >= item.first_cell &&
                                                         *current < item.last_cell;
                                              });
                if (row != table_rows_.end()) {
                    auto next = row;
                    if (event.keysym == XKB_KEY_Up && row != table_rows_.begin())
                        --next;
                    else if (event.keysym == XKB_KEY_Down && row + 1 != table_rows_.end())
                        ++next;
                    if (next != row && next->table == row->table) {
                        const auto& target = cells_[next->first_cell + cell.column];
                        auto at = target.begin;
                        for (auto from = cell.begin; from < editor.cursor && at < target.end;
                             from = editor.document->next_grapheme(from))
                            at = editor.document->next_grapheme(at);
                        destination = at;
                    }
                }
            }
            if (destination && !editor.composing()) {
                source_->break_undo_group();
                insertion_caret_.reset();
                editor.select(event.modifiers.shift ? editor.anchor : *destination, *destination);
                return true;
            }
        }
    }
    if (!event.modifiers.ctrl && !event.modifiers.alt &&
        (event.keysym == XKB_KEY_Tab || event.keysym == XKB_KEY_ISO_Left_Tab ||
         event.keysym == XKB_KEY_Return) &&
        next_cell(event.modifiers.shift || event.keysym == XKB_KEY_ISO_Left_Tab))
        return true;
    if (event.keysym == XKB_KEY_Tab && !event.modifiers.ctrl && !controls_.empty()) {
        auto index = focused_control_.value_or(event.modifiers.shift ? 0 : controls_.size() - 1);
        index = (index + controls_.size() + (event.modifiers.shift ? -1 : 1)) % controls_.size();
        focused_control_ = index;
        editor.select(controls_[index].begin, controls_[index].end);
        return true;
    }
    if (focused_control_ && (event.keysym == XKB_KEY_Return || event.keysym == XKB_KEY_space)) {
        activate(controls_[*focused_control_], version_);
        return true;
    }
    focused_control_.reset();
    if (event.text.empty() && !event.input_edit) {
        source_->break_undo_group();
        insertion_caret_.reset();
    }
    return editor.key(event);
}

void FormattedEditor::layout_tables(ui::Renderer& renderer, ui::Rect bounds) {
    const bool viewport_changed = table_view_width_ != std::max(1.F, bounds.width - 60);
    table_view_width_ = std::max(1.F, bounds.width - 60);
    auto measure = [&](std::size_t begin, std::size_t end) {
        float width = 0;
        for (auto at = begin; at < end;) {
            auto stop = end;
            unsigned flags = 0;
            for (const auto& format : editor.formats) {
                if (format.begin > at)
                    stop = std::min(stop, format.begin);
                if (format.begin <= at && format.end > at) {
                    flags |= format.flags;
                    stop = std::min(stop, format.end);
                }
            }
            const auto face = flags & inline_code                      ? ui::Typeface::monospace
                              : (flags & strong) && (flags & emphasis) ? ui::Typeface::bold_italic
                              : flags & strong                         ? ui::Typeface::bold
                              : flags & emphasis                       ? ui::Typeface::italic
                                                                       : ui::Typeface::proportional;
            width += renderer.fonts()
                         .layout_uncached(std::string_view(visible_).substr(at, stop - at),
                                          editor.font_size, renderer.scale(), face)
                         .width /
                     renderer.scale();
            at = stop;
        }
        return width;
    };
    const bool remeasure = measured_version_ != version_ || measured_font_ != editor.font_size ||
                           measured_scale_ != renderer.scale();
    if (remeasure) {
        measured_version_ = version_;
        measured_font_ = editor.font_size;
        measured_scale_ = renderer.scale();
        cell_widths_.resize(cells_.size());
        column_widths_.clear();
        for (const auto& table : tables_)
            column_widths_.emplace_back(table.columns, 100.F);
        for (std::size_t i = 0; i < cells_.size(); ++i) {
            const auto& cell = cells_[i];
            cell_widths_[i] =
                cell.source_begin == cell.source_end ? 0 : measure(cell.begin, cell.end);
            auto& width = column_widths_[cell.table][cell.column];
            width = std::max(width, cell_widths_[i] + 24);
        }
        table_totals_.clear();
        for (const auto& widths : column_widths_)
            table_totals_.push_back(std::accumulate(widths.begin(), widths.end(), 0.F));
    }
    table_scroll_.resize(tables_.size(), 0);
    for (std::size_t i = 0; i < table_scroll_.size(); ++i)
        table_scroll_[i] = std::clamp(table_scroll_[i], 0.F,
                                    std::max(0.F, table_totals_[i] - table_view_width_));
    const auto selection = editor.selection();
    if (remeasure || viewport_changed || last_table_selection_ != selection) {
        if (const auto active = cell_at(selection.first, selection.second)) {
            const auto& cell = cells_[*active];
            const auto& widths = column_widths_[cell.table];
            float left = std::accumulate(widths.begin(), widths.begin() + cell.column, 0.F);
            float right = left + std::min(widths[cell.column], table_view_width_);
            if (selection.first == selection.second) {
                left += 12 + measure(cell.begin, editor.cursor);
                right = left + 3;
            }
            auto& scroll = table_scroll_[cell.table];
            if (left < scroll)
                scroll = left;
            if (right > scroll + table_view_width_)
                scroll = right - table_view_width_;
            scroll = std::clamp(scroll, 0.F,
                                std::max(0.F, table_totals_[cell.table] - table_view_width_));
        }
        last_table_selection_ = selection;
    }
    std::vector<EditorSpacer> spacers;
    std::vector<EditorUnwrappedLine> lines;
    for (const auto& row : table_rows_) {
        spacers.push_back({row.begin, row.begin + 1, 12});
        for (auto i = row.first_cell; i < row.last_cell; ++i) {
            const auto& cell = cells_[i];
            // Empty cells have a source-mapping placeholder, not a visible
            // space. Both caret edges must sit where the first character lands.
            if (cell.source_begin == cell.source_end)
                spacers.push_back({cell.begin, cell.end, 0});
            spacers.push_back({cell.end, cell.end + 1,
                               column_widths_[cell.table][cell.column] - cell_widths_[i]});
        }
        lines.push_back({row.begin, row.end, -table_scroll_[row.table]});
    }
    if (editor.spacers != spacers || editor.unwrapped_lines != lines) {
        editor.spacers = std::move(spacers);
        editor.unwrapped_lines = std::move(lines);
        editor.invalidate_layout();
    }
}

void FormattedEditor::draw_tables(ui::Renderer& renderer, ui::Rect bounds, const Palette& palette) {
    const ui::Rect viewport{bounds.x + 30, bounds.y, table_view_width_, bounds.height};
    renderer.push_clip(viewport);
    cell_hits_.clear();
    table_hits_.clear();
    const auto selection = editor.selection();
    const auto active = cell_at(selection.first, selection.second);
    std::vector<std::size_t> row_numbers(tables_.size());
    for (const auto& row : table_rows_) {
        const auto row_number = row_numbers[row.table]++;
        bool row_hit = false;
        for (auto i = row.first_cell; i < row.last_cell; ++i) {
            const auto& cell = cells_[i];
            const auto text = editor.range_rects(cell.begin, cell.end);
            if (text.empty())
                continue;
            const ui::Rect rect{text.front().x - 12, text.front().y - 8,
                                column_widths_[cell.table][cell.column], text.front().height * 2};
            const auto clipped = rect.intersect(viewport);
            if (clipped.empty())
                continue;
            renderer.draw_box(rect, {.fill = row.header ? palette.raised : palette.panel,
                                     .border_width = 1,
                                     .border = palette.muted.with_alpha(.35F)});
            if (row.header)
                renderer.fill_rect({rect.x, rect.bottom() - 2, rect.width, 2},
                                    palette.accent.with_alpha(.45F));
            if (active == i && editor.focused)
                renderer.draw_box(rect, {.fill = ui::Color::rgba(0),
                                         .border_width = 2,
                                         .border = palette.accent});
            cell_hits_.emplace_back(clipped, i);
            if (!row_hit) {
                table_hits_.emplace_back(ui::Rect{viewport.x, rect.y, viewport.width, rect.height}
                                            .intersect(viewport), row.table);
                row_hit = true;
            }
            rummage::core::AccessibleNode node;
            node.id = "formatted-table-" + std::to_string(row.table) + "-cell-" + std::to_string(i);
            node.name = (row.header ? "Header" : "Row " + std::to_string(row_number)) +
                        ", column " + std::to_string(cell.column + 1);
            node.description = "Tab moves between cells. Shift and mouse wheel scroll horizontally.";
            node.role = rummage::core::AccessibleRole::entry;
            node.editable = !can_edit || can_edit();
            node.focused = active == i && editor.focused;
            node.text = cell.source_begin == cell.source_end
                            ? ""
                            : visible_.substr(cell.begin, cell.end - cell.begin);
            node.perform = [this, alive = std::weak_ptr<int>(lifetime_), cell,
                            version = version_](const rummage::core::AccessibleEdit& event) {
                if (alive.expired() || version != source_->version())
                    return false;
                if (event.kind != rummage::core::AccessibleEdit::Kind::focus &&
                    event.kind != rummage::core::AccessibleEdit::Kind::activate &&
                    event.kind != rummage::core::AccessibleEdit::Kind::set_text)
                    return false;
                editor.select(cell.begin, cell.end);
                if (event.kind == rummage::core::AccessibleEdit::Kind::set_text)
                    insert(event.text);
                return true;
            };
            renderer.accessible(node, clipped);
        }
    }
    // A compact thumb advertises horizontally scrollable tables without adding
    // document text. Keyboard navigation also reveals the focused cell.
    for (std::size_t table = 0; table < table_totals_.size(); ++table) {
        if (table_totals_[table] <= table_view_width_)
            continue;
        const auto row = std::find_if(table_rows_.rbegin(), table_rows_.rend(),
                                      [&](const auto& item) { return item.table == table; });
        if (row == table_rows_.rend())
            continue;
        const auto text = editor.range_rects(cells_[row->first_cell].begin,
                                             cells_[row->first_cell].end);
        if (text.empty())
            continue;
        const auto y = text.front().y - 8 + text.front().height * 2 - 7;
        renderer.fill_rect({viewport.x, y, viewport.width, 4}, palette.raised);
        const float width = std::max(24.F, viewport.width * viewport.width / table_totals_[table]);
        const float x = viewport.x + (viewport.width - width) * table_scroll_[table] /
                                        (table_totals_[table] - viewport.width);
        renderer.fill_rect({x, y, width, 4}, palette.muted);
    }
    renderer.pop_clip();
}

void FormattedEditor::draw(ui::Renderer& renderer, ui::Rect bounds, const Palette& palette) {
    refresh();
    layout_tables(renderer, bounds);
    editor.draw(renderer, bounds, palette, [&] { draw_tables(renderer, bounds, palette); });
    hits_.clear();
    image_hits_.clear();
    renderer.push_clip(bounds);
    for (std::size_t index = 0; index < images_.size(); ++index) {
        const auto& image = images_[index];
        const auto rows = editor.range_rects(image.begin, image.end);
        if (rows.empty())
            continue;
        const ui::Rect rect{bounds.x + 30, rows.front().y, std::max(1.F, bounds.width - 60),
                            rows.back().bottom() - rows.front().y};
        if (rect.intersect(bounds).empty())
            continue;
        image_hits_.emplace_back(rect.intersect(bounds), index);
        renderer.draw_box(rect, {.fill = palette.panel, .radius = ui::Corners::all(6)});
        if (draw_image)
            draw_image(renderer, image.run, rect);
        else
            renderer.draw_text("Image: " + image.run.text, rect.x + 8, rect.y + 8, 13,
                               palette.muted, rect.width - 16);
        const auto [begin, end] = editor.selection();
        if (begin <= image.begin && end >= image.end)
            renderer.draw_box(
                rect, {.fill = ui::Color::rgba(0), .border_width = 2, .border = palette.accent});
    }
    for (std::size_t i = 0; i < controls_.size(); ++i) {
        const auto& control = controls_[i];
        auto rectangles = editor.range_rects(control.begin, control.end);
        if (!control.task_id.empty()) {
            // Both controls share a single row, including when its text wraps.
            const auto first = control.task_toggle ? i : i - 1;
            const auto& checkbox = controls_[first];
            const auto& title = controls_[first + 1];
            const auto spans = editor.range_rects(checkbox.begin, title.end);
            if (spans.empty())
                continue;
            auto row = spans.front();
            float bottom = row.bottom();
            for (const auto& span : spans) {
                row.x = std::min(row.x, span.x);
                bottom = std::max(bottom, span.bottom());
            }
            row.y -= 4;
            row.width = std::max(44.F, bounds.right() - 30 - row.x);
            row.height = std::max(36.F, bottom + 4 - row.y);
            if (control.task_toggle) {
                const auto suffix = task_status ? task_status(control.task_id) : std::string{};
                draw_task_card(renderer, row, palette, title.label.substr(6) + suffix,
                               checkbox.checked, focused_control_ == first);
                if (focused_control_ == first + 1)
                    renderer.draw_box(row, {.fill = ui::Color::rgba(0),
                                             .radius = ui::Corners::all(9),
                                             .border_width = 1,
                                             .border = palette.accent});
            }
            rectangles = {control.task_toggle
                              ? task_card_checkbox(row)
                              : ui::Rect{row.x + 40, row.y, row.width - 40, row.height}};
        }
        for (auto rect : rectangles) {
            rect = rect.intersect(bounds);
            if (rect.empty())
                continue;
            if (control.image) {
                renderer.draw_box({rect.x - 4, rect.y - 2, rect.width + 8, rect.height + 4},
                                  {.fill = palette.raised, .radius = ui::Corners::all(4),
                                   .border_width = 1,
                                   .border = focused_control_ == i ? palette.accent
                                                                  : palette.muted.with_alpha(.4F)});
                renderer.draw_text(visible_.substr(control.begin, control.end - control.begin),
                                   rect.x, rect.y, editor.font_size, palette.text, rect.width + 1);
            }
            if (tooltip)
                tooltip(rect, control.label);
            hits_.emplace_back(rect, i);
            rummage::core::AccessibleNode node;
            node.id = "formatted-control-" + std::to_string(i);
            node.name = control.label;
            node.role = rummage::core::AccessibleRole::button;
            node.enabled = true;
            node.checkable = control.marker.has_value() || control.task_toggle;
            node.checked = control.checked;
            if (node.checkable)
                node.role = rummage::core::AccessibleRole::check_box;
            node.perform = [this, alive = std::weak_ptr<int>(lifetime_), control,
                            version = version_](const rummage::core::AccessibleEdit& event) {
                if (alive.expired() || event.kind != rummage::core::AccessibleEdit::Kind::activate)
                    return false;
                activate(control, version);
                return true;
            };
            renderer.accessible(node, rect);
        }
    }
    renderer.pop_clip();
}

bool FormattedEditor::pointer(const ui::PointerEvent& event) {
    const bool stale = version_ != source_->version();
    refresh();
    auto contains = [&](ui::Rect rect) {
        return event.x >= rect.x && event.x < rect.right() && event.y >= rect.y &&
               event.y < rect.bottom();
    };
    if (event.kind == ui::PointerEvent::Kind::scroll &&
        (event.scroll_x != 0 || event.modifiers.shift))
        for (const auto& [rect, table] : table_hits_)
            if (contains(rect)) {
                const auto amount = event.scroll_x != 0 ? event.scroll_x : event.scroll_y;
                table_scroll_[table] =
                    std::clamp(table_scroll_[table] + amount, 0.F,
                                std::max(0.F, table_totals_[table] - table_view_width_));
                return true;
            }
    if (event.kind == ui::PointerEvent::Kind::press && event.button == ui::PointerButton::left) {
        source_->break_undo_group();
        insertion_caret_.reset();
        dragging_cell_.reset();
        if (stale)
            return true;
        for (const auto& [rect, cell] : cell_hits_)
            if (contains(rect)) {
                dragging_cell_ = cell;
                break;
            }
        for (const auto& [rect, index] : hits_)
            if (event.x >= rect.x && event.x < rect.right() && event.y >= rect.y &&
                event.y < rect.bottom()) {
                activate(controls_[index], version_);
                return true;
            }
        for (const auto& [rect, index] : image_hits_)
            if (contains(rect)) {
                const auto& run = images_[index].run;
                for (const auto& map : mappings_)
                    if (!map.editable && map.source_begin == *run.source_begin &&
                        map.source_end == run.source_end) {
                        editor.select(map.begin, map.end);
                        focused_control_.reset();
                        return true;
                    }
            }
    }
    auto adjusted = event;
    if (dragging_cell_ && *dragging_cell_ < cells_.size() &&
        (event.kind == ui::PointerEvent::Kind::press || event.kind == ui::PointerEvent::Kind::motion)) {
        const auto& cell = cells_[*dragging_cell_];
        const auto text = editor.range_rects(cell.begin, cell.end);
        if (!text.empty()) {
            adjusted.x = std::clamp(event.x, text.front().x, text.front().right());
            adjusted.y = text.front().y + 5;
        }
    }
    const auto handled = editor.pointer(adjusted);
    if (event.kind == ui::PointerEvent::Kind::release || event.kind == ui::PointerEvent::Kind::leave)
        dragging_cell_.reset();
    if (event.kind == ui::PointerEvent::Kind::press && event.button == ui::PointerButton::left &&
        editor.cursor == editor.anchor)
        for (const auto& map : mappings_)
            if (!map.editable && !map.separator && editor.cursor >= map.begin &&
                editor.cursor < map.end)
                for (const auto& cell : cells_)
                    if (cell.end == map.begin || cell.begin == map.end) {
                        const auto caret = cell.end == map.begin ? cell.end : cell.begin;
                        editor.select(caret, caret);
                        return handled;
                    }
    return handled;
}

void FormattedEditor::activate(const Control& control, std::uint64_t version) {
    if (version != source_->version()) {
        refresh();
        error = "The note changed. Activate the refreshed control again.";
        return;
    }
    if (editor.composing()) {
        error = "Finish composing text before activating this control.";
        return;
    }
    if (control.image && *control.image < images_.size()) {
        const auto run = images_[*control.image].run;
        if (control.image_action == 0 && open_image)
            open_image(run.target);
        else if (control.image_action == 1 && (!can_edit || can_edit())) {
            auto next = original_;
            next.erase(*run.source_begin, run.source_end - *run.source_begin);
            source_->break_undo_group();
            publish(next, false);
            select_source(*run.source_begin, *run.source_begin);
        } else if (control.image_action == 2 && edit_source) {
            select_source(run.source_end, *run.source_begin);
            edit_source();
        }
    } else if (control.task_toggle) {
        if (toggle_task && (!can_edit || can_edit()))
            toggle_task(control.task_id);
    } else if (!control.task_id.empty() && edit_task)
        edit_task(control.task_id);
    else if (control.source_only && edit_source) {
        editor.select(control.begin, control.end);
        edit_source();
    } else if (control.marker && (!can_edit || can_edit())) {
        auto next = original_;
        if (*control.marker < next.size() &&
            (next[*control.marker] == ' ' || next[*control.marker] == 'x' ||
             next[*control.marker] == 'X')) {
            next[*control.marker] = control.checked ? ' ' : 'x';
            source_->break_undo_group();
            publish(next, false);
        }
    }
}
}  // namespace notaker
