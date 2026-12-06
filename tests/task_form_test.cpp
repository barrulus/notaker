#include "app/task_form.hpp"

#include <GLES3/gl3.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <rummage/ui/offscreen.hpp>
#include <set>
#include <stdexcept>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace notaker;
namespace fs = std::filesystem;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Button {
    ui::Rect rect;
    std::string label;
    std::function<void()> action;
};

struct Harness {
    ui::Offscreen context{800, 800};
    ui::FontSystem fonts;
    ui::Renderer renderer{fonts};
    Palette palette;
    Task task{"release", "Prepare release", false, "2027-01-02", {}, 1000};
    TaskFormFields fields;
    std::vector<TaskViewEntry> choices{
        {{"scope", "Agree scope", false, {}, {}, 1}, "planning", "Planning", false, {}},
        {{"review", "Review changes", false, {}, {}, 2}, "review-note", "Review", false, {}},
    };
    std::vector<Button> buttons;
    std::vector<rummage::core::AccessibleNode> nodes;
    std::vector<TaskFormAction> actions;
    std::string error;
    int width{800}, height{700};

    Harness() {
        task.description = "Release notes and context.\n\n- [ ] Check the package";
        initialize_task_form_fields(fields, task);
    }

    void draw() {
        buttons.clear();
        ui::AccessibleFrame frame;
        renderer.begin_frame(width, height, 1, palette.background);
        draw_task_form_fields(
            fields, task, choices, false, error, renderer, palette, width, height,
            [&](ui::Rect rect, std::string label, std::function<void()> action, bool selected) {
                require(
                    rect.x >= 0 && rect.y >= 0 && rect.right() <= width && rect.bottom() <= height,
                    "Task form control must stay on screen");
                rummage::core::AccessibleNode node;
                node.id = "button-" + std::to_string(buttons.size());
                node.name = label;
                node.role = rummage::core::AccessibleRole::button;
                node.selected = selected;
                node.perform = [action](const auto& edit) {
                    if (edit.kind != rummage::core::AccessibleEdit::Kind::activate)
                        return false;
                    action();
                    return true;
                };
                renderer.accessible(std::move(node), rect);
                renderer.draw_box(rect, {.fill = selected ? palette.selection : palette.raised,
                                         .radius = ui::Corners::all(6)});
                renderer.draw_text(label, rect.x + 10, rect.y + 7, 12, palette.text,
                                   rect.width - 20);
                buttons.push_back({rect, std::move(label), std::move(action)});
            },
            [this](TaskFormAction action) {
                if (action == TaskFormAction::EditDate)
                    open_task_date_picker(fields, task);
                else
                    actions.push_back(action);
            });
        renderer.end_frame();
        nodes = std::move(frame.nodes);
    }

    bool has(const std::string& text) const {
        return std::any_of(nodes.begin(), nodes.end(), [&](const auto& node) {
            return node.name.find(text) != std::string::npos;
        });
    }

    void click(const std::string& text) {
        auto found = std::find_if(nodes.begin(), nodes.end(), [&](const auto& node) {
            return node.name.find(text) != std::string::npos && bool(node.perform);
        });
        require(found != nodes.end(), "Missing task form control: " + text);
        auto action = found->perform;
        require(action({.kind = rummage::core::AccessibleEdit::Kind::activate, .text = {}}),
                "Task form control must accept accessible activation");
        draw();
    }

    void snapshot(const fs::path& path) {
        std::vector<unsigned char> pixels(width * height * 4);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        std::ofstream out(path, std::ios::binary);
        out << "P6\n" << width << ' ' << height << "\n255\n";
        for (int y = height - 1; y >= 0; --y)
            for (int x = 0; x < width; ++x)
                out.write(reinterpret_cast<const char*>(pixels.data() + (y * width + x) * 4), 3);
        require(bool(out), "Could not save task form screenshot");
    }
};
}  // namespace

int main(int argc, char** argv) {
    try {
        fs::path output;
        if (argc > 1) {
            output = argv[1];
            fs::create_directories(output);
        }
        Harness h;
        h.draw();
        require(h.fields.bounds.height < 410, "Default form must fit its useful content");
        require(h.fields.description_rect.height >= 120,
                "Form has a real multiline description area");
        require(h.fields.description->text() == h.task.description, "Existing description loads");
        require(!h.has("choose prerequisites") && !h.has("Agree scope"),
                "Prerequisite picker stays hidden until explicitly enabled");
        require(std::any_of(h.nodes.begin(), h.nodes.end(),
                            [](const auto& node) {
                                return node.name == "Has prerequisites" &&
                                       node.role == rummage::core::AccessibleRole::check_box &&
                                       node.checkable && !node.checked;
                            }),
                "Prerequisites starts as an unchecked checkbox");
        require(std::none_of(h.buttons.begin(), h.buttons.end(),
                             [](const auto& button) {
                                 return button.label.starts_with("[ ]") ||
                                        button.label.starts_with("[x]");
                             }),
                "Checkbox state must be drawn as vector controls, not bracket text");
        require(h.fields.max_scroll == 0, "Default desktop form does not need scroll arrows");
        require(std::none_of(h.nodes.begin(), h.nodes.end(),
                             [](const auto& n) {
                                 return n.name == "Scroll task form up" ||
                                        n.name == "Scroll task form down";
                             }),
                "Scroll icons appear only for overflow");
        require(std::any_of(h.nodes.begin(), h.nodes.end(),
                            [](const auto& n) {
                                return n.name == "Task description" &&
                                       n.role == rummage::core::AccessibleRole::entry;
                            }),
                "Description has its own accessible editable field");
        require(task_form_pointer(h.fields, {.kind = ui::PointerEvent::Kind::press,
                                             .x = h.fields.description_rect.x + 90,
                                             .y = h.fields.description_rect.y + 15,
                                             .button = ui::PointerButton::left}),
                "Description accepts pointer focus");
        task_form_pointer(h.fields, {.kind = ui::PointerEvent::Kind::release,
                                     .x = h.fields.description_rect.x + 90,
                                     .y = h.fields.description_rect.y + 15,
                                     .button = ui::PointerButton::left});
        require(h.fields.description_focused, "Clicking description focuses it");
        h.fields.description_editor->key(
            {.keysym = XKB_KEY_End, .text = {}, .modifiers = {.ctrl = true}});
        h.fields.description_editor->key({.keysym = XKB_KEY_Return, .text = {}});
        h.fields.description_editor->key({.text = "Extra details live here."});
        require(h.fields.description->text().ends_with("\nExtra details live here."),
                "Description supports multiline text entry");
        h.draw();
        if (!output.empty())
            h.snapshot(output / "task-form-description.ppm");

        h.fields.description_editor->key(
            {.text = {}, .input_edit = ui::TextInputEdit{.preedit = "draft"}});
        require(h.fields.description_editor->composing(), "Description accepts IME preedit");
        h.click("Has prerequisites");
        require(!h.fields.description_editor->composing(),
                "Accessible dependency action clears preedit when leaving description");
        require(h.fields.dependencies_enabled && !h.fields.dependencies_open,
                "Dependency checkbox reveals a collapsed picker");
        require(std::any_of(h.nodes.begin(), h.nodes.end(),
                            [](const auto& node) {
                                return node.name == "Has prerequisites" && node.checkable &&
                                       node.checked;
                            }),
                "Enabled prerequisites checkbox exposes its checked state");
        require(h.has("choose prerequisites") && !h.has("Agree scope"),
                "Dependencies do not occupy the form until the picker opens");
        h.click("choose prerequisites");
        h.click("Agree scope");
        require(h.task.depends_on == std::vector<std::string>{"scope"},
                "Picking a prerequisite changes only draft task dependencies");
        require(std::any_of(h.nodes.begin(), h.nodes.end(),
                            [](const auto& n) {
                                return n.name == "Prerequisite: Agree scope · Planning" &&
                                       n.checkable && n.checked;
                            }),
                "Selected prerequisite has checkbox accessibility state");
        require(std::none_of(h.buttons.begin(), h.buttons.end(),
                             [](const auto& button) {
                                 return button.label.starts_with("[ ]") ||
                                        button.label.starts_with("[x]");
                             }),
                "Prerequisite options also use vector checkboxes");
        if (!output.empty())
            h.snapshot(output / "task-form-prerequisites.ppm");
        h.click("Has prerequisites");
        require(h.task.depends_on.empty() && !h.has("choose prerequisites"),
                "Disabling prerequisites clears the draft relation and hides the picker");
        h.click("Create task");
        require(h.actions == std::vector<TaskFormAction>{TaskFormAction::Save},
                "Save emits one action");
        h.actions.clear();
        h.click("Cancel");
        require(h.actions == std::vector<TaskFormAction>{TaskFormAction::Cancel},
                "Cancel emits one action");

        h.click("Target:");
        require(h.fields.date_open && h.fields.date_focus == "2027-01-02",
                "Date picker opens on an existing target's month and selected day");
        require(h.has("Choose date: 2027-01-31") && !h.has("Task description"),
                "Date picker shows calendar days instead of a text prompt");
        h.click("Previous month");
        require(h.fields.date_focus == "2026-12-02" && h.task.target == "2027-01-02",
                "Month navigation crosses years without changing the draft target");
        h.click("Choose date: 2026-12-16");
        require(!h.fields.date_open && h.task.target == "2026-12-16",
                "Choosing a calendar day updates the draft and returns to the task form");
        h.task.target = "2028-01-31";
        open_task_date_picker(h.fields, h.task);
        h.draw();
        h.click("Next month");
        require(h.fields.date_focus == "2028-02-29" && h.has("Choose date: 2028-02-29") &&
                    !h.has("Choose date: 2028-02-30"),
                "Calendar respects leap years and clamps month navigation to valid days");
        if (!output.empty())
            h.snapshot(output / "task-date-calendar.ppm");
        task_date_key(h.fields, h.task, {.keysym = XKB_KEY_Return, .text = {}});
        require(h.task.target == "2028-02-29", "Enter accepts the focused calendar day");
        open_task_date_picker(h.fields, h.task);
        task_date_key(h.fields, h.task, {.keysym = XKB_KEY_Right, .text = {}});
        require(h.fields.date_focus == "2028-03-01", "Arrow navigation crosses month boundaries");
        task_date_key(h.fields, h.task, {.keysym = XKB_KEY_Escape, .text = {}});
        require(!h.fields.date_open && h.task.target == "2028-02-29",
                "Escape cancels date selection without changing the task draft");
        open_task_date_picker(h.fields, h.task);
        h.draw();
        h.click("Clear target date");
        require(!h.task.target, "No date keeps undated tasks available");
        open_task_date_picker(h.fields, h.task);
        require(h.fields.date_focus == task_today(), "Undated tasks open on today");
        h.draw();
        h.click("Use today");
        require(h.task.target == task_today(), "Today selects the local calendar date");

        h.width = 320;
        h.height = 200;
        h.task.target = "2028-02-29";
        open_task_date_picker(h.fields, h.task);
        h.draw();
        require(h.has("Choose date: 2028-02-29"), "Compact calendar reveals its focused day");
        require(h.has("Use today") && h.has("Clear target date") && h.has("Cancel date selection"),
                "Compact calendar keeps its footer actions visible");
        if (!output.empty())
            h.snapshot(output / "task-date-tiny.ppm");
        std::set<std::string> dates;
        h.fields.date_scroll = 0;
        for (int i = 0; i < 20; ++i) {
            h.draw();
            for (const auto& node : h.nodes)
                if (node.name.starts_with("Choose date:"))
                    dates.insert(node.name);
            task_form_pointer(h.fields, {.kind = ui::PointerEvent::Kind::scroll, .scroll_y = 16});
        }
        require(dates.size() == 29, "Every day is reachable in the minimum scratch window");
        h.click("Cancel date selection");

        h.width = 320;
        h.height = 200;
        h.fields.scroll = 0;
        h.draw();
        require(h.fields.max_scroll > 0, "Short scratch uses body scrolling");
        require(std::any_of(h.nodes.begin(), h.nodes.end(),
                            [](const auto& n) { return n.name == "Scroll task form down"; }),
                "Overflow scroll icon has an accessible name");
        require(std::none_of(h.buttons.begin(), h.buttons.end(),
                             [](const auto& b) { return b.label == "Up" || b.label == "Down"; }),
                "Scroll arrows are icons, not words");
        std::set<std::string> reached;
        for (int i = 0; i < 40; ++i) {
            if (h.has("Title:"))
                reached.insert("title");
            if (h.has("Target:"))
                reached.insert("date");
            if (h.has("Has prerequisites"))
                reached.insert("deps");
            require(h.has("Create task") && h.has("Cancel"),
                    "Footer remains usable while scrolling");
            task_form_pointer(h.fields, {.kind = ui::PointerEvent::Kind::scroll,
                                         .x = h.fields.body_rect.x + 2,
                                         .y = h.fields.body_rect.y + 10,
                                         .scroll_y = 12});
            h.draw();
        }
        require(reached.size() == 3,
                "Every form control can be reached in minimum scratch dimensions");
        focus_task_description(h.fields);
        h.draw();
        require(!h.fields.description_rect.intersect(h.fields.body_rect).empty(),
                "Keyboard description focus reveals the field");
        if (!output.empty())
            h.snapshot(output / "task-form-tiny.ppm");
        std::cout << "Task form checks passed: multiline description, optional picker, checkbox "
                     "semantics, icon scrolling and small-window reachability.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
