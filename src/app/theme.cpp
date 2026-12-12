#include "theme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace notaker {
const std::vector<ThemeRole>& theme_roles() {
    static const std::vector<ThemeRole> roles{
        {"background", "Background", &Palette::background},
        {"panel", "Panels", &Palette::panel},
        {"raised", "Controls", &Palette::raised},
        {"text", "Text", &Palette::text},
        {"muted", "Secondary text", &Palette::muted},
        {"accent", "Accent", &Palette::accent},
        {"selection", "Selection", &Palette::selection},
        {"error", "Errors", &Palette::error},
        {"keyword", "Code keywords", &Palette::keyword},
        {"string", "Code strings", &Palette::string},
        {"number", "Code numbers", &Palette::number},
        {"type", "Code types", &Palette::type},
    };
    return roles;
}

namespace {
bool builtin(const std::string& name) {
    return name == "Dark" || name == "Light" || name == "Noctalia";
}

void validate_name(const std::string& name) {
    if (name.empty() || name.size() > 80 || name.front() == ' ' || name.back() == ' ' ||
        std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        throw std::invalid_argument(
            "Colour set names must be 1–80 characters without surrounding spaces or control "
            "characters");
    try {
        (void)nlohmann::json(name).dump();
    } catch (...) {
        throw std::invalid_argument("Colour set names must be UTF-8");
    }
}

ui::Color parse_color(const std::string& value) {
    if (value.size() != 7 || value[0] != '#' ||
        value.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
        throw std::invalid_argument("Colours must use #RRGGBB");
    return ui::Color::rgb(static_cast<std::uint32_t>(std::stoul(value.substr(1), nullptr, 16)));
}

void validate_opacity(float value) {
    if (!std::isfinite(value) || value < 0 || value > 1)
        throw std::invalid_argument("Background opacity must be between 0 and 1");
}

const ThemeRole* role_for(const std::string& key) {
    const auto& roles = theme_roles();
    auto found =
        std::find_if(roles.begin(), roles.end(), [&](const auto& role) { return key == role.key; });
    return found == roles.end() ? nullptr : &*found;
}

ThemeSet& editable(ThemeSettings& settings) {
    if (builtin(settings.active))
        throw std::invalid_argument("Save a named colour set before editing saved colours");
    return settings.sets.at(settings.active);
}

ThemeSet parse_set(const nlohmann::json& source, bool fallback_light) {
    if (!source.is_object())
        throw std::invalid_argument("Each colour set must be an object");
    ThemeSet set;
    set.extra = source;
    const auto base =
        source.value("base", fallback_light ? std::string("light") : std::string("dark"));
    if (base != "light" && base != "dark")
        throw std::invalid_argument("Colour set base must be light or dark");
    set.light = base == "light";
    if (source.contains("opacity")) {
        if (!source["opacity"].is_number())
            throw std::invalid_argument("Background opacity must be numeric");
        const auto opacity = source["opacity"].get<double>();
        if (!std::isfinite(opacity) || opacity < 0 || opacity > 1)
            throw std::invalid_argument("Background opacity must be between 0 and 1");
        set.opacity = static_cast<float>(opacity);
    }
    const auto colors = source.value("colors", nlohmann::json::object());
    if (!colors.is_object())
        throw std::invalid_argument("Colour set colors must be an object");
    for (const auto& role : theme_roles())
        if (colors.contains(role.key)) {
            if (!colors[role.key].is_string())
                throw std::invalid_argument("Colour values must be #RRGGBB strings");
            auto value = colors[role.key].get<std::string>();
            (void)parse_color(value);
            set.colors[role.key] = value;
        }
    return set;
}
}  // namespace

ThemeSettings parse_theme_settings(const nlohmann::json& source, bool fallback_light) {
    if (!source.is_object())
        throw std::invalid_argument("theme.json must contain an object");
    ThemeSettings result;
    result.active = fallback_light ? "Light" : "Dark";
    result.extra = source;
    if (source.contains("sets") || source.contains("active") || source.contains("version")) {
        if (source.contains("version") &&
            (!source["version"].is_number_integer() || source["version"] != 1))
            throw std::invalid_argument("Unsupported theme settings version");
        const auto sets = source.value("sets", nlohmann::json::object());
        if (!sets.is_object())
            throw std::invalid_argument("Theme sets must be an object");
        for (auto it = sets.begin(); it != sets.end(); ++it) {
            validate_name(it.key());
            if (builtin(it.key()))
                throw std::invalid_argument(
                    "Dark, Light and Noctalia are reserved colour set names");
            result.sets[it.key()] = parse_set(it.value(), fallback_light);
        }
        if (source.contains("active")) {
            if (!source["active"].is_string())
                throw std::invalid_argument("Active theme must be a name");
            result.active = source["active"].get<std::string>();
        }
    } else {
        nlohmann::json colors = nlohmann::json::object();
        for (const auto& role : theme_roles())
            if (source.contains(role.key))
                colors[role.key] = source[role.key];
        if (!colors.empty() || source.contains("opacity")) {
            nlohmann::json legacy{{"base", fallback_light ? "light" : "dark"}, {"colors", colors}};
            if (source.contains("opacity"))
                legacy["opacity"] = source["opacity"];
            result.sets["Custom"] = parse_set(legacy, fallback_light);
            result.active = "Custom";
        }
    }
    (void)theme_appearance(result);
    return result;
}

nlohmann::json serialize_theme_settings(const ThemeSettings& settings) {
    (void)theme_appearance(settings);
    auto result = settings.extra.is_object() ? settings.extra : nlohmann::json::object();
    for (const auto& role : theme_roles())
        result.erase(role.key);
    result.erase("opacity");
    result["version"] = 1;
    result["active"] = settings.active;
    auto sets = nlohmann::json::object();
    for (const auto& [name, set] : settings.sets) {
        validate_name(name);
        if (builtin(name))
            throw std::invalid_argument("Dark, Light and Noctalia are reserved colour set names");
        validate_opacity(set.opacity);
        auto value = set.extra.is_object() ? set.extra : nlohmann::json::object();
        auto colors = value.value("colors", nlohmann::json::object());
        if (!colors.is_object())
            colors = nlohmann::json::object();
        for (const auto& role : theme_roles())
            colors.erase(role.key);
        for (const auto& [key, color] : set.colors) {
            if (!role_for(key))
                throw std::invalid_argument("Unknown colour role: " + key);
            (void)parse_color(color);
            colors[key] = color;
        }
        value["base"] = set.light ? "light" : "dark";
        value["opacity"] = set.opacity;
        value["colors"] = colors;
        sets[name] = std::move(value);
    }
    result["sets"] = std::move(sets);
    return result;
}

ThemeAppearance theme_appearance(const ThemeSettings& settings) {
    if (settings.active == "Noctalia") {
        ThemeSettings resolved;
        resolved.active = "Resolved";
        resolved.sets[resolved.active] = settings.noctalia.value_or(ThemeSet{});
        auto appearance = theme_appearance(resolved);
        appearance.name = "Noctalia";
        return appearance;
    }
    if (builtin(settings.active))
        return {settings.active == "Light" ? Palette::light() : Palette{},
                settings.active == "Light", 1, settings.active};
    const auto found = settings.sets.find(settings.active);
    if (found == settings.sets.end())
        throw std::invalid_argument("Active colour set does not exist: " + settings.active);
    const auto& set = found->second;
    validate_opacity(set.opacity);
    auto palette = set.light ? Palette::light() : Palette{};
    for (const auto& [key, color] : set.colors) {
        auto* role = role_for(key);
        if (!role)
            throw std::invalid_argument("Unknown colour role: " + key);
        palette.*(role->color) = parse_color(color);
    }
    return {palette, set.light, set.opacity, settings.active};
}

std::vector<std::string> theme_names(const ThemeSettings& settings) {
    std::vector<std::string> result{"Dark", "Light", "Noctalia"};
    for (const auto& [name, set] : settings.sets) {
        (void)set;
        result.push_back(name);
    }
    return result;
}

std::string theme_color_hex(ui::Color color) {
    char text[8];
    auto component = [](float x) {
        return static_cast<unsigned>(std::lround(std::clamp(x, 0.F, 1.F) * 255));
    };
    std::snprintf(text, sizeof(text), "#%02X%02X%02X", component(color.r), component(color.g),
                  component(color.b));
    return text;
}

void select_theme(ThemeSettings& settings, const std::string& name) {
    if (!builtin(name) && !settings.sets.contains(name))
        throw std::invalid_argument("Colour set does not exist: " + name);
    settings.active = name;
}

void create_theme(ThemeSettings& settings, const std::string& name) {
    validate_name(name);
    if (builtin(name) || settings.sets.contains(name))
        throw std::invalid_argument("A colour set with that name already exists");
    const auto appearance = theme_appearance(settings);
    ThemeSet set;
    set.light = appearance.light;
    set.opacity = appearance.opacity;
    for (const auto& role : theme_roles())
        set.colors[role.key] = theme_color_hex(appearance.palette.*(role.color));
    settings.sets.emplace(name, std::move(set));
    settings.active = name;
}

void set_theme_color(ThemeSettings& settings, const std::string& role, const std::string& color) {
    if (!role_for(role))
        throw std::invalid_argument("Unknown colour role: " + role);
    auto parsed = parse_color(color);
    editable(settings).colors[role] = theme_color_hex(parsed);
}

void set_theme_opacity(ThemeSettings& settings, float opacity) {
    validate_opacity(opacity);
    editable(settings).opacity = opacity;
}

void reset_theme(ThemeSettings& settings) {
    if (builtin(settings.active))
        return;
    auto& set = settings.sets.at(settings.active);
    set.colors.clear();
    set.opacity = 1;
}

namespace {
ThemeSet selected_set(const ThemeSettings& settings) {
    if (!builtin(settings.active))
        return settings.sets.at(settings.active);
    if (settings.active == "Noctalia")
        return settings.noctalia.value_or(ThemeSet{});
    ThemeSet result;
    result.light = settings.active == "Light";
    return result;
}

ThemeAppearance set_appearance(const ThemeSet& set, const std::string& name) {
    ThemeSettings preview;
    preview.active = "Preview";
    preview.sets[preview.active] = set;
    auto result = theme_appearance(preview);
    result.name = name;
    return result;
}

bool draft_differs(const ThemeDraft& draft) {
    const auto saved = theme_appearance(draft.settings);
    const auto current = draft.appearance();
    if (saved.light != current.light || saved.opacity != current.opacity)
        return true;
    for (const auto& role : theme_roles())
        if (theme_color_hex(saved.palette.*(role.color)) !=
            theme_color_hex(current.palette.*(role.color)))
            return true;
    return false;
}
}  // namespace

ThemeDraft::ThemeDraft(const ThemeSettings& source) : settings(source) {
    (void)serialize_theme_settings(settings);
    working = selected_set(settings);
}

ThemeAppearance ThemeDraft::appearance() const { return set_appearance(working, settings.active); }

void ThemeDraft::select(const std::string& name) {
    auto next = settings;
    select_theme(next, name);
    auto next_working = selected_set(next);
    settings = std::move(next);
    working = std::move(next_working);
    modified = false;
}

void ThemeDraft::color(const std::string& role, const std::string& color) {
    if (!role_for(role))
        throw std::invalid_argument("Unknown colour role: " + role);
    const auto value = theme_color_hex(parse_color(color));
    working.colors[role] = value;
    modified = draft_differs(*this);
}

void ThemeDraft::opacity(float value) {
    validate_opacity(value);
    working.opacity = value;
    modified = draft_differs(*this);
}

void ThemeDraft::reset() {
    if (settings.active == "Noctalia") {
        working = selected_set(settings);
        modified = false;
        return;
    }
    working.colors.clear();
    working.opacity = 1;
    modified = draft_differs(*this);
}

ThemeSettings ThemeDraft::save(const std::string& name) {
    auto next = settings;
    if (!name.empty()) {
        validate_name(name);
        if (builtin(name) || next.sets.contains(name))
            throw std::invalid_argument("A colour set with that name already exists");
        next.sets.emplace(name, working);
        next.active = name;
    } else if (builtin(next.active)) {
        if (modified || draft_differs(*this))
            throw std::invalid_argument(
                "Name the colour set before saving edited built-in colours");
    } else {
        next.sets.at(next.active) = working;
    }
    (void)serialize_theme_settings(next);
    settings = std::move(next);
    working = selected_set(settings);
    modified = false;
    return settings;
}

ThemeSettings ThemeDraft::erase() {
    if (builtin(settings.active))
        throw std::invalid_argument("Built-in colour sets cannot be deleted");
    auto next = settings;
    const bool light = next.sets.at(next.active).light;
    next.sets.erase(next.active);
    next.active = light ? "Light" : "Dark";
    settings = std::move(next);
    working = selected_set(settings);
    modified = false;
    return settings;
}
}  // namespace notaker
