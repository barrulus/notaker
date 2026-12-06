#pragma once

#include "controls.hpp"
#include "icons.hpp"

namespace notaker {
inline ui::Rect task_card_checkbox(ui::Rect row) {
    return {row.x + 8, row.y + (row.height - 28) / 2, 28, 28};
}

// Keep the checkbox and title on one surface, like a row in the task list.
inline void draw_task_card(ui::Renderer& renderer, ui::Rect row, const Palette& palette,
                           const std::string& label, bool checked, bool focused = false) {
    draw_glass_control(renderer, row, palette);
    const auto checkbox = task_card_checkbox(row);
    draw_glass_control(renderer, checkbox, palette, checked, focused);
    const ui::Rect square{checkbox.x + 7, checkbox.y + 7, 14, 14};
    renderer.draw_box(square, {.fill = ui::Color::rgba(0),
                               .radius = ui::Corners::all(2),
                               .border_width = 1,
                               .border = checked ? palette.accent : palette.muted});
    if (checked)
        draw_icon(renderer, square, Icon::check, palette.accent, palette.icon_style);
    renderer.draw_text(label, row.x + 44, row.y + (row.height - 16) / 2, 14,
                       checked ? palette.muted : palette.text, std::max(1.F, row.width - 54));
}
}  // namespace notaker
