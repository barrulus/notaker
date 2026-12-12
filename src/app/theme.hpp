#pragma once

#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

#include "editor/editor.hpp"

namespace notaker {
struct ThemeRole {
    const char* key;
    const char* label;
    ui::Color Palette::* color;
};

const std::vector<ThemeRole>& theme_roles();

struct ThemeSet {
    bool light{};
    float opacity{1};
    std::map<std::string, std::string> colors;
    nlohmann::json extra = nlohmann::json::object();
};

struct ThemeSettings {
    // Runtime-only external palette: never serialized into the user's colour sets.
    std::optional<ThemeSet> noctalia;
    std::string noctalia_status;
    std::string active{"Dark"};
    std::map<std::string, ThemeSet> sets;
    nlohmann::json extra = nlohmann::json::object();
};

struct ThemeAppearance {
    Palette palette;
    bool light{};
    float opacity{1};
    std::string name;
};

// Rejects invalid input before returning settings. Legacy flat colours become a
// named Custom set; unrecognized extension fields survive serialization.
ThemeSettings parse_theme_settings(const nlohmann::json&, bool fallback_light = false);
nlohmann::json serialize_theme_settings(const ThemeSettings&);
ThemeAppearance theme_appearance(const ThemeSettings&);
std::vector<std::string> theme_names(const ThemeSettings&);
std::string theme_color_hex(ui::Color);
void select_theme(ThemeSettings&, const std::string& name);
// Clones the currently selected appearance, selects the new set, rejects duplicates.
void create_theme(ThemeSettings&, const std::string& name);
// Direct edits require an explicitly created custom set; use ThemeDraft for previews.
void set_theme_color(ThemeSettings&, const std::string& role, const std::string& color);
void set_theme_opacity(ThemeSettings&, float opacity);
// Restores the active custom set's base palette and full opacity; keeps its name.
void reset_theme(ThemeSettings&);

// Working changes stay separate from saved sets until an explicit save.
struct ThemeDraft {
    ThemeSettings settings;
    ThemeSet working;
    bool modified{};

    explicit ThemeDraft(const ThemeSettings& = {});
    ThemeAppearance appearance() const;
    void select(const std::string&);
    void color(const std::string& role, const std::string& color);
    void opacity(float);
    void reset();
    ThemeSettings save(const std::string& name = {});
    ThemeSettings erase();
};
}  // namespace notaker
