#pragma once

#include <notaker/library.hpp>

#include "preferences.hpp"
#include "task_view.hpp"

namespace notaker {
enum class SettingsTab { library, appearance, history, shortcuts, code };
enum class SettingsActionKind {
    Close,
    Save,
    OpenLibrary,
    MoveLibrary,
    ClearLibrary,
    Theme,
    RevisionLimit,
    AgeLimit,
    CaptureShortcut,
    AddFormatter,
    EditFormatter,
    ScanFormatters,
    RefreshFormatters
};

struct SettingsAction {
    SettingsActionKind kind;
    std::string value;
};

struct SettingsViewState {
    struct FormatterRow {
        std::string language, command, status;
        bool custom{}, available{};
    };
    SettingsTab tab{SettingsTab::library};
    Preferences draft;
    HistoryLimits limits;
    std::filesystem::path current_library;
    std::optional<LibraryChange> change;
    std::string error, recording;
    std::string tools_original, tools_error, scan_status;
    nlohmann::json tools_config = nlohmann::json::object();
    std::vector<FormatterRow> formatters;
    bool tools_changed{};
    bool saving{};
    float scroll{}, max_scroll{};
    int focus{-1}, button_count{};
    ui::Rect bounds{}, navigation{}, body{};
};

using SettingsEmit = std::function<void(SettingsAction)>;
void draw_settings_view(SettingsViewState&, ui::Renderer&, const Palette&, float width,
                        float height, const TaskViewButton&, const SettingsEmit&);
}  // namespace notaker
