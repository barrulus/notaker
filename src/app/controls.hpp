#pragma once

#include "editor/editor.hpp"

namespace notaker {
inline ui::Color mix_color(ui::Color a, ui::Color b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
            a.a + (b.a - a.a) * t};
}

// Quiet surfaces keep emphasis on content. Icon actions only reveal their
// hit target on hover or selection; tabs use a persistent underline.
inline void draw_control(ui::Renderer& r, ui::Rect rect, const Palette& palette,
                         bool selected = false, bool hovered = false, bool tab = false,
                         bool destructive = false, bool icon = false) {
    const auto tint = destructive ? palette.error : palette.accent;
    if (tab) {
        if (hovered)
            r.fill_rect(rect, mix_color(palette.panel, palette.text, .05F));
        if (selected)
            r.fill_rect({rect.x + 12, rect.bottom() - 2, rect.width - 24, 2}, tint);
        return;
    }
    if (icon && !selected && !hovered)
        return;
    r.draw_box(rect, {.fill = selected  ? mix_color(palette.panel, tint, .16F)
                              : hovered ? mix_color(palette.panel, palette.text, .09F)
                                        : mix_color(palette.panel, palette.text, .035F),
                      .radius = ui::Corners::all(5)});
}
}  // namespace notaker
