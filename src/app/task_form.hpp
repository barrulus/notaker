#pragma once

#include "task_view.hpp"

namespace notaker {
enum class TaskFormAction { EditTitle, EditDate, Save, Cancel };
using TaskFormEmit = std::function<void(TaskFormAction)>;

struct TaskFormFields {
    std::shared_ptr<Document> description;
    std::unique_ptr<Editor> description_editor;
    bool description_focused{}, dependencies_enabled{}, dependencies_open{};
    float scroll{}, dependency_scroll{}, max_scroll{}, dependency_max_scroll{};
    ui::Rect bounds{}, body_rect{}, description_rect{}, picker_rect{};
    bool date_open{};
    std::string date_focus;
    float date_scroll{}, date_max_scroll{};
    bool reveal_date{};
};

std::string task_today();
void open_task_date_picker(TaskFormFields&, const Task&);
bool task_date_key(TaskFormFields&, Task&, const ui::KeyEvent&);
void initialize_task_form_fields(TaskFormFields&, const Task&);
// Enables description editing and reveals its first lines in a short dialog.
void focus_task_description(TaskFormFields&);
void draw_task_form_fields(TaskFormFields&, Task&, const std::vector<TaskViewEntry>&, bool existing,
                           const std::string& error, ui::Renderer&, const Palette&, float width,
                           float height, const TaskViewButton&, const TaskFormEmit&);
// Route editor drag motion/release before buttons, otherwise route after buttons.
// The dialog owner handles keys, clipboard, IME, Save/Cancel and source persistence.
bool task_form_pointer(TaskFormFields&, const ui::PointerEvent&);
}  // namespace notaker
