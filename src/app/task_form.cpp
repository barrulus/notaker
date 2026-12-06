#include "task_form.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <set>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "controls.hpp"
#include "icons.hpp"

namespace notaker {
namespace {
constexpr float description_top = 64.F;
using namespace std::chrono;

std::string date_string(year_month_day date) {
    char text[16];
    std::snprintf(text, sizeof(text), "%04d-%02u-%02u", int(date.year()), unsigned(date.month()),
                  unsigned(date.day()));
    return text;
}

year_month_day calendar_date(const std::string& value) {
    return year{std::stoi(value.substr(0, 4))} / unsigned(std::stoi(value.substr(5, 2))) /
           unsigned(std::stoi(value.substr(8, 2)));
}

void move_date_month(TaskFormFields& fields, int delta) {
    const auto current = calendar_date(fields.date_focus);
    const auto next = current.year() / current.month() + months{delta};
    if (int(next.year()) < 1 || int(next.year()) > 9999)
        return;
    const auto last = year_month_day_last{next.year(), month_day_last{next.month()}};
    fields.date_focus = date_string(next / std::min(current.day(), last.day()));
    fields.reveal_date = true;
}

void blur_description(TaskFormFields& fields) {
    fields.description_focused = false;
    if (!fields.description_editor)
        return;
    fields.description_editor->focused = false;
    if (fields.description_editor->composing())
        fields.description_editor->key({.text = {}, .input_edit = ui::TextInputEdit{}});
}

void checkbox_semantics(const std::string& name, bool checked) {
    if (auto* frame = ui::AccessibleFrame::current())
        for (auto it = frame->nodes.rbegin(); it != frame->nodes.rend(); ++it)
            if (it->role == rummage::core::AccessibleRole::button) {
                it->name = name;
                it->role = rummage::core::AccessibleRole::check_box;
                it->checkable = true;
                it->checked = checked;
                break;
            }
}

void draw_date_picker(TaskFormFields& fields, Task& task, ui::Renderer& renderer,
                      const Palette& palette, float width, float height,
                      const TaskViewButton& draw_button) {
    const auto focus = calendar_date(fields.date_focus);
    const auto first = focus.year() / focus.month() / 1;
    const auto offset = weekday{sys_days{first}}.iso_encoding() - 1;
    const auto count =
        unsigned(year_month_day_last{focus.year(), month_day_last{focus.month()}}.day());
    const auto weeks = (offset + count + 6) / 7;
    const float bw = std::min(400.F, width - 24), bh = std::min(144.F + weeks * 32, height - 24);
    const ui::Rect box{(width - bw) / 2, (height - bh) / 2, bw, bh};
    fields.bounds = box;
    fields.body_rect = {box.x + 12, box.y + 92, bw - 24, std::max(1.F, bh - 144)};
    fields.date_max_scroll = std::max(0.F, weeks * 32.F - fields.body_rect.height);
    if (fields.reveal_date) {
        const auto row = (offset + unsigned(focus.day()) - 1) / 7;
        const float top = row * 32.F;
        if (top < fields.date_scroll)
            fields.date_scroll = top;
        else if (top + 30 > fields.date_scroll + fields.body_rect.height)
            fields.date_scroll = top + 30 - fields.body_rect.height;
        fields.reveal_date = false;
    }
    fields.date_scroll = std::clamp(fields.date_scroll, 0.F, fields.date_max_scroll);
    renderer.draw_box(box, {.fill = palette.panel,
                            .radius = ui::Corners::all(10),
                            .border_width = 1,
                            .border = palette.accent});
    if (auto* frame = ui::AccessibleFrame::current())
        frame->dialog("Target date", box);
    renderer.draw_text("Target date", box.x + 16, box.y + 10, 19, palette.accent, bw - 32);
    auto button = [&](ui::Rect rect, const std::string& label, const std::string& name,
                      std::function<void()> action, bool selected = false) {
        draw_button(rect, label, std::move(action), selected);
        if (auto* frame = ui::AccessibleFrame::current())
            for (auto it = frame->nodes.rbegin(); it != frame->nodes.rend(); ++it)
                if (it->role == rummage::core::AccessibleRole::button) {
                    it->name = name;
                    break;
                }
    };
    button({box.x + 12, box.y + 40, 30, 28}, "<", "Previous month",
           [&fields] { move_date_month(fields, -1); });
    button({box.right() - 42, box.y + 40, 30, 28}, ">", "Next month",
           [&fields] { move_date_month(fields, 1); });
    constexpr std::array names{"January",   "February", "March",    "April",
                               "May",       "June",     "July",     "August",
                               "September", "October",  "November", "December"};
    renderer.draw_text(
        std::string(names[unsigned(focus.month()) - 1]) + " " + std::to_string(int(focus.year())),
        box.x + 52, box.y + 46, 14, palette.text, bw - 104);
    const auto body = fields.body_rect;
    const float cell = body.width / 7;
    constexpr std::array weekdays{"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    for (unsigned i = 0; i < weekdays.size(); ++i)
        renderer.draw_text(weekdays[i], body.x + i * cell + 7, box.y + 75, 11, palette.muted, cell);
    const auto today = task_today();
    renderer.push_clip(body);
    for (unsigned day = 1; day <= count; ++day) {
        const auto position = offset + day - 1;
        const auto date = date_string(focus.year() / focus.month() / day);
        const ui::Rect rect{body.x + (position % 7) * cell,
                            body.y + (position / 7) * 32 - fields.date_scroll, cell - 3, 30};
        if (rect.intersect(body).empty())
            continue;
        if (rect.y >= body.y && rect.bottom() <= body.bottom())
            button(
                rect, std::to_string(day), "Choose date: " + date,
                [&fields, &task, date] {
                    task.target = date;
                    fields.date_open = false;
                },
                task.target == date);
        else {
            draw_glass_control(renderer, rect, palette, task.target == date);
            renderer.draw_text(std::to_string(day), rect.x + 10, rect.y + 7, 12, palette.text,
                               rect.width - 12);
        }
        if (date == fields.date_focus || date == today)
            renderer.draw_box(
                rect, {.fill = ui::Color::rgba(0),
                       .radius = ui::Corners::all(6),
                       .border_width = date == fields.date_focus ? 2.F : 1.F,
                       .border = date == fields.date_focus ? palette.accent : palette.muted});
    }
    renderer.pop_clip();
    const float footer_width = (bw - 32) / 3;
    button({box.x + 12, box.bottom() - 38, footer_width, 28}, "Today", "Use today",
           [&fields, &task] {
               task.target = task_today();
               fields.date_open = false;
           });
    button({box.x + 16 + footer_width, box.bottom() - 38, footer_width, 28}, "No date",
           "Clear target date", [&fields, &task] {
               task.target.reset();
               fields.date_open = false;
           });
    button({box.x + 20 + 2 * footer_width, box.bottom() - 38, footer_width, 28}, "Cancel",
           "Cancel date selection", [&fields] { fields.date_open = false; });
}
}  // namespace

std::string task_today() {
    const auto now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    return date_string(year{local.tm_year + 1900} / unsigned(local.tm_mon + 1) /
                       unsigned(local.tm_mday));
}

void open_task_date_picker(TaskFormFields& fields, const Task& task) {
    blur_description(fields);
    fields.date_focus = task.target.value_or(task_today());
    fields.date_scroll = 0;
    fields.reveal_date = true;
    fields.date_open = true;
}

bool task_date_key(TaskFormFields& fields, Task& task, const ui::KeyEvent& event) {
    if (!fields.date_open)
        return false;
    const auto key = event.keysym;
    if (key == XKB_KEY_Escape)
        fields.date_open = false;
    else if (key == XKB_KEY_Return || key == XKB_KEY_KP_Enter || key == XKB_KEY_space) {
        task.target = fields.date_focus;
        fields.date_open = false;
    } else if (key == XKB_KEY_Delete || key == XKB_KEY_BackSpace) {
        task.target.reset();
        fields.date_open = false;
    } else if (key == XKB_KEY_Home) {
        fields.date_focus = task_today();
        fields.reveal_date = true;
    } else if (key == XKB_KEY_Page_Up || key == XKB_KEY_Page_Down)
        move_date_month(fields, key == XKB_KEY_Page_Up ? -1 : 1);
    else if (key == XKB_KEY_Left || key == XKB_KEY_Right || key == XKB_KEY_Up ||
             key == XKB_KEY_Down) {
        const int delta = key == XKB_KEY_Left    ? -1
                          : key == XKB_KEY_Right ? 1
                          : key == XKB_KEY_Up    ? -7
                                                 : 7;
        const year_month_day next{sys_days{calendar_date(fields.date_focus)} + days{delta}};
        if (int(next.year()) >= 1 && int(next.year()) <= 9999) {
            fields.date_focus = date_string(next);
            fields.reveal_date = true;
        }
    }
    return true;
}

void initialize_task_form_fields(TaskFormFields& fields, const Task& task) {
    fields.description = std::make_shared<Document>(task.description);
    fields.description_editor = std::make_unique<Editor>(fields.description);
    fields.description_editor->font_size = 13;
    fields.description_editor->focused = false;
    fields.description_focused = false;
    fields.dependencies_enabled = !task.depends_on.empty();
    fields.dependencies_open = false;
    fields.date_open = false;
    fields.scroll = fields.dependency_scroll = 0;
}

void focus_task_description(TaskFormFields& fields) {
    fields.description_focused = true;
    if (fields.description_editor)
        fields.description_editor->focused = true;
    if (fields.body_rect.height > 0 &&
        (description_top < fields.scroll ||
         description_top + 32 > fields.scroll + fields.body_rect.height))
        fields.scroll = std::clamp(description_top, 0.F, fields.max_scroll);
}

void draw_task_form_fields(TaskFormFields& fields, Task& task,
                           const std::vector<TaskViewEntry>& entries, bool existing,
                           const std::string& error, ui::Renderer& renderer, const Palette& palette,
                           float width, float height, const TaskViewButton& draw_button,
                           const TaskFormEmit& emit) {
    if (fields.date_open) {
        draw_date_picker(fields, task, renderer, palette, width, height, draw_button);
        return;
    }
    std::vector<TaskViewEntry> choices;
    std::set<std::string> ids;
    for (const auto& entry : entries)
        if (entry.task.id != task.id && ids.insert(entry.task.id).second)
            choices.push_back(entry);
    for (const auto& id : task.depends_on)
        if (ids.insert(id).second)
            choices.push_back({Task{id, "Missing: " + id, false, {}, {}, 0}, "", "", false, {}});
    std::sort(choices.begin(), choices.end(), [](const auto& a, const auto& b) {
        return a.task.title != b.task.title ? a.task.title < b.task.title
                                            : a.note_title < b.note_title;
    });
    const float description_height = std::clamp(height - 260.F, 48.F, 128.F);
    const float date_top = description_top + description_height + 12;
    const float dependencies_top = date_top + 42;
    const float dropdown_top = dependencies_top + 38;
    const float picker_top = dropdown_top + 38;
    const float picker_height = std::min(120.F, std::max(30.F, choices.size() * 30.F));
    const float content_height = !fields.dependencies_enabled ? dependencies_top + 30
                                 : !fields.dependencies_open  ? dropdown_top + 30
                                                              : picker_top + picker_height + 2;
    const float bw = std::min(600.F, width - 24), bh = std::min(content_height + 112, height - 32);
    const ui::Rect box{(width - bw) / 2, (height - bh) / 2, bw, bh};
    fields.bounds = box;
    fields.body_rect = {box.x + 8, box.y + 44, bw - 16, std::max(1.F, bh - 112)};
    fields.max_scroll = std::max(0.F, content_height - fields.body_rect.height);
    fields.scroll = std::clamp(fields.scroll, 0.F, fields.max_scroll);
    fields.picker_rect = {};
    renderer.draw_box(box, {.fill = palette.panel,
                            .radius = ui::Corners::all(10),
                            .border_width = 1,
                            .border = palette.accent});
    if (auto* frame = ui::AccessibleFrame::current())
        frame->dialog(existing ? "Edit task" : "New task", box);
    renderer.draw_text(existing ? "Edit task" : "New task", box.x + 16, box.y + 12, 19,
                       palette.accent, bw - 112);

    auto icon_button = [&](ui::Rect rect, Icon icon, const std::string& name,
                           std::function<void()> action) {
        draw_button(rect, "", std::move(action), false);
        draw_icon(renderer, {rect.x + 6, rect.y + 5, 18, 18}, icon, palette.muted,
                  palette.icon_style);
        if (auto* frame = ui::AccessibleFrame::current())
            if (!frame->nodes.empty())
                frame->nodes.back().name = name;
    };
    if (fields.max_scroll > 0) {
        icon_button({box.right() - 84, box.y + 8, 30, 28}, Icon::chevron_up, "Scroll task form up",
                    [&fields] { fields.scroll -= 12; });
        icon_button({box.right() - 46, box.y + 8, 30, 28}, Icon::chevron_down,
                    "Scroll task form down", [&fields] { fields.scroll += 12; });
    }

    const auto body = fields.body_rect;
    const float left = box.x + 16, field_width = bw - 32, top = body.y - fields.scroll;
    renderer.push_clip(body);
    auto button = [&](float y, float h, std::string label, std::function<void()> action,
                      bool selected = false) {
        ui::Rect rect{left, top + y, field_width, h};
        if (rect.y >= body.y && rect.bottom() <= body.bottom()) {
            draw_button(rect, std::move(label), std::move(action), selected);
            return true;
        }
        if (!rect.intersect(body).empty()) {
            draw_glass_control(renderer, rect, palette, selected);
            renderer.draw_text(label, rect.x + 10, rect.y + 7, 12, palette.text, rect.width - 20);
        }
        return false;
    };
    auto checkbox = [&](ui::Rect rect, ui::Rect visible, const std::string& label,
                        const std::string& accessible_name, bool checked,
                        std::function<void()> action) {
        if (rect.intersect(visible).empty())
            return;
        if (rect.y >= visible.y && rect.bottom() <= visible.bottom()) {
            draw_button(rect, "", std::move(action), checked);
            checkbox_semantics(accessible_name, checked);
        } else {
            draw_glass_control(renderer, rect, palette, checked);
        }
        const ui::Rect square{rect.x + 10, rect.y + (rect.height - 16) / 2, 16, 16};
        renderer.draw_box(square, {.fill = palette.background,
                                   .radius = ui::Corners::all(2),
                                   .border_width = 1,
                                   .border = checked ? palette.accent : palette.muted});
        if (checked)
            draw_icon(renderer, {square.x + 1, square.y + 1, 14, 14}, Icon::check, palette.accent,
                      palette.icon_style);
        renderer.draw_text(label, rect.x + 36, rect.y + 7, 12, palette.text, rect.width - 46);
    };
    button(0, 32, "Title: " + (task.title.empty() ? "Enter a title…" : task.title),
           [emit] { emit(TaskFormAction::EditTitle); });
    renderer.draw_text("Description · Markdown", left, top + 44, 12, palette.muted, field_width);
    fields.description_rect = {left, top + description_top, field_width, description_height};
    const auto visible_description = fields.description_rect.intersect(body);
    if (!visible_description.empty()) {
        renderer.draw_box(fields.description_rect,
                          {.fill = palette.background,
                           .radius = ui::Corners::all(6),
                           .border_width = 1,
                           .border = fields.description_focused ? palette.accent : palette.raised});
        fields.description_editor->focused = fields.description_focused;
        fields.description_editor->draw(renderer, fields.description_rect, palette);
        if (fields.description->size() == 0 && !fields.description_focused)
            renderer.draw_text("Add notes, context or a checklist…", left + 58,
                               fields.description_rect.y + 8, 13, palette.muted, field_width - 70);
        if (auto* frame = ui::AccessibleFrame::current())
            for (auto it = frame->nodes.rbegin(); it != frame->nodes.rend(); ++it)
                if (it->id == "document") {
                    it->id = "task-description";
                    it->name = "Task description";
                    it->bounds = ui::AccessibleFrame::bounds(visible_description);
                    break;
                }
    }
    button(date_top, 30, "Target: " + task.target.value_or("None") + " · choose date",
           [emit] { emit(TaskFormAction::EditDate); });
    checkbox({left, top + dependencies_top, field_width, 28}, body, "Has prerequisites",
             "Has prerequisites", fields.dependencies_enabled, [&fields, &task] {
                 fields.dependencies_enabled = !fields.dependencies_enabled;
                 fields.dependencies_open = false;
                 blur_description(fields);
                 fields.dependency_scroll = 0;
                 if (!fields.dependencies_enabled)
                     task.depends_on.clear();
             });
    if (fields.dependencies_enabled) {
        const auto count = task.depends_on.size();
        if (button(dropdown_top, 28, std::to_string(count) + " selected · choose prerequisites",
                   [&fields] {
                       fields.dependencies_open = !fields.dependencies_open;
                       blur_description(fields);
                   }))
            draw_icon(renderer, {left + field_width - 27, top + dropdown_top + 5, 18, 18},
                      fields.dependencies_open ? Icon::chevron_up : Icon::chevron_down,
                      palette.muted, palette.icon_style);
        if (fields.dependencies_open) {
            const ui::Rect picker{left, top + picker_top, field_width, picker_height};
            fields.picker_rect = picker.intersect(body);
            fields.dependency_max_scroll = std::max(0.F, choices.size() * 30.F - picker_height);
            fields.dependency_scroll =
                std::clamp(fields.dependency_scroll, 0.F, fields.dependency_max_scroll);
            renderer.fill_rect(picker, palette.background);
            renderer.push_clip(picker);
            for (std::size_t i = 0; i < choices.size(); ++i) {
                const auto& choice = choices[i];
                const auto id = choice.task.id;
                const bool selected = std::find(task.depends_on.begin(), task.depends_on.end(),
                                                id) != task.depends_on.end();
                const ui::Rect row{left + 3, picker.y + i * 30.F - fields.dependency_scroll,
                                   field_width - 6, 28};
                const std::string label = choice.task.title + " · " + choice.note_title;
                checkbox(row, fields.picker_rect, label, "Prerequisite: " + label, selected,
                         [&task, id] {
                             auto found =
                                 std::find(task.depends_on.begin(), task.depends_on.end(), id);
                             if (found == task.depends_on.end())
                                 task.depends_on.push_back(id);
                             else
                                 task.depends_on.erase(found);
                         });
            }
            if (choices.empty())
                renderer.draw_text("No other tasks yet.", left + 10, picker.y + 8, 12,
                                   palette.muted, field_width - 20);
            if (fields.dependency_max_scroll > 0)
                renderer.fill_rect(
                    {picker.right() - 3,
                     picker.y + fields.dependency_scroll /
                                    (fields.dependency_max_scroll + picker.height) * picker.height,
                     2,
                     picker.height * picker.height /
                         (fields.dependency_max_scroll + picker.height)},
                    palette.muted);
            renderer.pop_clip();
        }
    }
    renderer.pop_clip();
    renderer.draw_text(error.empty() ? "Ctrl+Enter: save · Escape: cancel" : error, left,
                       box.bottom() - 59, 12, error.empty() ? palette.muted : palette.error,
                       field_width);
    draw_button(
        {left, box.bottom() - 38, 110, 28}, existing ? "Save task" : "Create task",
        [emit] { emit(TaskFormAction::Save); }, false);
    draw_button(
        {box.right() - 98, box.bottom() - 38, 82, 28}, "Cancel",
        [emit] { emit(TaskFormAction::Cancel); }, false);
}

bool task_form_pointer(TaskFormFields& fields, const ui::PointerEvent& event) {
    if (fields.date_open) {
        if (event.kind == ui::PointerEvent::Kind::scroll) {
            fields.date_scroll =
                std::clamp(fields.date_scroll + event.scroll_y, 0.F, fields.date_max_scroll);
            return true;
        }
        return false;
    }
    auto& editor = *fields.description_editor;
    const auto visible = fields.description_rect.intersect(fields.body_rect);
    if (editor.dragging() && (event.kind == ui::PointerEvent::Kind::motion ||
                              event.kind == ui::PointerEvent::Kind::release)) {
        editor.pointer(event);
        return true;
    }
    if (event.kind == ui::PointerEvent::Kind::scroll) {
        if (fields.picker_rect.contains(event.x, event.y)) {
            fields.dependency_scroll = std::clamp(fields.dependency_scroll + event.scroll_y, 0.F,
                                                  fields.dependency_max_scroll);
            return true;
        }
        if (visible.contains(event.x, event.y) && fields.description_focused &&
            visible.height >= fields.description_rect.height - 1) {
            editor.pointer(event);
            return true;
        }
        fields.scroll = std::clamp(fields.scroll + event.scroll_y, 0.F, fields.max_scroll);
        return true;
    }
    if (event.kind == ui::PointerEvent::Kind::press && event.button == ui::PointerButton::left) {
        fields.description_focused = visible.contains(event.x, event.y);
        editor.focused = fields.description_focused;
        if (!fields.description_focused && editor.composing())
            editor.key({.text = {}, .input_edit = ui::TextInputEdit{}});
        if (fields.description_focused) {
            editor.pointer(event);
            return true;
        }
    }
    return false;
}
}  // namespace notaker
