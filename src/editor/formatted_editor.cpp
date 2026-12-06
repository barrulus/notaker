#include "formatted_editor.hpp"
#include "app/task_card.hpp"

#include <algorithm>
#include <regex>
#include <xkbcommon/xkbcommon-keysyms.h>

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

std::size_t FormattedEditor::source_offset(std::size_t at, bool right) const {
    std::optional<std::size_t> edge;
    for (const auto& map : mappings_)
        if (at >= map.begin && at <= map.end) {
            if (right && at == map.end) {
                edge = map.source_end;
                continue;
            }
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
    visible_.clear();
    mappings_.clear();
    controls_.clear();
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
    for (const auto& block : parsed_.blocks) {
        auto raw_begin = block.source_begin.value_or(previous_end);
        auto raw_end = block.source_end;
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
        if (!visible_.empty()) {
            const auto separator =
                previous_kind == BlockKind::list_item && block.kind == BlockKind::list_item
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
        } else if (block.kind == BlockKind::table_row ||
                   std::any_of(block.runs.begin(), block.runs.end(),
                               [](const MarkdownRun& run) { return run.flags & image; })) {
            append(block.kind == BlockKind::table_row ? "[Table — edit in Source]"
                                                      : "[Image — edit in Source]",
                   raw_begin, raw_end, link, false);
            controls_.push_back({at, visible_.size(), {}, "Edit in Source", {}, false, true});
        } else {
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
                unsigned flags = run.flags;
                if (block.kind == BlockKind::heading)
                    flags |= strong | link;
                if (block.kind == BlockKind::code)
                    flags |= inline_code;
                append(run.text, *run.source_begin, run.source_end, flags, true,
                       block.kind == BlockKind::code || (run.flags & inline_code));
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
    if (count && at == 0 && end == visible_.size() && parsed_.blocks.size() > 1) {
        const auto next = escaped(value);
        error.clear();
        source_->break_undo_group();
        publish(next, false);
        return visible_offset(next.size());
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
        if (map.separator) {
            deletions.emplace_back(map.source_begin, map.source_end);
            continue;
        }
        if (!map.editable) {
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
            if ((!map.editable && at >= map.begin && at < map.end) ||
                (map.editable && !map.separator && at > map.begin && at < map.end &&
                 map.end - map.begin != map.source_end - map.source_begin)) {
                error = "Use the task button or Source mode to edit this item.";
                return {};
            }
    auto inserted = verbatim ? value : escaped(value);
    if (!verbatim && value != "\n" && value.find('\n') != std::string::npos) {
        std::string multiline;
        for (std::size_t i = 0; i < inserted.size(); ++i) {
            if (inserted[i] == '\r' && i + 1 < inserted.size() && inserted[i + 1] == '\n')
                continue;
            if (inserted[i] == '\n')
                multiline += original_.find("\r\n") == std::string::npos ? "  \n" : "  \r\n";
            else
                multiline += inserted[i];
        }
        inserted = std::move(multiline);
    }
    std::size_t caret_trailing = 0;
    if (!count && !value.empty() && value.find('\n') == std::string::npos)
        for (const auto& map : mappings_)
            if (map.separator && at > map.begin && at < map.end) {
                const std::string newline =
                    original_.find("\r\n") == std::string::npos ? "\n" : "\r\n";
                deletions.emplace_back(map.source_begin, map.source_end);
                insertion = map.source_begin;
                inserted = newline + newline + inserted + newline + newline;
                caret_trailing = newline.size() * 2;
                break;
            }
    if (value == "\n" && !verbatim) {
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
        inserted = std::string(newline) + (prefix.empty() ? newline : prefix);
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
}

std::size_t FormattedEditor::source_cursor() const {
    return insertion_caret_ && insertion_caret_->first == editor.cursor
               ? insertion_caret_->second
               : source_offset(editor.cursor);
}

std::size_t FormattedEditor::source_anchor() const { return source_offset(editor.anchor); }

void FormattedEditor::insert(const std::string& value) {
    refresh();
    editor.insert(value);
}

void FormattedEditor::format(unsigned flag) {
    refresh();
    if (can_edit && !can_edit())
        return;
    const auto [begin, end] = editor.selection();
    if (begin == end) {
        error = "Select text to format.";
        return;
    }
    if (visible_.substr(begin, end - begin).find('\n') != std::string::npos) {
        error = "Format one paragraph at a time.";
        return;
    }
    for (const auto& map : mappings_)
        if (map.begin < end && map.end > begin && (!map.editable || map.verbatim)) {
            error = "Select ordinary text to format.";
            return;
        }
    const auto first = source_offset(begin), last = source_offset(end, false);
    const std::string marker = flag == strong ? "**" : "*";
    auto next = original_;
    if (first >= marker.size() && next.substr(first - marker.size(), marker.size()) == marker &&
        next.substr(last, marker.size()) == marker) {
        next.erase(last, marker.size());
        next.erase(first - marker.size(), marker.size());
    } else {
        next.insert(last, marker);
        next.insert(first, marker);
    }
    source_->break_undo_group();
    publish(next, false);
    editor.select(begin, end);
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
        if (c <= 32 || c == '(' || c == ')' || c == '\\' || c == '<' || c == '>') {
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

bool FormattedEditor::key(const ui::KeyEvent& event) {
    refresh();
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

void FormattedEditor::draw(ui::Renderer& renderer, ui::Rect bounds, const Palette& palette) {
    refresh();
    editor.draw(renderer, bounds, palette);
    hits_.clear();
    renderer.push_clip(bounds);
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
    if (event.kind == ui::PointerEvent::Kind::press && event.button == ui::PointerButton::left) {
        source_->break_undo_group();
        insertion_caret_.reset();
        if (stale)
            return true;
        for (const auto& [rect, index] : hits_)
            if (event.x >= rect.x && event.x < rect.right() && event.y >= rect.y &&
                event.y < rect.bottom()) {
                activate(controls_[index], version_);
                return true;
            }
    }
    return editor.pointer(event);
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
    if (control.task_toggle) {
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
