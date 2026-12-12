#include "theme_view.hpp"

#include <algorithm>
#include <cmath>

#include "controls.hpp"
#include "icons.hpp"

namespace notaker {
void draw_theme_view(ThemeViewState& state, const ThemeDraft& draft, ui::Renderer& r,
                     const Palette& palette, float width, float height,
                     const TaskViewButton& draw_button, const ThemeViewEmit& emit) {
    const auto& settings = draft.settings;
    const auto appearance = draft.appearance();
    const auto names = theme_names(settings);
    const float picker_height = state.picking ? names.size() * 34.F + 8 : 0;
    const bool following = settings.active == "Noctalia";
    const float follow_height = following ? 44.F : 0.F;
    const float content_height = 220 + follow_height + picker_height + theme_roles().size() * 36.F;
    const float bw = std::min(620.F, width - 24), bh = std::min(650.F, height - 32);
    const ui::Rect box{(width - bw) / 2, (height - bh) / 2, bw, bh};
    state.bounds = box;
    state.body = {box.x + 8, box.y + 46, bw - 16,
                  std::max(1.F, bh - (state.error.empty() ? 98.F : 118.F))};
    state.max_scroll = std::max(0.F, content_height - state.body.height);
    state.scroll = std::clamp(state.scroll, 0.F, state.max_scroll);
    state.slider = {};
    r.draw_box(box, {.fill = palette.panel,
                     .radius = ui::Corners::all(10),
                     .border_width = 1,
                     .border = mix_color(palette.panel, palette.muted, .25F)});
    if (auto* frame = ui::AccessibleFrame::current())
        frame->dialog("Colours and transparency", box);
    r.draw_text("Colours and transparency", box.x + 16, box.y + 13, 18, palette.text, bw - 110);
    auto rename_last = [&](const std::string& name) {
        if (auto* frame = ui::AccessibleFrame::current())
            for (auto it = frame->nodes.rbegin(); it != frame->nodes.rend(); ++it)
                if (it->role == rummage::core::AccessibleRole::button) {
                    it->name = name;
                    break;
                }
    };
    auto arrow = [&](ui::Rect rect, Icon icon, const std::string& name, float delta) {
        draw_button(rect, "", [&state, delta] { state.scroll += delta; }, false);
        draw_icon(r, {rect.x + 6, rect.y + 5, 18, 18}, icon, palette.muted, palette.icon_style);
        rename_last(name);
    };
    if (state.max_scroll > 0) {
        arrow({box.right() - 84, box.y + 9, 30, 28}, Icon::chevron_up, "Scroll colours up", -12);
        arrow({box.right() - 46, box.y + 9, 30, 28}, Icon::chevron_down, "Scroll colours down", 12);
    }
    r.push_clip(state.body);
    const float x = box.x + 16, y = state.body.y - state.scroll, w = bw - 32;
    auto button = [&](ui::Rect rect, std::string label, std::function<void()> action,
                      bool selected = false) {
        if (rect.y >= state.body.y && rect.bottom() <= state.body.bottom()) {
            draw_button(rect, std::move(label), std::move(action), selected);
            return true;
        }
        if (!rect.intersect(state.body).empty()) {
            draw_control(r, rect, palette, selected);
            r.draw_text(label, rect.x + 10, rect.y + 7, 12, palette.text, rect.width - 20);
        }
        return false;
    };
    button({x, y, w, 30}, "Colour set: " + appearance.name, [&state] {
        state.picking = !state.picking;
        state.dragging = false;
    });
    draw_icon(r, {x + w - 27, y + 6, 18, 18}, state.picking ? Icon::chevron_up : Icon::chevron_down,
              palette.muted, palette.icon_style);
    if (state.picking) {
        float row_y = y + 38;
        for (const auto& name : names) {
            button(
                {x + 8, row_y, w - 16, 30}, name,
                [&state, emit, name] {
                    state.picking = false;
                    state.scroll = 0;
                    emit({ThemeViewActionKind::Select, name, 0});
                },
                name == settings.active);
            row_y += 34;
        }
    }
    float top = y + picker_height;
    if (following) {
        r.draw_text(settings.noctalia_status.empty() ? "Save to connect Noctalia’s palette."
                                                     : settings.noctalia_status,
                    x + 2, top + 40, 11, palette.muted, w - 4);
        r.draw_text("Save enables colour sync. Edit colours to save an independent copy.", x + 2,
                    top + 58, 11, palette.muted, w - 4);
        top += follow_height;
    }
    button({x, top + 40, (w - 8) / 2, 30}, "Save as…",
           [emit] { emit({ThemeViewActionKind::SaveAs, {}, 0}); });
    if (settings.sets.contains(settings.active))
        button({x + (w + 8) / 2, top + 40, (w - 8) / 2, 30}, "Delete colour set",
               [emit] { emit({ThemeViewActionKind::Delete, {}, 0}); });
    const float opacity = state.dragging ? state.drag_opacity : appearance.opacity;
    const auto percent = std::to_string(static_cast<int>(std::lround(opacity * 100)));
    button({x, top + 84, w, 30}, "Background opacity: " + percent + "%",
           [emit] { emit({ThemeViewActionKind::EditOpacity, {}, 0}); });
    if (button({x, top + 122, 30, 28}, "", [emit, opacity] {
            emit({ThemeViewActionKind::SetOpacity, {}, std::max(0.F, opacity - .05F)});
        }))
        rename_last("Decrease background opacity");
    if (button({x + w - 30, top + 122, 30, 28}, "", [emit, opacity] {
            emit({ThemeViewActionKind::SetOpacity, {}, std::min(1.F, opacity + .05F)});
        }))
        rename_last("Increase background opacity");
    r.fill_rect({x + 9, top + 135, 12, 2}, palette.text);
    r.fill_rect({x + w - 21, top + 135, 12, 2}, palette.text);
    r.fill_rect({x + w - 16, top + 130, 2, 12}, palette.text);
    const ui::Rect slider{x + 42, top + 122, w - 84, 28};
    if (slider.y >= state.body.y && slider.bottom() <= state.body.bottom())
        state.slider = slider;
    else
        state.dragging = false;
    r.fill_rect({slider.x, slider.y + 12, slider.width, 4}, palette.raised);
    r.fill_rect({slider.x, slider.y + 12, slider.width * opacity, 4}, palette.accent);
    r.draw_box({slider.x + slider.width * opacity - 5, slider.y + 7, 10, 14},
               {.fill = palette.accent, .radius = ui::Corners::all(4)});
    r.draw_text(draft.modified ? "Unsaved preview · Save to keep changes."
                               : "Preview changes, then Save to keep them.",
                x, top + 158, 11, palette.muted, w);
    r.draw_text("COLOURS", x, top + 194, 11, palette.muted, w);
    float row_y = top + 216;
    for (const auto& role : theme_roles()) {
        const auto color = appearance.palette.*(role.color);
        const auto hex = theme_color_hex(color);
        const std::string key = role.key, label = role.label;
        const ui::Rect rect{x, row_y, w, 32};
        if (button(rect, "", [emit, key] { emit({ThemeViewActionKind::EditColor, key, 0}); }))
            rename_last("Edit " + label + ": " + hex);
        r.draw_text(label, x + 10, row_y + 8, 12, palette.text, std::max(30.F, w - 132));
        r.draw_text(hex, x + w - 112, row_y + 8, 12, palette.muted, 76, ui::Ellipsis::end,
                    ui::Typeface::monospace);
        r.draw_box({x + w - 30, row_y + 6, 20, 20}, {.fill = color,
                                                     .radius = ui::Corners::all(3),
                                                     .border_width = 1,
                                                     .border = palette.muted});
        row_y += 36;
    }
    r.pop_clip();
    if (!state.error.empty())
        r.draw_text(state.error, box.x + 16, box.bottom() - 60, 11, palette.error, bw - 32);
    draw_button(
        {box.x + 16, box.bottom() - 38, 88, 28}, "Reset",
        [emit] { emit({ThemeViewActionKind::Reset, {}, 0}); }, false);
    draw_button(
        {box.right() - 166, box.bottom() - 38, 60, 28}, state.saving ? "Saving…" : "Save",
        [emit] { emit({ThemeViewActionKind::Save, {}, 0}); }, true);
    draw_button(
        {box.right() - 98, box.bottom() - 38, 82, 28}, "Cancel",
        [emit] { emit({ThemeViewActionKind::Close, {}, 0}); }, false);
}

bool theme_view_pointer(ThemeViewState& state, const ui::PointerEvent& event,
                        const ThemeViewEmit& emit) {
    auto value = [&] {
        return std::round(std::clamp((event.x - state.slider.x) / std::max(1.F, state.slider.width),
                                     0.F, 1.F) *
                          100) /
               100;
    };
    if (state.dragging) {
        if (event.kind == ui::PointerEvent::Kind::motion) {
            state.drag_opacity = value();
            return true;
        }
        if (event.kind == ui::PointerEvent::Kind::release &&
            event.button == ui::PointerButton::left) {
            state.drag_opacity = value();
            state.dragging = false;
            emit({ThemeViewActionKind::SetOpacity, {}, state.drag_opacity});
            return true;
        }
    }
    if (event.kind == ui::PointerEvent::Kind::press && event.button == ui::PointerButton::left &&
        state.slider.contains(event.x, event.y)) {
        state.dragging = true;
        state.drag_opacity = value();
        return true;
    }
    if (event.kind == ui::PointerEvent::Kind::scroll) {
        state.scroll = std::clamp(state.scroll + event.scroll_y, 0.F, state.max_scroll);
        return true;
    }
    return false;
}
}  // namespace notaker
