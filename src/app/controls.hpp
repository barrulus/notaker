#pragma once

#include "editor/editor.hpp"

namespace notaker {
inline ui::Color mix_color(ui::Color a, ui::Color b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
            a.a + (b.a - a.a) * t};
}

// Small, batched vector surfaces: an accent-tinted glass body, an inset reflection
// and a fine rim. Foreground contrast is independent of window transparency.
inline void draw_glass_control(ui::Renderer& r, ui::Rect rect, const Palette& palette,
                               bool selected = false, bool hovered = false, bool tab = false,
                               bool destructive = false) {
    const bool light = palette.background.r * .2126F + palette.background.g * .7152F +
                           palette.background.b * .0722F >
                       .5F;
    const auto tint = destructive ? palette.error : palette.accent;
    const auto white = ui::Color::rgb(0xffffff);
    const auto black = ui::Color::rgb(0x000000);
    const auto radius = tab ? ui::Corners{11, 11, 0, 0} : ui::Corners::all(9);
    const auto base = mix_color(palette.raised, tint, selected ? .30F : (hovered ? .20F : .09F));
    const auto top = mix_color(base, white, light ? .64F : (hovered ? .16F : .10F));
    const auto bottom = mix_color(base, light ? white : palette.background, light ? .12F : .24F);
    const auto rim = mix_color(base, tint, selected ? .70F : (hovered ? .55F : .24F));
    r.draw_shadow({rect.x, rect.y + 2, rect.width, rect.height}, radius, 2,
                  black.with_alpha(light ? .10F : .25F));
    if (hovered || selected)
        r.draw_shadow(rect, radius, 4, tint.with_alpha(light ? .08F : .13F));
    r.draw_box(
        rect,
        {.fill = top, .radius = radius, .border_width = 1, .border = rim, .fill_bottom = bottom});
    // A soft reflection in the upper half gives the surface its glass finish.
    r.draw_box({rect.x + 1, rect.y + 1, rect.width - 2, rect.height * .48F},
               {.fill = white.with_alpha(light ? .38F : .12F),
                .radius = {8, 8, 3, 3},
                .fill_bottom = white.with_alpha(0)});
}
}  // namespace notaker
