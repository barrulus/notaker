#include "app/settings_view.hpp"

#include <iostream>
#include <rummage/ui/offscreen.hpp>
#include <set>
#include <stdexcept>

#include "app/controls.hpp"

using namespace notaker;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

int main() {
    try {
        ui::Offscreen context{800, 800};
        ui::FontSystem fonts;
        ui::Renderer renderer{fonts};
        Palette palette;
        for (auto [width, height] : {std::pair{800, 720}, {480, 400}, {320, 200}}) {
            for (auto tab : {SettingsTab::library, SettingsTab::appearance, SettingsTab::history,
                             SettingsTab::shortcuts, SettingsTab::code}) {
                SettingsViewState state;
                state.tab = tab;
                state.error = "Example validation error";
                state.current_library = "/tmp/Notes";
                state.formatters.push_back(
                    {"python", "/bin/ruff", "Available: /bin/ruff", false, true});
                state.formatters.push_back({"customlang", "missing-formatter --stdin",
                                            "Not found: missing-formatter", true, false});
                std::set<std::string> reached;
                for (int step = 0; step < 300; ++step) {
                    ui::AccessibleFrame frame;
                    renderer.begin_frame(width, height, 1, palette.background);
                    draw_settings_view(
                        state, renderer, palette, width, height,
                        [&](ui::Rect rect, std::string label, std::function<void()>,
                            bool selected) {
                            require(rect.x >= 0 && rect.y >= 0 && rect.right() <= width &&
                                        rect.bottom() <= height,
                                    "Settings control outside window");
                            const bool body =
                                rect.y >= state.body.y && rect.bottom() <= state.body.bottom();
                            const bool fixed = rect.bottom() <= state.body.y ||
                                               rect.y >= state.bounds.bottom() - 40;
                            require(body || fixed,
                                    "Partially clipped settings control accepted input");
                            if (label == "Library" || label == "Style" || label == "History" ||
                                label == "Keys" || label == "Code")
                                require(rect.right() < state.body.x &&
                                            rect.y >= state.navigation.y &&
                                            rect.bottom() <= state.navigation.bottom(),
                                        "Settings navigation must stay in the left pane");
                            reached.insert(label);
                            draw_glass_control(renderer, rect, palette, selected);
                        },
                        [](SettingsAction) {});
                    renderer.end_frame();
                    require(!frame.nodes.empty() && frame.nodes.front().name == "Settings",
                            "Settings dialog has no accessible name");
                    if (state.scroll >= state.max_scroll)
                        break;
                    state.scroll = std::min(state.scroll + 8, state.max_scroll);
                }
                require(reached.contains("Cancel") && reached.contains("Save settings"),
                        "Footer actions unreachable");
                if (tab == SettingsTab::library)
                    require(reached.contains("Open another library…") &&
                                reached.contains("Move this library…"),
                            "Library actions unreachable");
                if (tab == SettingsTab::appearance)
                    require(
                        reached.contains("Duotone") && reached.contains("Format as you type: Off"),
                        "Style actions unreachable");
                if (tab == SettingsTab::history)
                    require(reached.contains("Maximum revisions: Unlimited") &&
                                reached.contains("Maximum age (days): Unlimited") &&
                                reached.contains("Keep unlimited history"),
                            "History controls unreachable");
                if (tab == SettingsTab::shortcuts)
                    for (const auto& action : shortcut_actions())
                        require(reached.contains(std::string(action.label) + "  ·  " +
                                                 shortcut_label(action.defaults)),
                                "Shortcut cannot be reached by scrolling");
                if (tab == SettingsTab::code)
                    require(reached.contains("Add language…") &&
                                reached.contains("Scan for formatters") &&
                                reached.contains("customlang  ·  missing-formatter --stdin"),
                            "Formatter controls unreachable");
            }
        }
        std::cout << "All Settings sections and controls fit and remain reachable at "
                     "main/scratch/minimum sizes\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
