#include "task_view.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>

#include "icons.hpp"

namespace notaker {
namespace {
using namespace std::chrono;

std::string date_string(int y, int m, int d) {
    char text[16];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d", y, m, d);
    return text;
}

void initialize_month(TaskViewState& state) {
    if (state.year != 0 && state.month != 0)
        return;
    auto now = std::time(nullptr);
    std::tm local{};
    if (const auto* result = std::localtime(&now))
        local = *result;
    state.year = local.tm_year + 1900;
    state.month = local.tm_mon + 1;
}

bool accepts(const TaskViewEntry& entry, TaskViewFilter filter) {
    switch (filter) {
        case TaskViewFilter::all:
            return true;
        case TaskViewFilter::active:
            return !entry.task.done;
        case TaskViewFilter::completed:
            return entry.task.done;
        case TaskViewFilter::blocked:
            return !entry.task.done && entry.blocked;
        case TaskViewFilter::undated:
            return !entry.task.target;
    }
    return false;
}

void change_month(TaskViewState& state, int delta) {
    auto next =
        year_month{year{state.year}, month{static_cast<unsigned>(state.month)}} + months{delta};
    auto next_year = static_cast<int>(next.year());
    if (next_year < 1 || next_year > 9999)
        return;
    state.year = next_year;
    state.month = static_cast<int>(static_cast<unsigned>(next.month()));
    state.selected_date.clear();
    state.scroll = 0;
}
}  // namespace

void draw_task_view(TaskViewState& state, const std::vector<TaskViewEntry>& entries,
                    ui::Rect bounds, ui::Renderer& r, const Palette& palette,
                    const TaskViewButton& draw_button, const TaskViewEmit& emit) {
    initialize_month(state);
    state.bounds = bounds;
    state.rows.clear();
    state.days.clear();
    state.list_bounds = {};
    if (bounds.width < 100 || bounds.height < 32)
        return;

    std::vector<const TaskViewEntry*> ordered;
    for (const auto& entry : entries) {
        ordered.push_back(&entry);
    }
    std::stable_sort(ordered.begin(), ordered.end(), [](auto* a, auto* b) {
        if (a->task.order != b->task.order)
            return a->task.order < b->task.order;
        return a->task.id < b->task.id;
    });

    const std::array filters{
        std::pair{TaskViewFilter::all, "All"},
        std::pair{TaskViewFilter::active, "Active"},
        std::pair{TaskViewFilter::completed, "Completed"},
        std::pair{TaskViewFilter::blocked, "Blocked"},
        std::pair{TaskViewFilter::undated, "Undated"},
    };
    std::vector<const TaskViewEntry*> visible;
    for (const auto* entry : ordered)
        if (accepts(*entry, state.filter) && (!state.calendar || state.selected_date.empty() ||
                                              entry->task.target == state.selected_date))
            visible.push_back(entry);

    constexpr float row_height = 36, row_gap = 2;
    const float total_height = visible.size() * (row_height + row_gap);
    float header_height = 98, filter_x = 0;
    for (const auto& [filter, label] : filters) {
        (void)label;
        float width = filter == TaskViewFilter::all         ? 44
                      : filter == TaskViewFilter::completed ? 94
                                                            : 78;
        if (filter_x + width > bounds.width && filter_x > 0) {
            filter_x = 0;
            header_height += 34;
        }
        filter_x += width + 4;
    }
    if (state.calendar) {
        auto first =
            year_month_day{year{state.year}, month{static_cast<unsigned>(state.month)}, day{1}};
        auto offset = weekday{sys_days{first}}.iso_encoding() - 1;
        auto last = year_month_day_last{first.year(), month_day_last{first.month()}};
        auto week_count = (offset + static_cast<unsigned>(last.day()) + 6) / 7;
        header_height += 94 + week_count * (bounds.height < 500 ? 32 : 42);
    }
    state.scroll_entire = state.calendar || bounds.height < header_height + row_height + row_gap;
    float full_height =
        state.scroll_entire ? header_height + std::max(44.F, total_height) : total_height;
    float scroll_height =
        state.scroll_entire ? bounds.height : std::max(0.F, bounds.height - header_height);
    state.max_scroll = std::max(0.F, full_height - scroll_height);

    r.push_clip(bounds);
    auto button = [&](ui::Rect rect, std::string label, std::function<void()> action,
                      bool selected) {
        if (rect.y >= bounds.y && rect.bottom() <= bounds.bottom())
            draw_button(rect, std::move(label), std::move(action), selected);
        else if (!rect.intersect(bounds).empty()) {
            r.draw_box(rect, {.fill = selected ? palette.selection : palette.raised,
                              .radius = ui::Corners::all(6)});
            r.draw_text(label, rect.x + 10, rect.y + 7, 12, palette.text, rect.width - 16);
        }
    };
    state.scroll = std::clamp(state.scroll, 0.F, state.max_scroll);
    float x = bounds.x, y = bounds.y - (state.scroll_entire ? state.scroll : 0.F);
    button(
        {x, y, 76, 30}, "Tasks",
        [&state] {
            state.calendar = false;
            state.scroll = 0;
        },
        !state.calendar);
    button(
        {x + 82, y, 88, 30}, "Calendar",
        [&state] {
            state.calendar = true;
            state.scroll = 0;
        },
        state.calendar);
    y += 38;

    float fx = x;
    for (const auto& [filter, label] : filters) {
        float width = filter == TaskViewFilter::all         ? 44
                      : filter == TaskViewFilter::completed ? 94
                                                            : 78;
        if (fx + width > bounds.right() && fx > x) {
            fx = x;
            y += 34;
        }
        button(
            {fx, y, width, 28}, label,
            [&state, filter] {
                state.filter = filter;
                state.scroll = 0;
            },
            state.filter == filter);
        fx += width + 4;
    }
    y += 36;

    if (state.calendar) {
        static constexpr std::array months_names{"January",   "February", "March",    "April",
                                                 "May",       "June",     "July",     "August",
                                                 "September", "October",  "November", "December"};
        button({x, y, 32, 28}, "<", [&state] { change_month(state, -1); }, false);
        button({bounds.right() - 32, y, 32, 28}, ">", [&state] { change_month(state, 1); }, false);
        r.draw_text(std::string(months_names[state.month - 1]) + " " + std::to_string(state.year),
                    x + 40, y + 6, 14, palette.text, bounds.width - 80);
        y += 34;
        static constexpr std::array weekdays{"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
        float cell_width = bounds.width / 7;
        for (int col = 0; col < 7; ++col)
            r.draw_text(weekdays[col], x + col * cell_width + 7, y, 11, palette.muted,
                        cell_width - 8);
        y += 20;

        auto first =
            year_month_day{year{state.year}, month{static_cast<unsigned>(state.month)}, day{1}};
        auto offset = weekday{sys_days{first}}.iso_encoding() - 1;
        auto last = year_month_day_last{first.year(), month_day_last{first.month()}};
        unsigned count = static_cast<unsigned>(last.day());
        auto week_count = (offset + count + 6) / 7;
        float cell_height = bounds.height < 500 ? 32 : 42;
        for (unsigned d = 1; d <= count; ++d) {
            auto index = offset + d - 1;
            ui::Rect cell{x + (index % 7) * cell_width, y + (index / 7) * cell_height,
                          cell_width - 3, cell_height - 3};
            auto date = date_string(state.year, state.month, static_cast<int>(d));
            std::size_t task_count = 0;
            for (const auto* entry : ordered)
                if (entry->task.target == date && accepts(*entry, state.filter))
                    ++task_count;
            std::string label = std::to_string(d);
            button(
                cell, label,
                [&state, date, header_height, pane_height = bounds.height] {
                    state.selected_date = date;
                    // Reveal the first task after choosing a day, including in
                    // short scratch windows where the month occupies the pane.
                    state.scroll =
                        std::max(0.F, header_height + row_height + row_gap - pane_height);
                },
                state.selected_date == date);
            if (task_count)
                r.draw_text(std::to_string(task_count), cell.right() - 15, cell.bottom() - 13, 9,
                            palette.accent, 14);
            state.days.push_back({cell.intersect(bounds), date});
            if (!state.drag_id.empty() && cell.contains(state.drag_x, state.drag_y))
                r.draw_box(cell, {.fill = ui::Color{0, 0, 0, 0},
                                  .radius = ui::Corners::all(4),
                                  .border_width = 2,
                                  .border = palette.accent});
        }
        y += week_count * cell_height + 4;
        button(
            {x, y, 80, 28}, "All dates",
            [&state] {
                state.selected_date.clear();
                state.scroll = 0;
            },
            state.selected_date.empty());
        r.draw_text(
            state.selected_date.empty() ? "Drag a task grip onto a day" : state.selected_date,
            x + 88, y + 7, 12, palette.muted, bounds.width - 92);
        y += 36;
    }

    r.draw_text("Priority order · drag the grip to reorder", x + 2, y, 12, palette.muted,
                bounds.width - 4);
    y += 24;
    state.list_bounds =
        ui::Rect{x, y, bounds.width, std::max(0.F, bounds.bottom() - y)}.intersect(bounds);
    auto scroll_bounds = state.scroll_entire ? bounds : state.list_bounds;
    auto draw_scrollbar = [&] {
        if (state.max_scroll <= 0 || scroll_bounds.empty())
            return;
        float thumb_height =
            std::max(16.F, scroll_bounds.height * scroll_bounds.height / full_height);
        float thumb_y = scroll_bounds.y +
                        (scroll_bounds.height - thumb_height) * state.scroll / state.max_scroll;
        r.fill_rect({bounds.right() - 3, thumb_y, 3, thumb_height}, palette.muted);
    };
    if (state.list_bounds.empty()) {
        draw_scrollbar();
        r.pop_clip();
        return;
    }
    r.push_clip(state.list_bounds);
    if (visible.empty())
        r.draw_text("No tasks in this view", x + 8, y + 18, 14, palette.muted, bounds.width - 16);

    // Do not register off-screen button rectangles: application's hit dispatch
    // and accessibility tree must agree with the clipped drawing.
    auto row_button = [&](ui::Rect rect, std::string label, std::function<void()> action,
                          bool selected = false, std::string semantic_name = {},
                          bool checkbox = false) {
        if (rect.y >= state.list_bounds.y && rect.bottom() <= state.list_bounds.bottom()) {
            auto* frame = ui::AccessibleFrame::current();
            const auto first_node = frame ? frame->nodes.size() : 0;
            button(rect, std::move(label), std::move(action), selected);
            if (frame && !semantic_name.empty())
                for (auto index = first_node; index < frame->nodes.size(); ++index) {
                    auto& node = frame->nodes[index];
                    if (node.role != rummage::core::AccessibleRole::button)
                        continue;
                    node.name = semantic_name;
                    if (checkbox) {
                        node.role = rummage::core::AccessibleRole::check_box;
                        node.checkable = true;
                        node.checked = selected;
                    }
                    break;
                }
        }
    };
    float row_y = y - (state.scroll_entire ? 0.F : state.scroll);
    for (std::size_t index = 0; index < visible.size(); ++index) {
        const auto& entry = *visible[index];
        const auto& task = entry.task;
        ui::Rect row{x, row_y, bounds.width - 5, row_height};
        row_y += row_height + row_gap;
        if (row.intersect(state.list_bounds).empty())
            continue;
        auto id = task.id;
        auto next_id = index + 1 < visible.size() ? visible[index + 1]->task.id : std::string{};
        ui::Rect grip{row.x + 2, row.y + 4, 24, 28};
        state.rows.push_back(
            {row.intersect(state.list_bounds), grip.intersect(state.list_bounds), id, next_id});
        r.draw_box(row, {.fill = palette.panel, .radius = ui::Corners::all(4)});
        std::string accessible_name = "Open task: " + task.title + " · " + entry.note_title;
        if (task.target)
            accessible_name += " · " + *task.target;
        if (entry.blocked && !task.done)
            accessible_name += " · Blocked by prerequisites";
        for (const auto& warning : entry.warnings)
            accessible_name += " · " + warning;
        // Register the row first so checkbox/pencil hit targets take precedence
        // in the application's reverse-order button dispatch. The grip is
        // handled separately by task_view_pointer, before button dispatch.
        row_button(
            row, "",
            [emit, id, note_id = entry.note_id] {
                emit({TaskViewActionKind::SelectSource, id, note_id});
            },
            state.drag_id == id, accessible_name);
        r.draw_text("≡", grip.x + 4, grip.y + 4, 18, palette.muted, 20);
        row_button(
            {row.x + 28, row.y + 4, 28, 28}, "",
            [emit, id] { emit({TaskViewActionKind::ToggleDone, id, {}}); }, task.done,
            "Completed: " + task.title, true);
        r.draw_box({row.x + 35, row.y + 11, 14, 14},
                   {.fill = ui::Color::rgba(0),
                    .radius = ui::Corners::all(2),
                    .border_width = 1,
                    .border = task.done ? palette.accent : palette.muted});
        if (task.done)
            draw_icon(r, {row.x + 35, row.y + 11, 14, 14}, Icon::check, palette.accent,
                      palette.icon_style);
        const ui::Rect edit{row.right() - 32, row.y + 4, 28, 28};
        row_button(
            edit, "", [emit, id] { emit({TaskViewActionKind::Edit, id, {}}); }, false,
            "Edit task: " + task.title);
        draw_icon(r, {edit.x + 5, edit.y + 5, 18, 18}, Icon::rename, palette.muted,
                  palette.icon_style);
        const bool issue = !entry.warnings.empty();
        const bool blocked = entry.blocked && !task.done;
        float right = edit.x - 8;
        if (issue || blocked) {
            if (issue)
                r.draw_text("!", right - 12, row.y + 10, 12, palette.error, 12);
            else {
                icon_detail::Painter lock{r, {right - 14, row.y + 11, 14, 14}, palette.muted};
                lock.box(5, 11, 14, 10, 2);
                lock.arc(12, 11, 5, icon_detail::Painter::pi, icon_detail::Painter::pi);
                lock.line(12, 15, 12, 18);
            }
        }
        if (row.width >= 560 || issue || blocked)
            right -= 20;
        if (task.target) {
            r.draw_text(*task.target, right - 76, row.y + 11, 11, palette.muted, 76);
        }
        if (row.width >= 560 || task.target)
            right -= 86;
        if (row.width >= 560 && !entry.note_title.empty()) {
            r.draw_text(entry.note_title, right - 140, row.y + 10, 12, palette.muted, 130);
            right -= 150;
        }
        r.draw_text(task.title, row.x + 64, row.y + 9, 14, task.done ? palette.muted : palette.text,
                    std::max(12.F, right - row.x - 64));
        if (!state.drag_id.empty() && state.drag_id != id &&
            row.contains(state.drag_x, state.drag_y)) {
            float line_y = state.drag_y < row.y + row.height / 2 ? row.y : row.bottom();
            r.fill_rect({row.x, line_y, row.width, 2}, palette.accent);
        }
    }
    r.pop_clip();
    draw_scrollbar();
    r.pop_clip();
}

bool task_view_pointer(TaskViewState& state, const ui::PointerEvent& event,
                       const TaskViewEmit& emit) {
    using Kind = ui::PointerEvent::Kind;
    if (!state.drag_id.empty()) {
        if (event.kind == Kind::motion) {
            state.drag_x = event.x;
            state.drag_y = event.y;
            return true;
        }
        if (event.kind == Kind::release && event.button == ui::PointerButton::left) {
            auto id = std::move(state.drag_id);
            state.drag_id.clear();
            for (const auto& day : state.days)
                if (day.rect.contains(event.x, event.y)) {
                    emit({TaskViewActionKind::SetTarget, id, day.date});
                    return true;
                }
            for (const auto& row : state.rows)
                if (row.rect.contains(event.x, event.y)) {
                    if (row.id != id) {
                        auto before =
                            event.y < row.rect.y + row.rect.height / 2 ? row.id : row.next_id;
                        if (before != id)
                            emit({TaskViewActionKind::Reorder, id, before});
                    }
                    return true;
                }
            if (state.list_bounds.contains(event.x, event.y) && !state.rows.empty() &&
                event.y >= state.rows.back().rect.bottom() && state.scroll >= state.max_scroll)
                emit({TaskViewActionKind::Reorder, id, {}});
            return true;
        }
        if (event.kind == Kind::press)
            return true;
    }
    if (event.kind == Kind::press && event.button == ui::PointerButton::left)
        for (const auto& row : state.rows)
            if (row.grip.contains(event.x, event.y)) {
                state.drag_id = row.id;
                state.drag_x = event.x;
                state.drag_y = event.y;
                return true;
            }
    if (event.kind == Kind::scroll &&
        (state.scroll_entire ? state.bounds : state.list_bounds).contains(event.x, event.y)) {
        state.scroll = std::clamp(state.scroll + event.scroll_y, 0.F, state.max_scroll);
        return true;
    }
    return false;
}
}  // namespace notaker
