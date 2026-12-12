#include "settings_view.hpp"

#include <algorithm>

#include "controls.hpp"
#include "icons.hpp"

namespace notaker {
void draw_settings_view(SettingsViewState& s, ui::Renderer& r, const Palette& palette, float width,
                        float height, const TaskViewButton& draw_button, const SettingsEmit& emit) {
    const float w = std::min(760.F, width - 24), h = std::min(640.F, height - 24);
    const ui::Rect box{(width - w) / 2, (height - h) / 2, w, h};
    s.bounds = box;
    const bool compact = h < 360;
    const float header = compact ? 38 : 70, footer = s.error.empty() ? 52 : (compact ? 54 : 76);
    const float navigation_width = std::clamp(w * .25F, 82.F, 160.F);
    s.navigation = {box.x + 12, box.y + header, navigation_width,
                    std::max(32.F, h - header - footer)};
    s.body = {s.navigation.right() + 16, box.y + header, w - navigation_width - 44,
              s.navigation.height};
    const float content = s.tab == SettingsTab::library      ? 320
                          : s.tab == SettingsTab::appearance ? 260
                          : s.tab == SettingsTab::history    ? 280
                          : s.tab == SettingsTab::code       ? 212 + s.formatters.size() * 64.F
                                                       : 108 + shortcut_actions().size() * 40.F;
    s.max_scroll = std::max(0.F, content - s.body.height);
    s.scroll = std::clamp(s.scroll, 0.F, s.max_scroll);
    r.fill_rect({0, 0, width, height}, ui::Color::rgba(0x00000066));
    r.draw_shadow(box, ui::Corners::all(16), 16, ui::Color::rgba(0x00000055));
    r.draw_box(box, {.fill = palette.panel,
                     .radius = ui::Corners::all(16),
                     .border_width = 1,
                     .border = mix_color(palette.panel, palette.accent, .35F)});
    if (auto* frame = ui::AccessibleFrame::current())
        frame->dialog("Settings", box);
    r.draw_text("Settings", box.x + 20, box.y + 14, compact ? 18 : 24, palette.text, w - 100);
    if (!compact)
        r.draw_text("Make NoTaker your own", box.x + 20, box.y + 44, 12, palette.muted, w - 100);
    s.button_count = 0;
    auto button = [&](ui::Rect rect, const std::string& label, std::function<void()> action,
                      bool selected = false) {
        const auto index = s.button_count++;
        draw_button(rect, label, std::move(action), selected);
        if (index == s.focus && index >= 5)
            r.draw_box({rect.x - 2, rect.y - 2, rect.width + 4, rect.height + 4},
                       {.fill = ui::Color::rgba(0),
                        .radius = ui::Corners::all(10),
                        .border_width = 1,
                        .border = palette.accent});
    };
    const char* pages[] = {"Library", "Appearance", "History", "Keys", "Code"};
    const Icon page_icons[] = {Icon::notebook, Icon::palette, Icon::history, Icon::keyboard,
                               Icon::source};
    const float row_height = std::min(36.F, s.navigation.height / 5);
    r.fill_rect({s.navigation.right() + 7, s.navigation.y, 1, s.navigation.height},
                mix_color(palette.panel, palette.muted, .25F));
    if (auto* frame = ui::AccessibleFrame::current()) {
        rummage::core::AccessibleNode navigation;
        navigation.id = "settings-pages";
        navigation.name = "Settings pages";
        navigation.role = rummage::core::AccessibleRole::list;
        navigation.bounds = ui::AccessibleFrame::bounds(s.navigation);
        frame->add(std::move(navigation));
    }
    for (int i = 0; i < 5; ++i) {
        const ui::Rect row{s.navigation.x, s.navigation.y + i * row_height, navigation_width,
                           row_height};
        const bool selected = static_cast<int>(s.tab) == i;
        auto* frame = ui::AccessibleFrame::current();
        const auto nodes = frame ? frame->nodes.size() : 0;
        r.push_clip(row);
        button(
            row, pages[i],
            [&s, i] {
                s.tab = static_cast<SettingsTab>(i);
                s.scroll = 0;
                s.focus = i;
                s.recording.clear();
                s.error.clear();
            },
            selected);
        r.pop_clip();
        if (frame && frame->nodes.size() > nodes) {
            auto& node = frame->nodes.back();
            node.parent = "settings-pages";
            node.role = rummage::core::AccessibleRole::list_item;
            node.focused = s.focus == i;
        }
        // Flat tree rows use the same hit targets and keyboard focus as the
        // settings controls, with a persistent selection in the left pane.
        r.fill_rect(row, selected ? mix_color(palette.panel, palette.accent, .16F) : palette.panel);
        if (selected)
            r.fill_rect({row.x, row.y + 2, 3, row.height - 4}, palette.accent);
        const bool show_icon = navigation_width >= 125 && row.height >= 26;
        if (show_icon)
            draw_icon(r, {row.x + 12, row.y + (row.height - 18) / 2, 18, 18}, page_icons[i],
                      selected ? palette.accent : palette.muted, palette.icon_style);
        const float label_x = show_icon ? 40 : 10;
        r.draw_text(pages[i], row.x + label_x, row.y + (row.height - 14) / 2, 12,
                    selected ? palette.accent : palette.text, row.width - label_x - 4);
        if (s.focus == i)
            r.draw_box(row,
                       {.fill = ui::Color::rgba(0), .border_width = 1, .border = palette.accent});
    }
    r.push_clip(s.body);
    const float x = s.body.x, y = s.body.y - s.scroll, inner = s.body.width;
    auto row = [&](float offset, const std::string& label, std::function<void()> action,
                   bool selected = false) {
        ui::Rect rect{x, y + offset, inner, 32};
        if (rect.y >= s.body.y && rect.bottom() <= s.body.bottom())
            button(rect, label, std::move(action), selected);
        else if (!rect.intersect(s.body).empty()) {
            draw_control(r, rect, palette, selected);
            r.draw_text(label, x + 10, rect.y + 7, 12, palette.text, inner - 20);
        }
    };
    auto text = [&](float offset, const std::string& label, bool heading = false) {
        r.draw_text(label, x + 2, y + offset, heading ? 16 : 12,
                    heading ? palette.text : palette.muted, inner - 4);
    };
    if (s.tab == SettingsTab::library) {
        text(0, "Notes folder", true);
        text(30, s.current_library.string());
        row(64, "Open another library…", [emit] { emit({SettingsActionKind::OpenLibrary, {}}); });
        text(106, "Open existing notes, or start an empty library.");
        row(138, "Move this library…", [emit] { emit({SettingsActionKind::MoveLibrary, {}}); });
        text(180, "Notes, attachments and history move together.");
        text(204, "Original folder kept as a backup.");
        if (s.change) {
            text(238,
                 std::string(s.change->move ? "Move to: " : "Open: ") + s.change->path.string());
            row(272, "Keep current folder",
                [emit] { emit({SettingsActionKind::ClearLibrary, {}}); });
        } else {
            text(242, "Sets the default for future launches.");
            text(266, "Pending edits are saved before switching.");
        }
    } else if (s.tab == SettingsTab::appearance) {
        row(0, "Colours and transparency…", [emit] { emit({SettingsActionKind::Theme, {}}); });
        text(46, "Icon style", true);
        for (std::size_t i = 0; i < icon_styles.size(); ++i) {
            const auto choice = icon_styles[i];
            const float top = 78 + i * 40;
            row(
                top, choice.label, [&s, choice] { s.draft.icons = choice.style; },
                s.draft.icons == choice.style);
            float ix = x + inner - 100;
            for (auto icon : {Icon::new_note, Icon::settings, Icon::preview}) {
                draw_icon(r, {ix, y + top + 6, 20, 20}, icon, palette.text, choice.style);
                ix += 28;
            }
        }
        row(
            212, std::string("Format as you type: ") + (s.draft.format_as_you_type ? "On" : "Off"),
            [&s] { s.draft.format_as_you_type = !s.draft.format_as_you_type; },
            s.draft.format_as_you_type);
    } else if (s.tab == SettingsTab::history) {
        text(0, "Revision retention", true);
        text(30, "Per note. Zero means unlimited.");
        row(64,
            "Maximum revisions: " +
                (s.limits.max_revisions ? std::to_string(s.limits.max_revisions) : "Unlimited"),
            [emit] { emit({SettingsActionKind::RevisionLimit, {}}); });
        row(108,
            "Maximum age (days): " +
                (s.limits.max_age_days ? std::to_string(s.limits.max_age_days) : "Unlimited"),
            [emit] { emit({SettingsActionKind::AgeLimit, {}}); });
        text(158, "Old revisions deleted at next checkpoint.");
        text(184, "Newest revision always kept.");
        text(210, "Notes and recovery copies stay intact.");
        row(240, "Keep unlimited history", [&s] { s.limits = {}; });
    } else if (s.tab == SettingsTab::code) {
        text(0, "Language formatters", true);
        text(28, "Read code from stdin; write formatted code to stdout.");
        text(48, "Clear a command to remove it. Save to apply changes.");
        if (!s.tools_error.empty()) {
            text(80, "Cannot edit tools.json: " + s.tools_error);
            row(112, "Reload tools.json",
                [emit] { emit({SettingsActionKind::RefreshFormatters, {}}); });
        } else {
            row(76, "Add language…", [emit] { emit({SettingsActionKind::AddFormatter, {}}); });
            row(116, "Scan for formatters",
                [emit] { emit({SettingsActionKind::ScanFormatters, {}}); });
            text(158, s.scan_status.empty()
                          ? "Scan adds installed tools; keeps your existing choices."
                          : s.scan_status);
            if (s.formatters.empty())
                text(188, "No formatters added. Scan or add a language to get started.");
            float offset = 196;
            for (const auto& formatter : s.formatters) {
                row(offset, formatter.language + "  ·  " + formatter.command,
                    [emit, language = formatter.language] {
                        emit({SettingsActionKind::EditFormatter, language});
                    });
                text(offset + 36, std::string(formatter.custom ? "Custom · " : "Detected · ") +
                                      formatter.status);
                offset += 64;
            }
        }
    } else {
        text(0, "Keyboard shortcuts", true);
        text(28, s.recording.empty() ? "Choose an action, then press new keys."
                                     : "Press keys. Esc cancels; Backspace disables.");
        row(58, "Restore default shortcuts", [&s] {
            s.draft.shortcuts = default_shortcuts();
            s.recording.clear();
            s.error.clear();
        });
        float offset = 106;
        for (const auto& action : shortcut_actions()) {
            auto binding = s.draft.shortcuts.at(action.id);
            std::string label = std::string(action.label) + "  ·  " +
                                (s.recording == action.id
                                     ? "Press keys…"
                                     : (binding.empty() ? "Disabled" : shortcut_label(binding)));
            row(
                offset, label,
                [emit, id = std::string(action.id)] {
                    emit({SettingsActionKind::CaptureShortcut, id});
                },
                s.recording == action.id);
            offset += 40;
        }
    }
    r.pop_clip();
    if (s.max_scroll > 0) {
        const float track = s.body.height, thumb = std::max(16.F, track * track / content);
        r.draw_box(
            {box.right() - 9, s.body.y + (track - thumb) * s.scroll / s.max_scroll, 3, thumb},
            {.fill = palette.muted, .radius = ui::Corners::all(1.5F)});
    }
    if (!s.error.empty())
        r.draw_text(s.error, box.x + 16, box.bottom() - (compact ? 54 : 70), 12, palette.error,
                    w - 32);
    button({box.x + 16, box.bottom() - 40, 78, 28}, "Cancel",
           [emit] { emit({SettingsActionKind::Close, {}}); });
    button(
        {box.right() - 154, box.bottom() - 40, 138, 28},
        s.saving ? "Saving…" : (s.change ? "Save and switch" : "Save settings"),
        [emit] { emit({SettingsActionKind::Save, {}}); }, true);
}
}  // namespace notaker
