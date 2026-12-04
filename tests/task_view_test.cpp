#include "app/task_view.hpp"

#include <GLES3/gl3.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <rummage/ui/offscreen.hpp>
#include <stdexcept>

using namespace notaker;
namespace fs = std::filesystem;

namespace {
void require(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}

struct Button {
    ui::Rect rect;
    std::string label;
    std::function<void()> action;
};

struct Harness {
    ui::Offscreen context{800, 1000};
    ui::FontSystem fonts;
    ui::Renderer renderer{fonts};
    Palette palette;
    TaskViewState state;
    std::vector<TaskViewEntry> entries{
        {{"today", "Send today's update", false, "2026-12-04", {}, 300},
         "daily",
         "Daily log",
         false,
         {}},
        {{"future", "Prepare the release", false, "2026-12-20", {}, 100},
         "release",
         "Release plan",
         false,
         {}},
        {{"second", "Write the release notes", false, "2026-12-20", {}, 200},
         "notes",
         "Release notes",
         false,
         {}},
        {{"blocked", "Publish announcement", false, {}, {"future"}, 400},
         "announce",
         "Announcement",
         true,
         {}},
        {{"done", "Agree the scope", true, "2026-12-04", {}, 500}, "scope", "Scope", false, {}},
    };
    std::vector<Button> buttons;
    std::vector<TaskViewAction> actions;
    std::vector<rummage::core::AccessibleNode> nodes;
    ui::Rect bounds{16, 124, 768, 638};
    int width{800}, height{800};

    TaskViewEmit emit() {
        return [this](TaskViewAction action) { actions.push_back(std::move(action)); };
    }

    void draw() {
        buttons.clear();
        ui::AccessibleFrame accessible;
        renderer.begin_frame(width, height, 1, palette.background);
        draw_task_view(
            state, entries, bounds, renderer, palette,
            [&](ui::Rect rect, std::string label, std::function<void()> action, bool selected) {
                require(rect.y >= bounds.y && rect.bottom() <= bounds.bottom(),
                        "Offscreen controls must not be clickable or accessible");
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
                const float padding = rect.width < 40 ? 6 : 10;
                renderer.draw_text(label, rect.x + padding, rect.y + 7, 12,
                                   selected ? palette.accent : palette.text,
                                   rect.width - padding * 2);
                buttons.push_back({rect, std::move(label), std::move(action)});
            },
            emit());
        renderer.end_frame();
        nodes = std::move(accessible.nodes);
    }

    void click(const std::string& label) {
        auto found = std::find_if(buttons.begin(), buttons.end(),
                                  [&](const auto& b) { return b.label == label; });
        require(found != buttons.end(), "Missing button: " + label);
        auto action = found->action;
        action();
        draw();
    }

    void click_at(float x, float y) {
        if (task_view_pointer(state,
                              {.kind = ui::PointerEvent::Kind::press,
                               .x = x,
                               .y = y,
                               .button = ui::PointerButton::left},
                              emit()))
            return;
        for (auto it = buttons.rbegin(); it != buttons.rend(); ++it) {
            if (!it->rect.contains(x, y))
                continue;
            auto action = it->action;
            action();
            draw();
            return;
        }
        throw std::runtime_error("No control at pointer position");
    }

    TaskViewState::Row row(const std::string& id) {
        auto found = std::find_if(state.rows.begin(), state.rows.end(),
                                  [&](const auto& r) { return r.id == id; });
        require(found != state.rows.end(), "Missing task row: " + id);
        return *found;
    }

    TaskViewState::Day day(const std::string& date) {
        auto found = std::find_if(state.days.begin(), state.days.end(),
                                  [&](const auto& d) { return d.date == date; });
        require(found != state.days.end() && !found->rect.empty(), "Missing day: " + date);
        return *found;
    }

    void expect(TaskViewActionKind kind, const std::string& id, const std::string& value = {}) {
        require(actions.size() == 1 && actions.back().kind == kind &&
                    actions.back().task_id == id && actions.back().value == value,
                "Unexpected emitted task action");
        actions.clear();
    }

    void drag(const std::string& id, float x, float y) {
        auto grip = row(id).grip;
        require(task_view_pointer(state,
                                  {.kind = ui::PointerEvent::Kind::press,
                                   .x = grip.x + grip.width / 2,
                                   .y = grip.y + grip.height / 2,
                                   .button = ui::PointerButton::left},
                                  emit()),
                "Task grip must begin a drag");
        require(task_view_pointer(state, {.kind = ui::PointerEvent::Kind::motion, .x = x, .y = y},
                                  emit()),
                "Task drag motion must be consumed");
        draw();
        require(task_view_pointer(state,
                                  {.kind = ui::PointerEvent::Kind::release,
                                   .x = x,
                                   .y = y,
                                   .button = ui::PointerButton::left},
                                  emit()),
                "Task drag release must be consumed");
        require(state.drag_id.empty(), "Releasing a task must end the drag");
    }

    void snapshot(const fs::path& path) {
        std::vector<unsigned char> pixels(width * height * 4);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        std::ofstream out(path, std::ios::binary);
        out << "P6\n" << width << ' ' << height << "\n255\n";
        for (int y = height - 1; y >= 0; --y)
            for (int x = 0; x < width; ++x)
                out.write(reinterpret_cast<const char*>(pixels.data() + (y * width + x) * 4), 3);
        require(bool(out), "Could not write screenshot: " + path.string());
    }
};
}  // namespace

int main(int argc, char** argv) {
    try {
        const fs::path output = argc == 2 ? argv[1] : "";
        if (!output.empty())
            fs::create_directories(output);
        Harness h;
        h.draw();
        require(h.state.rows.size() == 4, "Active filter must omit completed task");
        require(h.state.rows[0].id == "future" && h.state.rows[1].id == "second" &&
                    h.state.rows[2].id == "today",
                "Actual rendered list must prioritize future task over today's task");
        if (!output.empty())
            h.snapshot(output / "tasks-list.ppm");
        auto checkbox = std::find_if(h.nodes.begin(), h.nodes.end(), [](const auto& node) {
            return node.role == rummage::core::AccessibleRole::check_box &&
                   node.name == "Completed: Prepare the release";
        });
        require(checkbox != h.nodes.end() && checkbox->checkable && !checkbox->checked,
                "Checkbox must expose task name and completion semantics");
        require(
            checkbox->perform({.kind = rummage::core::AccessibleEdit::Kind::activate, .text = {}}),
            "Accessible checkbox must invoke task action");
        h.expect(TaskViewActionKind::ToggleDone, "future");
        auto first_row = h.row("future").rect;
        require(first_row.height == 36 && h.row("second").rect.y - first_row.y == 38,
                "Every task must occupy one 36px line, with a 2px gap");
        for (const auto& row : h.state.rows)
            require(row.rect.height == 36,
                    "Blocked and ordinary tasks must have the same one-line height");
        h.click_at(first_row.x + 90, first_row.y + 18);
        h.expect(TaskViewActionKind::SelectSource, "future", "release");
        h.click_at(first_row.right() - 50, first_row.y + 18);
        h.expect(TaskViewActionKind::SelectSource, "future", "release");
        h.click_at(first_row.x + 42, first_row.y + 18);
        h.expect(TaskViewActionKind::ToggleDone, "future");
        h.click_at(first_row.right() - 18, first_row.y + 18);
        h.expect(TaskViewActionKind::Edit, "future");
        require(std::none_of(h.buttons.begin(), h.buttons.end(),
                             [](const auto& button) {
                                 return button.label == "Details" || button.label == "Clear date";
                             }),
                "Compact rows must not expose expanding task cards");

        auto destination = h.row("future").rect;
        h.drag("today", destination.x + 100, destination.y + 4);
        h.expect(TaskViewActionKind::Reorder, "today", "future");
        h.click("Blocked");
        require(h.state.rows.size() == 1 && h.state.rows.front().id == "blocked",
                "Blocked filter must select unfinished dependent tasks");
        h.click("Undated");
        require(h.state.rows.size() == 1 && h.state.rows.front().id == "blocked",
                "Undated filter must select tasks without a target");
        h.click("Completed");
        require(h.state.rows.size() == 1 && h.state.rows.front().id == "done",
                "Completed filter must show completed tasks");
        h.click("All");
        require(h.state.rows.front().id == "future", "All filter must keep manual priority");

        h.state = {};
        h.state.calendar = true;
        h.state.year = 2026;
        h.state.month = 12;
        h.height = 1000;
        h.bounds.height = 838;
        h.draw();
        auto date = h.day("2026-12-18").rect;
        h.drag("today", date.x + date.width / 2, date.y + date.height / 2);
        h.expect(TaskViewActionKind::SetTarget, "today", "2026-12-18");
        h.click("20");
        require(h.state.selected_date == "2026-12-20" && h.state.rows.size() == 2 &&
                    h.state.rows[0].id == "future" && h.state.rows[1].id == "second",
                "Selected calendar day must use the same manual priority order");
        if (!output.empty())
            h.snapshot(output / "tasks-calendar.ppm");
        h.click(">");
        require(h.state.year == 2027 && h.state.month == 1 && h.state.selected_date.empty(),
                "Next month must cross year boundary and clear selected day");
        h.click("<");
        require(h.state.year == 2026 && h.state.month == 12,
                "Previous month must cross year boundary");

        h.state = {};
        h.width = 320;
        h.height = 200;
        h.bounds = {16, 98, 288, 64};
        h.draw();
        require(h.state.scroll_entire && h.state.max_scroll > 0,
                "Tiny scratch must scroll the toolbar and rows as one pane");
        bool reached_checkbox = false, reached_source = false;
        for (int step = 0; step < 60; ++step) {
            for (const auto& node : h.nodes) {
                reached_checkbox |= node.name == "Completed: Prepare the release";
                reached_source |= node.name.starts_with("Open task: Prepare the release");
            }
            if (reached_checkbox && reached_source)
                break;
            require(
                task_view_pointer(
                    h.state,
                    {.kind = ui::PointerEvent::Kind::scroll, .x = 140, .y = 130, .scroll_y = 12},
                    h.emit()),
                "Tiny scratch must consume scroll over its toolbar");
            h.draw();
        }
        require(reached_checkbox && reached_source,
                "Checkbox and source button must become reachable in a 64px task pane");
        const auto tiny_row = h.row("future").rect;
        h.click_at(tiny_row.x + 90, tiny_row.y + 18);
        h.expect(TaskViewActionKind::SelectSource, "future", "release");
        if (!output.empty())
            h.snapshot(output / "tasks-tiny.ppm");
        std::cout
            << "Task view offscreen checks passed: priority, filters, checkbox accessibility, "
               "one-line rows, source navigation, isolated checkbox/edit actions, reorder, "
               "calendar target drag, day order, "
               "month navigation and tiny-pane scrolling.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
