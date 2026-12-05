#pragma once

#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <rummage/ui/seat.hpp>
#include <string>
#include <vector>

#include "editor/icon_style.hpp"

namespace notaker {
struct ShortcutAction {
    const char* id;
    const char* label;
    const char* defaults;
};

const std::vector<ShortcutAction>& shortcut_actions();
using Shortcuts = std::map<std::string, std::string>;
Shortcuts default_shortcuts();
std::string shortcut_text(const rummage::ui::KeyEvent&);
std::string shortcut_label(const std::string&);
void set_shortcut(Shortcuts&, const std::string& action, const std::string& chord);
std::string shortcut_action(const Shortcuts&, const rummage::ui::KeyEvent&);

struct Preferences {
    IconStyle icons{IconStyle::outline};
    bool format_as_you_type{};
    Shortcuts shortcuts = default_shortcuts();
};

Preferences parse_preferences(const nlohmann::json&, Preferences fallback = {});
nlohmann::json serialize_preferences(const Preferences&);
void write_preferences(const std::filesystem::path&, const nlohmann::json&);
std::filesystem::path normalized_library_path(const std::string&);
std::filesystem::path default_library();
void set_default_library(const std::filesystem::path&);

struct LibraryChange {
    std::filesystem::path path;
    bool move{};
};
}  // namespace notaker
