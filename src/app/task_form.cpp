#include "task_form.hpp"

#include <algorithm>
#include <set>

#include "icons.hpp"

namespace notaker {
namespace {
constexpr float description_top = 64.F;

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
}  // namespace

void initialize_task_form_fields(TaskFormFields& fields, const Task& task) {
    fields.description = std::make_shared<Document>(task.description);
    fields.description_editor = std::make_unique<Editor>(fields.description);
    fields.description_editor->font_size = 13;
    fields.description_editor->focused = false;
    fields.description_focused = false;
    fields.dependencies_enabled = !task.depends_on.empty();
    fields.dependencies_open = false;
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
        draw_icon(renderer, {rect.x + 6, rect.y + 5, 18, 18}, icon, palette.muted);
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
            renderer.draw_box(rect, {.fill = selected ? palette.selection : palette.raised,
                                     .radius = ui::Corners::all(6)});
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
            renderer.draw_box(rect, {.fill = checked ? palette.selection : palette.raised,
                                     .radius = ui::Corners::all(6)});
        }
        const ui::Rect square{rect.x + 10, rect.y + (rect.height - 16) / 2, 16, 16};
        renderer.draw_box(square, {.fill = palette.background,
                                   .radius = ui::Corners::all(2),
                                   .border_width = 1,
                                   .border = checked ? palette.accent : palette.muted});
        if (checked)
            draw_icon(renderer, {square.x + 1, square.y + 1, 14, 14}, Icon::check, palette.accent);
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
    button(date_top, 30, "Target: " + task.target.value_or("None") + " · edit date",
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
                      palette.muted);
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
