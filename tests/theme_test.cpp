#include "app/theme.hpp"

#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace notaker;

namespace {
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

void rejects(const std::function<void()>& action, const char* message) {
    try {
        action();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}
}  // namespace

int main() {
    try {
        auto defaults = parse_theme_settings(nlohmann::json::object());
        require(defaults.active == "Dark" && theme_appearance(defaults).opacity == 1,
                "Default dark opaque theme");
        require(parse_theme_settings(nlohmann::json::object(), true).active == "Light",
                "Old light preference retained");
        auto legacy = parse_theme_settings(
            {{"background", "#123456"}, {"accent", "#abcdef"}, {"extension", {{"note", 7}}}}, true);
        require(legacy.active == "Custom" && theme_appearance(legacy).light,
                "Legacy flat colors imported with light base");
        require(theme_color_hex(theme_appearance(legacy).palette.background) == "#123456",
                "Legacy colors retained");
        auto encoded = serialize_theme_settings(legacy);
        require(encoded["extension"]["note"] == 7 && !encoded.contains("background"),
                "Unknown root fields retained with normalized known data");
        auto roundtrip = parse_theme_settings(encoded);
        require(theme_color_hex(theme_appearance(roundtrip).palette.accent) == "#ABCDEF",
                "Custom colors survive JSON roundtrip");
        select_theme(roundtrip, "Dark");
        rejects([&] { set_theme_opacity(roundtrip, .65F); },
                "Direct builtin edits cannot create an implicit theme");
        require(roundtrip.active == "Dark" && roundtrip.sets.size() == 1,
                "Rejected builtin edit leaves sets unchanged");
        create_theme(roundtrip, "Explicit copy");
        set_theme_opacity(roundtrip, .65F);
        require(std::abs(theme_appearance(roundtrip).opacity - .65F) < .001F,
                "Background opacity applied");
        create_theme(roundtrip, "Ocean");
        set_theme_color(roundtrip, "background", "#001122");
        set_theme_color(roundtrip, "text", "#ddeeff");
        const auto ocean = theme_appearance(roundtrip);
        require(
            ocean.name == "Ocean" && ocean.palette.text.a == 1 && ocean.palette.background.a == 1,
            "Opacity is separate from foreground palette alpha");
        require(theme_color_hex(ocean.palette.background) == "#001122" && ocean.opacity == .65F,
                "Named set edits clone selected appearance");
        encoded = serialize_theme_settings(roundtrip);
        encoded["sets"]["Ocean"]["vendor"] = 123;
        encoded["sets"]["Ocean"]["colors"]["future-role"] = {{"example", true}};
        roundtrip = parse_theme_settings(encoded);
        set_theme_color(roundtrip, "accent", "#aabbcc");
        encoded = serialize_theme_settings(roundtrip);
        require(encoded["sets"]["Ocean"]["vendor"] == 123 &&
                    encoded["sets"]["Ocean"]["colors"]["future-role"]["example"] == true,
                "Unknown per-set and colour extensions retained");
        reset_theme(roundtrip);
        require(theme_appearance(roundtrip).opacity == 1 &&
                    theme_color_hex(theme_appearance(roundtrip).palette.background) ==
                        theme_color_hex(Palette{}.background),
                "Reset restores base palette and opacity");
        encoded = serialize_theme_settings(roundtrip);
        require(!encoded["sets"]["Ocean"]["colors"].contains("background"),
                "Reset does not resurrect stale known extension fields");
        const auto before = serialize_theme_settings(roundtrip);
        rejects([&] { set_theme_color(roundtrip, "background", "#11223344"); },
                "RGBA rejected; separate opacity is required");
        rejects([&] { set_theme_color(roundtrip, "not-a-role", "#112233"); },
                "Unknown color role rejected");
        rejects([&] { set_theme_opacity(roundtrip, 1.1F); }, "Out of range opacity rejected");
        rejects([&] { select_theme(roundtrip, "missing"); }, "Unknown active theme rejected");
        rejects([&] { create_theme(roundtrip, "Ocean"); }, "Duplicate set names rejected");
        rejects([&] { create_theme(roundtrip, "Dark"); }, "Builtin names reserved");
        require(before == serialize_theme_settings(roundtrip),
                "Invalid edits leave settings unchanged");
        ThemeDraft draft;
        const auto original = serialize_theme_settings(draft.settings);
        draft.color("background", "#123456");
        draft.opacity(.4F);
        require(draft.modified && draft.settings.sets.empty() &&
                    serialize_theme_settings(draft.settings) == original &&
                    draft.appearance().name == "Dark" && draft.appearance().opacity == .4F &&
                    theme_color_hex(draft.appearance().palette.background) == "#123456",
                "Draft previews never add a theme or mutate saved settings");
        rejects([&] { (void)draft.save(); }, "Edited builtin requires an explicit save name");
        require(draft.modified && serialize_theme_settings(draft.settings) == original,
                "Rejected save preserves working preview and saved settings");
        ThemeDraft discarded(draft.settings);
        require(!discarded.modified && discarded.appearance().opacity == 1 &&
                    discarded.settings.sets.empty(),
                "Rebuilding a draft discards preview changes");
        auto saved = draft.save("Night glass");
        require(saved.active == "Night glass" && saved.sets.size() == 1 &&
                    saved.sets.at("Night glass").opacity == .4F && !draft.modified,
                "Only an explicit named save creates the edited builtin copy");
        const auto saved_json = serialize_theme_settings(saved);
        draft.color("accent", "#abcdef");
        require(draft.modified && serialize_theme_settings(draft.settings) == saved_json,
                "Editing a custom set leaves its saved colours untouched");
        draft.select("Light");
        require(!draft.modified && draft.appearance().light && draft.appearance().opacity == 1,
                "Selecting a theme discards the prior unsaved working changes");
        saved = draft.save();
        require(saved.active == "Light" && saved.sets.size() == 1,
                "Saving unchanged builtin only selects it");
        draft.color("text", theme_color_hex(Palette::light().text));
        draft.opacity(1);
        require(!draft.modified && draft.save().active == "Light",
                "No-op builtin edits do not require creating a colour set");
        draft.opacity(.75F);
        draft.save("Light glass");
        draft.color("accent", "#010203");
        saved = draft.save();
        require(saved.sets.size() == 2 && !draft.modified &&
                    saved.sets.at("Light glass").colors.at("accent") == "#010203",
                "Save without a name updates an existing custom set");
        const auto before_invalid = serialize_theme_settings(draft.settings);
        const auto working_accent = theme_color_hex(draft.appearance().palette.accent);
        rejects([&] { draft.color("accent", "#12345678"); }, "Draft rejects RGBA");
        rejects([&] { draft.color("unknown", "#123456"); }, "Draft rejects unknown colour role");
        rejects([&] { draft.opacity(-.01F); }, "Draft rejects negative opacity");
        rejects([&] { draft.opacity(std::numeric_limits<float>::quiet_NaN()); },
                "Draft rejects non-finite opacity");
        rejects([&] { draft.select("Missing"); }, "Draft rejects missing selection");
        for (const auto& name : {"Dark", "Light", "Night glass", "Light glass", " bad ", "bad\n"})
            rejects([&] { (void)draft.save(name); },
                    "Draft rejects invalid or duplicate save name");
        require(!draft.modified && serialize_theme_settings(draft.settings) == before_invalid &&
                    theme_color_hex(draft.appearance().palette.accent) == working_accent,
                "Invalid draft operations preserve both saved and working settings");
        draft.reset();
        require(draft.modified && draft.appearance().opacity == 1 &&
                    serialize_theme_settings(draft.settings) == before_invalid,
                "Reset previews base defaults without mutating saved custom sets");
        draft.save();
        saved = draft.erase();
        require(saved.active == "Light" && saved.sets.size() == 1 && !draft.modified,
                "Deleting light-based custom selects Light and discards working edits");
        draft.select("Night glass");
        draft.opacity(.1F);
        saved = draft.erase();
        require(saved.active == "Dark" && saved.sets.empty() && !draft.modified &&
                    draft.appearance().opacity == 1,
                "Deleting final custom leaves no orphan sets and selects Dark");
        rejects([&] { (void)draft.erase(); }, "Builtin themes cannot be deleted");
        require(serialize_theme_settings(draft.settings) == original,
                "Rejected builtin deletion preserves settings");

        auto extended = parse_theme_settings(encoded);
        ThemeDraft extensions(extended);
        extensions.color("text", "#112233");
        auto edited_extensions = serialize_theme_settings(extensions.save());
        require(edited_extensions["extension"]["note"] == 7 &&
                    edited_extensions["sets"]["Ocean"]["vendor"] == 123 &&
                    edited_extensions["sets"]["Ocean"]["colors"]["future-role"]["example"] == true,
                "Draft updates preserve unknown root, set and colour extensions");
        extensions.reset();
        edited_extensions = serialize_theme_settings(extensions.save());
        require(!edited_extensions["sets"]["Ocean"]["colors"].contains("text") &&
                    edited_extensions["sets"]["Ocean"]["colors"].contains("future-role"),
                "Draft reset removes known overrides and retains extension colours");
        for (const auto& invalid : std::vector<nlohmann::json>{
                 nullptr,
                 {{"background", "red"}},
                 {{"background", 17}},
                 {{"opacity", -1}},
                 {{"active", "Missing"}},
                 {{"sets", nlohmann::json::array()}},
                 {{"version", 2}},
                 {{"sets", {{"Dark", nlohmann::json::object()}}}},
                 {{"active", "X"}, {"sets", {{"X", {{"opacity", 1.000000001}}}}}},
                 {{"active", "X"}, {"sets", {{"X", {{"base", "unknown"}}}}}},
                 {{"active", "X"}, {"sets", {{"X", {{"colors", {{"text", false}}}}}}}}})
            rejects([&] { (void)parse_theme_settings(invalid); }, "Invalid theme JSON accepted");
        std::cout << "Theme drafts, explicit save/delete, migration, roundtrip and validation "
                     "checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
