#include "app/preferences.hpp"

#include <iostream>
#include <stdexcept>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace notaker;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class F>
void rejects(F action) {
    bool rejected{};
    try {
        action();
    } catch (const std::exception&) {
        rejected = true;
    }
    require(rejected, "Invalid preference accepted");
}

int main() {
    try {
        Preferences p;
        require(shortcut_action(p.shortcuts, {.keysym = XKB_KEY_N,
                                              .modifiers = {.ctrl = true, .shift = true}}) ==
                    "new_notebook",
                "Shifted shortcut is normalised");
        require(shortcut_action(p.shortcuts, {.keysym = XKB_KEY_F2, .modifiers = {.alt = true}})
                    .empty(),
                "Extra modifiers cannot activate an action");
        set_shortcut(p.shortcuts, "rename", "Ctrl+Alt+e");
        require(shortcut_action(p.shortcuts, {.keysym = XKB_KEY_F2}).empty(),
                "Old shortcut stopped working after rebind");
        require(shortcut_action(p.shortcuts,
                                {.keysym = XKB_KEY_e, .modifiers = {.ctrl = true, .alt = true}}) ==
                    "rename",
                "New shortcut activates the intended action");
        rejects([&] { set_shortcut(p.shortcuts, "save", "Ctrl+Alt+e"); });
        for (const auto* chord :
             {"Ctrl+c", "Ctrl+Shift+z", "Escape", "n", "Shift+n", "Ctrl+NoSuchKey", "Ctrl+Shift_L"})
            rejects([&] { set_shortcut(p.shortcuts, "save", chord); });
        set_shortcut(p.shortcuts, "rename", "");
        require(shortcut_action(p.shortcuts,
                                {.keysym = XKB_KEY_e, .modifiers = {.ctrl = true, .alt = true}})
                    .empty(),
                "Disabled shortcut does not dispatch");
        auto json = serialize_preferences(p);
        json["shortcuts"]["new_note"] = "Ctrl+s";
        json["shortcuts"]["save"] = "Ctrl+n";
        auto loaded = parse_preferences(json);
        require(
            loaded.shortcuts.at("save") == "Ctrl+n" && loaded.shortcuts.at("new_note") == "Ctrl+s",
            "Swapped shortcuts roundtrip without false conflicts");
        require(parse_preferences(serialize_preferences(loaded)).shortcuts == loaded.shortcuts,
                "Shortcuts survive restart");
        auto legacy = serialize_preferences(loaded);
        for (const auto* added : {"formatted_edit", "bold", "italic", "edit_link"})
            legacy["shortcuts"].erase(added);
        legacy["shortcuts"]["rename"] = "Ctrl+b";
        const auto upgraded = parse_preferences(legacy);
        require(
            upgraded.shortcuts.at("rename") == "Ctrl+b" && upgraded.shortcuts.at("bold").empty(),
            "Saved bindings take precedence over newly introduced formatting defaults");
        legacy["shortcuts"].erase("formatting_menu");
        legacy["shortcuts"]["rename"] = "F10";
        const auto toolbar_upgrade = parse_preferences(legacy);
        require(toolbar_upgrade.shortcuts.at("rename") == "F10" &&
                    toolbar_upgrade.shortcuts.at("formatting_menu").empty(),
                "Toolbar default displaced an existing F10 binding");
        require(shortcut_action(default_shortcuts(), {.keysym = XKB_KEY_F10}) == "formatting_menu",
                "F10 opens formatting by default");
        require(shortcut_action(default_shortcuts(),
                                {.keysym = XKB_KEY_plus,
                                 .modifiers = {.ctrl = true, .shift = true}}) == "text_larger",
                "Ctrl plus alias");
        require(shortcut_action(default_shortcuts(), {.keysym = XKB_KEY_KP_Enter,
                                                      .modifiers = {.ctrl = true}}) == "apply",
                "Keypad Enter alias");
        require(shortcut_action(default_shortcuts(), {.keysym = XKB_KEY_s,
                                                      .modifiers = {.ctrl = true},
                                                      .input_edit = rummage::ui::TextInputEdit{}})
                    .empty(),
                "IME commits cannot activate shortcuts");
        rejects([&] { normalized_library_path("relative/path"); });
        rejects([&] { normalized_library_path(""); });
        std::cout
            << "Shortcut rebinding, conflicts, reserved keys, aliases and persistence passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
