#include "app/theme_view.hpp"

#include <GLES3/gl3.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <rummage/ui/offscreen.hpp>
#include <set>
#include <stdexcept>

using namespace notaker;
namespace fs = std::filesystem;

namespace {
void require(bool condition, const char* message) {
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
    ThemeSettings settings;
    ThemeDraft draft;
    ThemeViewState state;
    std::vector<Button> buttons;
    std::vector<rummage::core::AccessibleNode> nodes;
    std::vector<ThemeViewAction> actions;
    int width{800}, height{760};

    Harness() {
        create_theme(settings, "Ocean");
        set_theme_color(settings, "accent", "#79d9cb");
        set_theme_opacity(settings, .85F);
        draft = ThemeDraft(settings);
    }

    ThemeViewEmit emit() {
        return [this](ThemeViewAction action) {
            actions.push_back(action);
            if (action.kind == ThemeViewActionKind::Select)
                draft.select(action.value);
            if (action.kind == ThemeViewActionKind::SetOpacity)
                draft.opacity(action.opacity);
            if (action.kind == ThemeViewActionKind::Save)
                settings = draft.save();
            if (action.kind == ThemeViewActionKind::Delete)
                settings = draft.erase();
        };
    }

    void draw() {
        buttons.clear();
        ui::AccessibleFrame frame;
        const auto palette = draft.appearance().palette;
        renderer.begin_frame(width, height, 1, palette.background);
        draw_theme_view(
            state, draft, renderer, palette, width, height,
            [this, &palette](ui::Rect rect, std::string label, std::function<void()> action,
                             bool selected) {
                require(
                    rect.x >= 0 && rect.y >= 0 && rect.right() <= width && rect.bottom() <= height,
                    "Theme control must be on screen");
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
            emit());
        renderer.end_frame();
        nodes = std::move(frame.nodes);
    }

    void click_label(const std::string& label) {
        auto found = std::find_if(buttons.begin(), buttons.end(),
                                  [&](const auto& b) { return b.label == label; });
        require(found != buttons.end(), ("Missing theme button: " + label).c_str());
        auto action = found->action;
        action();
        draw();
    }

    void activate(const std::string& name) {
        auto found =
            std::find_if(nodes.begin(), nodes.end(), [&](const auto& n) { return n.name == name; });
        require(found != nodes.end(), ("Missing accessible action: " + name).c_str());
        auto perform = found->perform;
        require(perform && perform({}), "Accessible action must activate");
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
        require(bool(out), "Screenshot write failed");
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
        require(!h.nodes.empty() && h.nodes.front().role == rummage::core::AccessibleRole::dialog,
                "Theme settings exposed as a dialog");
        h.click_label("Colour set: Ocean");
        require(h.state.picking, "Theme picker expands");
        for (const auto& name : {"Dark", "Light", "Noctalia", "Ocean"})
            require(std::any_of(h.buttons.begin(), h.buttons.end(),
                                [&](const auto& b) { return b.label == name; }),
                    "Picker contains builtins and named custom set");
        h.click_label("Light");
        require(h.draft.settings.active == "Light" && !h.state.picking,
                "Theme selection action targets the selected name");
        h.click_label("Save as…");
        require(h.actions.back().kind == ThemeViewActionKind::SaveAs,
                "Save as opens parent's name editor");
        h.draft.select("Ocean");
        h.draw();
        h.activate("Edit Background: " + theme_color_hex(Palette{}.background));
        require(h.actions.back().kind == ThemeViewActionKind::EditColor &&
                    h.actions.back().value == "background",
                "Color swatch edits correct palette role");
        h.click_label("Background opacity: 85%");
        require(h.actions.back().kind == ThemeViewActionKind::EditOpacity,
                "Opacity percentage supports keyboard-accessible numeric input");
        h.activate("Decrease background opacity");
        require(std::abs(h.draft.appearance().opacity - .8F) < .001F,
                "Decrease opacity action subtracts five percentage points");
        h.activate("Increase background opacity");
        require(std::abs(h.draft.appearance().opacity - .85F) < .001F,
                "Increase opacity action adds five percentage points");
        const auto slider = h.state.slider;
        const auto count = h.actions.size();
        require(theme_view_pointer(h.state,
                                   {.kind = ui::PointerEvent::Kind::press,
                                    .x = slider.x + slider.width * .5F,
                                    .y = slider.y + 14,
                                    .button = ui::PointerButton::left},
                                   h.emit()),
                "Slider press consumed");
        h.draw();
        require(h.state.dragging && h.actions.size() == count,
                "Slider previews without repeated persistent mutations");
        theme_view_pointer(h.state,
                           {.kind = ui::PointerEvent::Kind::release,
                            .x = slider.x + slider.width * .35F,
                            .y = slider.y + 14,
                            .button = ui::PointerButton::left},
                           h.emit());
        h.draw();
        require(!h.state.dragging && h.actions.size() == count + 1 &&
                    std::abs(h.draft.appearance().opacity - .35F) < .001F,
                "Slider release updates draft opacity once");
        require(std::abs(theme_appearance(h.settings).opacity - .85F) < .001F &&
                    h.settings.sets.size() == 1,
                "Colour controls leave saved sets untouched until Save");
        h.click_label("Save");
        require(std::abs(theme_appearance(h.settings).opacity - .35F) < .001F &&
                    h.settings.sets.size() == 1 && !h.draft.modified,
                "Save updates the existing set without creating another");
        if (!output.empty())
            h.snapshot(output / "theme-colours.ppm");
        h.state.picking = true;
        h.draw();
        if (!output.empty())
            h.snapshot(output / "theme-picker.ppm");
        h.state.picking = false;
        h.state.scroll = 0;
        h.width = 320;
        h.height = 200;
        h.draw();
        require(h.state.max_scroll > 0, "Tiny settings dialog scrolls");
        std::set<std::string> reached;
        for (int attempt = 0; attempt < 100; ++attempt) {
            for (const auto& node : h.nodes) {
                if (node.name.starts_with("Edit "))
                    reached.insert(node.name);
            }
            h.activate("Scroll colours down");
            if (h.state.scroll >= h.state.max_scroll)
                break;
        }
        for (const auto& node : h.nodes)
            if (node.name.starts_with("Edit "))
                reached.insert(node.name);
        require(reached.size() == theme_roles().size(),
                "Every color editor is reachable in a 320x200 window");
        require(std::none_of(h.buttons.begin(), h.buttons.end(),
                             [](const auto& b) { return b.label == "Up" || b.label == "Down"; }),
                "Overflow controls use icons, not words");
        if (!output.empty())
            h.snapshot(output / "theme-tiny.ppm");
        h.state.error = "Colours must use #RRGGBB";
        h.draw();
        require(std::any_of(h.nodes.begin(), h.nodes.end(),
                            [&](const auto& node) { return node.name == h.state.error; }),
                "Validation errors remain visible and accessible in tiny dialog");
        h.click_label("Reset");
        require(h.actions.back().kind == ThemeViewActionKind::Reset, "Reset action emitted");
        h.click_label("Cancel");
        require(h.actions.back().kind == ThemeViewActionKind::Close, "Cancel always reachable");
        h.width = 800;
        h.height = 760;
        h.state = {};
        h.draw();
        h.click_label("Delete colour set");
        require(h.settings.sets.empty() && h.settings.active == "Dark",
                "Delete removes the final custom set and selects its builtin base");
        require(std::none_of(h.buttons.begin(), h.buttons.end(),
                             [](const auto& b) { return b.label == "Delete colour set"; }),
                "Builtins do not expose Delete");
        h.activate("Decrease background opacity");
        require(h.draft.modified && h.draft.settings.active == "Dark" &&
                    h.draft.settings.sets.empty() && h.settings.sets.empty(),
                "Editing a builtin preview creates no custom set");
        std::cout << "Theme dialog picker, colour actions, opacity slider, accessibility and "
                     "tiny-window checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
