#pragma once

#include "task_view.hpp"
#include "theme.hpp"

namespace notaker {
enum class ThemeViewActionKind {
    Select,
    Save,
    SaveAs,
    Delete,
    EditColor,
    SetOpacity,
    EditOpacity,
    Reset,
    Close
};

struct ThemeViewAction {
    ThemeViewActionKind kind;
    std::string value;  // Select: name. EditColor: palette role key.
    float opacity{};    // SetOpacity: 0..1.
};

using ThemeViewEmit = std::function<void(ThemeViewAction)>;

struct ThemeViewState {
    float scroll{}, max_scroll{}, drag_opacity{};
    bool picking{}, dragging{}, saving{};
    std::string error;
    ui::Rect bounds{}, body{}, slider{};
};

void draw_theme_view(ThemeViewState&, const ThemeDraft&, ui::Renderer&, const Palette&, float width,
                     float height, const TaskViewButton&, const ThemeViewEmit&);
// Route before normal button dispatch; consumes scroll and opacity-slider drags.
bool theme_view_pointer(ThemeViewState&, const ui::PointerEvent&, const ThemeViewEmit&);
}  // namespace notaker
