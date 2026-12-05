#pragma once

#include <notaker/library.hpp>

#include "preferences.hpp"
#include "task_view.hpp"

namespace notaker {
enum class SettingsTab { library, appearance, history, shortcuts };
enum class SettingsActionKind {
    Close,
    Save,
    OpenLibrary,
    MoveLibrary,
    ClearLibrary,
    Theme,
    RevisionLimit,
    AgeLimit,
    CaptureShortcut
};

struct SettingsAction {
    SettingsActionKind kind;
    std::string value;
};

struct SettingsViewState {
    SettingsTab tab{SettingsTab::library};
    Preferences draft;
    HistoryLimits limits;
    std::filesystem::path current_library;
    std::optional<LibraryChange> change;
    std::string error, recording;
    bool saving{};
    float scroll{}, max_scroll{};
    int focus{-1}, button_count{};
    ui::Rect bounds{}, body{};
};

using SettingsEmit = std::function<void(SettingsAction)>;
void draw_settings_view(SettingsViewState&, ui::Renderer&, const Palette&, float width,
                        float height, const TaskViewButton&, const SettingsEmit&);
}  // namespace notaker
