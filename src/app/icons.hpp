#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include <rummage/ui/renderer.hpp>

#include "editor/icon_style.hpp"

namespace notaker {

enum class Icon {
    bold,
    italic,
    strikethrough,
    bullets,
    quote,
    undo,
    redo,
    picture,
    divider,
    settings,
    preview,
    source,
    check,
    format,
    history,
    rename,
    move,
    trash,
    new_notebook,
    new_section,
    new_note,
    table,
    link,
    close,
    chevron_down,
    chevron_up,
    more,
    notebook,
    tasks,
    calendar,
    open,
    palette,
    keyboard,
};

namespace icon_detail {
// Original native vector artwork on a 24-unit grid. All primitives share the
// renderer's antialiased box/sector batch; no font glyphs or image assets.
class Painter {
public:
    Painter(rummage::ui::Renderer& renderer, rummage::ui::Rect bounds, rummage::ui::Color color,
            float weight = 1.75F)
        : renderer_{renderer},
          color_{color},
          unit_{std::min(bounds.width, bounds.height) / 24},
          x_{bounds.x + (bounds.width - 24 * unit_) / 2},
          y_{bounds.y + (bounds.height - 24 * unit_) / 2},
          stroke_{std::max(weight * unit_, 1 / renderer.scale())} {}

    void fill_box(float x, float y, float width, float height, float radius = 2) {
        renderer_.draw_box({px(x), py(y), width * unit_, height * unit_},
                           {.fill = color_, .radius = rummage::ui::Corners::all(radius * unit_)});
    }

    void disc(float x, float y, float radius) {
        renderer_.draw_sector({px(x), py(y), 0, radius * unit_, 0, turn}, color_);
    }

    void arc(float x, float y, float radius, float start = 0, float sweep = turn) {
        renderer_.draw_sector({px(x), py(y), std::max(0.F, radius * unit_ - stroke_ / 2),
                               radius * unit_ + stroke_ / 2, start, sweep},
                              color_);
    }

    void box(float x, float y, float width, float height, float radius = 1.5F) {
        renderer_.draw_box({px(x) - stroke_ / 2, py(y) - stroke_ / 2, width * unit_ + stroke_,
                            height * unit_ + stroke_},
                           {.fill = rummage::ui::Color::rgba(0),
                            .radius = rummage::ui::Corners::all(radius * unit_),
                            .border_width = stroke_,
                            .border = color_});
    }

    void line(float x1, float y1, float x2, float y2) {
        const float ax = px(x1), ay = py(y1), bx = px(x2), by = py(y2);
        const float dx = bx - ax, dy = by - ay, length = std::hypot(dx, dy);
        if (length < .001F)
            return;
        if (std::abs(dx) < .001F || std::abs(dy) < .001F) {
            renderer_.draw_box({std::min(ax, bx) - stroke_ / 2, std::min(ay, by) - stroke_ / 2,
                                std::abs(dx) + stroke_, std::abs(dy) + stroke_},
                               {.fill = color_, .radius = rummage::ui::Corners::all(stroke_ / 2)});
            return;
        }
        // A shallow annular sector supplies an antialiased constant-width
        // diagonal using the existing renderer. Sagitta is < 0.01 logical px
        // at ordinary icon sizes; sector bounds remain tight, not a huge quad.
        const float radius = std::max(1024.F, length * 256);
        const float distance = std::sqrt(radius * radius - length * length / 4);
        const float cx = (ax + bx) / 2 - dy / length * distance;
        const float cy = (ay + by) / 2 + dx / length * distance;
        renderer_.draw_sector({cx, cy, radius - stroke_ / 2, radius + stroke_ / 2,
                               std::atan2(ay - cy, ax - cx), 2 * std::asin(length / (2 * radius))},
                              color_);
        renderer_.draw_sector({ax, ay, 0, stroke_ / 2, 0, turn}, color_);
        renderer_.draw_sector({bx, by, 0, stroke_ / 2, 0, turn}, color_);
    }

    void plus(float x, float y, float radius = 3) {
        line(x - radius, y, x + radius, y);
        line(x, y - radius, x, y + radius);
    }

    static constexpr float pi = std::numbers::pi_v<float>, turn = 2 * pi;

private:
    [[nodiscard]] float px(float x) const { return x_ + x * unit_; }

    [[nodiscard]] float py(float y) const { return y_ + y * unit_; }

    rummage::ui::Renderer& renderer_;
    rummage::ui::Color color_;
    float unit_, x_, y_, stroke_;
};
}  // namespace icon_detail

// Bounds describe the icon itself, not its button hit target. A 20–24 logical
// pixel square works well inside a 32–40 pixel accessible button.
inline void draw_icon(rummage::ui::Renderer& renderer, rummage::ui::Rect bounds, Icon icon,
                      rummage::ui::Color color, IconStyle style = IconStyle::outline) {
    if (bounds.empty())
        return;
    if (style == IconStyle::duotone) {
        icon_detail::Painter shade{renderer, bounds, color.with_alpha(color.a * .22F), 5};
        switch (icon) {
            case Icon::settings:
            case Icon::history:
                shade.disc(12, 12, 8);
                break;
            case Icon::preview:
                shade.fill_box(3, 7, 18, 10, 5);
                break;
            case Icon::new_note:
                shade.fill_box(5, 8, 14, 13);
                break;
            case Icon::new_notebook:
                shade.fill_box(4, 3, 15, 18);
                break;
            case Icon::new_section:
                shade.fill_box(3, 7, 18, 13);
                break;
            case Icon::table:
                shade.fill_box(3, 4, 18, 5, 1);
                break;
            case Icon::link:
                shade.line(8, 16, 16, 8);
                break;
            case Icon::move:
                shade.fill_box(3, 8, 17, 11);
                break;
            case Icon::trash:
                shade.fill_box(7, 7, 10, 13);
                break;
            case Icon::rename:
                shade.line(7, 17, 17, 7);
                break;
            case Icon::format:
                shade.fill_box(3, 10, 17, 9);
                break;
            case Icon::source:
                shade.line(14, 4, 10, 20);
                break;
            case Icon::check:
                shade.line(4, 12, 9.5F, 17.5F);
                shade.line(9.5F, 17.5F, 20, 6.5F);
                break;
            case Icon::close:
                shade.line(6, 6, 18, 18);
                break;
            case Icon::chevron_down:
                shade.line(6, 9, 12, 15);
                break;
            case Icon::chevron_up:
                shade.line(6, 15, 12, 9);
                break;
            case Icon::bold:
            case Icon::italic:
            case Icon::strikethrough:
            case Icon::bullets:
            case Icon::quote:
            case Icon::undo:
            case Icon::redo:
            case Icon::picture:
            case Icon::divider:
            case Icon::more:
            case Icon::notebook:
            case Icon::tasks:
            case Icon::calendar:
            case Icon::open:
            case Icon::palette:
            case Icon::keyboard:
                break;
        }
    }
    icon_detail::Painter p{renderer, bounds, color, style == IconStyle::bold ? 2.65F : 1.75F};
    constexpr float pi = icon_detail::Painter::pi;
    switch (icon) {
        case Icon::bold:
            p.line(7, 5, 7, 19);
            p.line(7, 5, 12, 5);
            p.line(7, 12, 12, 12);
            p.line(7, 19, 12, 19);
            p.arc(12, 8.5F, 3.5F, -pi / 2, pi);
            p.arc(12, 15.5F, 3.5F, -pi / 2, pi);
            break;
        case Icon::italic:
            p.line(10, 5, 18, 5);
            p.line(6, 19, 14, 19);
            p.line(14, 5, 10, 19);
            break;
        case Icon::strikethrough:
            p.arc(12, 8.5F, 4, pi / 2, 1.3F * pi);
            p.arc(12, 15.5F, 4, -pi / 2, 1.3F * pi);
            p.line(3, 12, 21, 12);
            break;
        case Icon::bullets:
            for (float y : {6.F, 12.F, 18.F}) {
                p.disc(4, y, 1.2F);
                p.line(9, y, 21, y);
            }
            break;
        case Icon::quote:
            p.box(4, 6, 5, 6, 1);
            p.line(9, 12, 5, 18);
            p.box(14, 6, 5, 6, 1);
            p.line(19, 12, 15, 18);
            break;
        case Icon::undo:
            p.line(4, 5, 4, 11);
            p.line(4, 11, 10, 11);
            p.arc(12, 13, 7, -3 * pi / 4, 5 * pi / 4);
            break;
        case Icon::redo:
            p.line(20, 5, 20, 11);
            p.line(20, 11, 14, 11);
            p.arc(12, 13, 7, pi / 2, 5 * pi / 4);
            break;
        case Icon::picture:
            p.box(3, 4, 18, 16);
            p.disc(16, 9, 1.5F);
            p.line(4, 18, 9, 11);
            p.line(9, 11, 14, 17);
            p.line(14, 17, 17, 14);
            p.line(17, 14, 20, 18);
            break;
        case Icon::divider:
            p.line(3, 12, 21, 12);
            break;
        case Icon::settings:
            p.arc(12, 12, 6.5F);
            p.arc(12, 12, 2.5F);
            for (int tooth = 0; tooth < 8; ++tooth) {
                const float angle = static_cast<float>(tooth) * pi / 4;
                p.line(12 + 6.5F * std::cos(angle), 12 + 6.5F * std::sin(angle),
                       12 + 9 * std::cos(angle), 12 + 9 * std::sin(angle));
            }
            break;
        case Icon::preview:
            p.arc(12, 17.2F, 10.4F, 7 * pi / 6, 2 * pi / 3);
            p.arc(12, 6.8F, 10.4F, pi / 6, 2 * pi / 3);
            p.arc(12, 12, 2.8F);
            break;
        case Icon::source:
            p.line(7, 7, 2.5F, 12);
            p.line(2.5F, 12, 7, 17);
            p.line(17, 7, 21.5F, 12);
            p.line(21.5F, 12, 17, 17);
            p.line(14, 4, 10, 20);
            break;
        case Icon::check:
            p.line(4, 12, 9.5F, 17.5F);
            p.line(9.5F, 17.5F, 20, 6.5F);
            break;
        case Icon::format:
            p.line(4, 7, 12, 7);
            p.line(4, 12, 15, 12);
            p.line(4, 17, 19, 17);
            p.plus(18.5F, 6.5F, 2.5F);
            break;
        case Icon::history:
            p.arc(12, 12, 8, -3 * pi / 4, 7 * pi / 4);
            p.line(4, 4, 4, 9);
            p.line(4, 9, 9, 9);
            p.line(12, 7.5F, 12, 12);
            p.line(12, 12, 15.5F, 14);
            break;
        case Icon::rename:
            p.line(5, 15, 15.5F, 4.5F);
            p.line(15.5F, 4.5F, 19.5F, 8.5F);
            p.line(19.5F, 8.5F, 9, 19);
            p.line(9, 19, 4, 20);
            p.line(4, 20, 5, 15);
            p.line(13, 7, 17, 11);
            break;
        case Icon::move:
            p.line(3, 9, 3, 19);
            p.line(3, 19, 12, 19);
            p.line(3, 9, 3, 5);
            p.line(3, 5, 9, 5);
            p.line(9, 5, 11, 8);
            p.line(11, 8, 21, 8);
            p.line(21, 8, 21, 11);
            p.line(12, 15, 21, 15);
            p.line(17.5F, 11.5F, 21, 15);
            p.line(21, 15, 17.5F, 18.5F);
            break;
        case Icon::trash:
            p.line(4, 7, 20, 7);
            p.box(9, 3.5F, 6, 3.5F, 1);
            p.line(6, 7, 7, 20);
            p.line(7, 20, 17, 20);
            p.line(17, 20, 18, 7);
            p.line(10, 10.5F, 10.5F, 16.5F);
            p.line(14, 10.5F, 13.5F, 16.5F);
            break;
        case Icon::new_notebook:
            p.box(4, 3, 15, 18, 2);
            p.line(8, 3, 8, 21);
            p.plus(13.5F, 12, 3);
            break;
        case Icon::new_section:
            p.line(3, 7, 3, 20);
            p.line(3, 20, 21, 20);
            p.line(21, 20, 21, 7);
            p.line(21, 7, 12, 7);
            p.line(12, 7, 10, 4);
            p.line(10, 4, 3, 4);
            p.line(3, 4, 3, 7);
            p.plus(12, 13.5F, 3);
            break;
        case Icon::table:
            p.box(3, 4, 18, 16, 1);
            p.line(3, 9, 21, 9);
            p.line(3, 14.5F, 21, 14.5F);
            p.line(9, 4, 9, 20);
            p.line(15, 4, 15, 20);
            break;
        case Icon::link:
            p.arc(8, 16, 4.5F, 0, 3 * pi / 2);
            p.arc(16, 8, 4.5F, pi, 3 * pi / 2);
            p.line(8, 16, 16, 8);
            break;
        case Icon::new_note:
            p.line(5, 3, 14, 3);
            p.line(14, 3, 19, 8);
            p.line(19, 8, 19, 21);
            p.line(19, 21, 5, 21);
            p.line(5, 21, 5, 3);
            p.line(14, 3, 14, 8);
            p.line(14, 8, 19, 8);
            p.plus(12, 14.5F, 3);
            break;
        case Icon::close:
            p.line(6, 6, 18, 18);
            p.line(18, 6, 6, 18);
            break;
        case Icon::chevron_up:
            p.line(6, 15, 12, 9);
            p.line(12, 9, 18, 15);
            break;
        case Icon::chevron_down:
            p.line(6, 9, 12, 15);
            p.line(12, 15, 18, 9);
            break;
        case Icon::notebook:
            p.box(4, 3, 16, 18, 2);
            p.line(8, 3, 8, 21);
            p.line(11, 8, 17, 8);
            p.line(11, 12, 16, 12);
            break;
        case Icon::tasks:
            p.box(3, 4, 18, 17, 2);
            p.line(6, 9, 8, 11);
            p.line(8, 11, 11, 7);
            p.line(14, 9, 18, 9);
            p.line(6, 16, 8, 18);
            p.line(8, 18, 11, 14);
            p.line(14, 16, 18, 16);
            break;
        case Icon::calendar:
            p.box(3, 5, 18, 16, 2);
            p.line(3, 10, 21, 10);
            p.line(8, 3, 8, 7);
            p.line(16, 3, 16, 7);
            p.disc(8, 14, 1);
            p.disc(12, 14, 1);
            p.disc(16, 14, 1);
            p.disc(8, 18, 1);
            p.disc(12, 18, 1);
            break;
        case Icon::open:
            p.line(4, 4, 10, 4);
            p.line(4, 4, 4, 20);
            p.line(4, 20, 20, 20);
            p.line(20, 20, 20, 14);
            p.line(12, 12, 21, 3);
            p.line(14, 3, 21, 3);
            p.line(21, 3, 21, 10);
            break;
        case Icon::palette:
            p.arc(12, 12, 9, pi / 2, 3 * pi / 2);
            p.line(21, 12, 15, 12);
            p.line(15, 12, 12, 21);
            p.disc(7, 10, 1.3F);
            p.disc(11, 6, 1.3F);
            p.disc(16, 8, 1.3F);
            p.disc(7, 16, 1.3F);
            break;
        case Icon::keyboard:
            p.box(2, 5, 20, 14, 2);
            for (int x = 6; x <= 18; x += 4) {
                p.disc(x, 9, .7F);
                p.disc(x, 12, .7F);
            }
            p.line(7, 16, 17, 16);
            break;
        case Icon::more:
            p.disc(5, 12, 1.6F);
            p.disc(12, 12, 1.6F);
            p.disc(19, 12, 1.6F);
            break;
    }
}
}  // namespace notaker
