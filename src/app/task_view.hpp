#pragma once

#include <notaker/tasks.hpp>

#include "editor/editor.hpp"

namespace notaker {
struct TaskViewEntry {
    Task task;
    std::string note_id, note_title;
    bool blocked{};
    std::vector<std::string> warnings;
};

enum class TaskViewFilter { all, active, completed, blocked, undated };
enum class TaskViewActionKind { ToggleDone, SelectSource, Edit, Reorder, SetTarget };

struct TaskViewAction {
    TaskViewActionKind kind;
    std::string task_id;
    // Reorder: insert before this ID (empty = end). SetTarget: ISO date (empty = clear).
    // SelectSource: source note ID, so duplicate task IDs remain navigable.
    std::string value;
};

using TaskViewEmit = std::function<void(TaskViewAction)>;
using TaskViewButton =
    std::function<void(ui::Rect, std::string, std::function<void()>, bool selected)>;

struct TaskViewState {
    bool calendar{};
    TaskViewFilter filter{TaskViewFilter::active};
    std::string selected_date, expanded_id;
    int year{}, month{};  // Zero initializes to the current local month.
    float scroll{};

    // Frame-local interaction geometry. Owned by the view, never persisted.
    struct Row {
        ui::Rect rect, grip;
        std::string id, next_id;
    };

    struct Day {
        ui::Rect rect;
        std::string date;
    };

    std::vector<Row> rows;
    std::vector<Day> days;
    ui::Rect bounds, list_bounds;
    bool scroll_entire{};  // Calendar and panes too short for a fixed toolbar.
    float max_scroll{};
    std::string drag_id;
    float drag_x{}, drag_y{};
};

// Buttons are registered through the application's accessible button helper.
// Repaint after any registered callback or a consumed pointer event. Entries may
// be discarded after drawing: callbacks retain IDs and values, never references.
void draw_task_view(TaskViewState&, const std::vector<TaskViewEntry>&, ui::Rect, ui::Renderer&,
                    const Palette&, const TaskViewButton&, const TaskViewEmit&);

// Route before normal button dispatch. Also route release events outside the pane
// while drag_id is nonempty. A grip drag reorders rows or assigns a calendar day.
bool task_view_pointer(TaskViewState&, const ui::PointerEvent&, const TaskViewEmit&);
}  // namespace notaker
