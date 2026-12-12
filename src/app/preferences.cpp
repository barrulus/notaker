#include "preferences.hpp"

#include <algorithm>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <notaker/library.hpp>
#include <stdexcept>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace notaker {
namespace fs = std::filesystem;

const std::vector<ShortcutAction>& shortcut_actions() {
    static const std::vector<ShortcutAction> actions{
        {"settings", "Open settings", "Ctrl+comma"},
        {"new_note", "New note", "Ctrl+n"},
        {"new_notebook", "New notebook", "Ctrl+Shift+n"},
        {"new_source", "New source file", "Ctrl+Alt+n"},
        {"new_section", "New notebook section", "Ctrl+Alt+s"},
        {"new_subpage", "New subpage", "Ctrl+Shift+Return"},
        {"sections", "Choose notebook section", "Ctrl+Alt+o"},
        {"page_actions", "Organise current page", "Ctrl+Alt+p"},
        {"save", "Save checkpoint", "Ctrl+s"},
        {"scratch", "Open scratch", "Ctrl+j"},
        {"preview", "Formatted page / source", "Ctrl+p"},
        {"formatted_edit", "Live edit / read", "Ctrl+Shift+p"},
        {"bold", "Bold selected text", "Ctrl+b"},
        {"italic", "Italic selected text", "Ctrl+i"},
        {"edit_link", "Edit selected text link", "Ctrl+k"},
        {"insert_table", "Insert table", "Ctrl+Alt+i"},
        {"rename", "Edit note title", "F2"},
        {"search", "Search all notes", "Ctrl+f"},
        {"find", "Find in note", "Ctrl+Shift+f"},
        {"replace", "Replace in note", "Ctrl+Shift+h"},
        {"history", "Revision history", "Ctrl+h"},
        {"reload", "Reload from disk", "Ctrl+r"},
        {"new_task", "New task", "Ctrl+Alt+t"},
        {"tasks", "Task list", "Ctrl+Shift+t"},
        {"calendar", "Calendar", "Ctrl+Shift+d"},
        {"next_notebook", "Next notebook", "Ctrl+Tab"},
        {"previous_notebook", "Previous notebook", "Ctrl+Shift+Tab"},
        {"check", "Check code", "F5"},
        {"format", "Format all code blocks", "F6"},
        {"lsp_check", "Language-server check", "Ctrl+F5"},
        {"lsp_format", "Language-server format", "Ctrl+F6"},
        {"diagnostics", "Automatic diagnostics", "Ctrl+F7"},
        {"apply", "Apply preview", "Ctrl+Return"},
        {"copy_code", "Copy code without fences", "Ctrl+Alt+c"},
        {"paste_code", "Paste as code block", "Ctrl+Shift+v"},
        {"theme", "Toggle light / dark", "Ctrl+t"},
        {"text_larger", "Increase text size", "Ctrl+plus"},
        {"text_smaller", "Decrease text size", "Ctrl+minus"},
        {"help", "Keyboard shortcuts", "F1"},
        {"close", "Close window", "Ctrl+w"},
        {"quit", "Quit application", "Ctrl+q"},
        {"formatting_menu", "All Markdown formatting", "F10"},
    };
    return actions;
}

namespace {
rummage::ui::KeyEvent parse_chord(const std::string& chord) {
    rummage::ui::KeyEvent event;
    std::size_t offset = 0;
    while (true) {
        auto plus = chord.find('+', offset);
        if (plus == std::string::npos)
            break;
        auto part = chord.substr(offset, plus - offset);
        if (part == "Ctrl")
            event.modifiers.ctrl = true;
        else if (part == "Shift")
            event.modifiers.shift = true;
        else if (part == "Alt")
            event.modifiers.alt = true;
        else if (part == "Super")
            event.modifiers.super = true;
        else
            throw std::invalid_argument("Use Ctrl, Shift, Alt or Super modifiers");
        offset = plus + 1;
    }
    event.keysym = xkb_keysym_from_name(chord.substr(offset).c_str(), XKB_KEYSYM_CASE_INSENSITIVE);
    if (!event.keysym)
        throw std::invalid_argument("Unrecognised shortcut key");
    return event;
}

bool modifier(xkb_keysym_t key) {
    return (key >= XKB_KEY_Shift_L && key <= XKB_KEY_Hyper_R) || key == XKB_KEY_ISO_Level3_Shift;
}

void validate_chord(const std::string& chord) {
    if (chord.empty())
        return;
    const auto e = parse_chord(chord);
    if (modifier(e.keysym) || e.keysym == XKB_KEY_Escape ||
        (!e.modifiers.ctrl && !e.modifiers.alt && !e.modifiers.super &&
         !(e.keysym >= XKB_KEY_F1 && e.keysym <= XKB_KEY_F35)))
        throw std::invalid_argument(
            "Use a modifier with a key, or a function key. Escape is reserved.");
    const auto canonical = shortcut_text(e);
    for (const auto* reserved :
         {"Ctrl+a", "Ctrl+c", "Ctrl+x", "Ctrl+v", "Ctrl+z", "Ctrl+y", "Ctrl+Shift+z", "Ctrl+Left",
          "Ctrl+Right", "Ctrl+Home", "Ctrl+End", "Ctrl+BackSpace", "Ctrl+Delete", "Ctrl+Shift+Left",
          "Ctrl+Shift+Right", "Ctrl+Shift+Home", "Ctrl+Shift+End"})
        if (canonical == reserved)
            throw std::invalid_argument("That shortcut is reserved for text editing");
}

fs::path global_settings_path() {
    const char* config = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    const auto base = config && fs::path(config).is_absolute()
                          ? fs::path(config)
                          : fs::path(home ? home : ".") / ".config";
    return base / "notaker" / "settings.json";
}
}  // namespace

std::string shortcut_text(const rummage::ui::KeyEvent& input) {
    if (input.input_edit || !input.pressed || !input.keysym || modifier(input.keysym))
        return {};
    auto key = xkb_keysym_to_lower(input.keysym);
    auto mods = input.modifiers;
    if (key == XKB_KEY_ISO_Left_Tab) {
        key = XKB_KEY_Tab;
        mods.shift = true;
    }
    if (key == XKB_KEY_KP_Enter)
        key = XKB_KEY_Return;
    if (mods.ctrl && (key == XKB_KEY_equal || key == XKB_KEY_plus)) {
        key = XKB_KEY_plus;
        mods.shift = false;
    }
    char name[96]{};
    if (xkb_keysym_get_name(key, name, sizeof(name)) <= 0)
        return {};
    return std::string(mods.ctrl ? "Ctrl+" : "") + (mods.shift ? "Shift+" : "") +
           (mods.alt ? "Alt+" : "") + (mods.super ? "Super+" : "") + name;
}

Shortcuts default_shortcuts() {
    Shortcuts shortcuts;
    for (const auto& action : shortcut_actions())
        shortcuts[action.id] = action.defaults;
    return shortcuts;
}

std::string shortcut_label(const std::string& chord) {
    const auto offset = chord.find_last_of('+');
    const auto start = offset == std::string::npos ? 0 : offset + 1;
    auto key = chord.substr(start);
    if (key.size() == 1 && key[0] >= 'a' && key[0] <= 'z')
        key[0] -= 'a' - 'A';
    else if (key == "comma")
        key = ",";
    else if (key == "plus")
        key = "+";
    else if (key == "minus")
        key = "−";
    else if (key == "Return")
        key = "Enter";
    return chord.substr(0, start) + key;
}

void set_shortcut(Shortcuts& shortcuts, const std::string& action, const std::string& chord) {
    if (!default_shortcuts().contains(action))
        throw std::invalid_argument("Unknown shortcut action");
    validate_chord(chord);
    const auto value = chord.empty() ? std::string{} : shortcut_text(parse_chord(chord));
    for (const auto& entry : shortcut_actions())
        if (entry.id != action && !value.empty() && shortcuts.at(entry.id) == value)
            throw std::invalid_argument(std::string("Already used by ") + entry.label);
    shortcuts[action] = value;
}

std::string shortcut_action(const Shortcuts& shortcuts, const rummage::ui::KeyEvent& event) {
    const auto chord = shortcut_text(event);
    if (chord.empty())
        return {};
    for (const auto& [action, assigned] : shortcuts)
        if (assigned == chord)
            return action;
    return {};
}

Preferences parse_preferences(const nlohmann::json& json, Preferences fallback) {
    if (!json.is_object())
        throw std::invalid_argument("Preferences must be an object");
    if (json.contains("icon_style"))
        fallback.icons = parse_icon_style(json.at("icon_style").get<std::string>());
    fallback.format_as_you_type = json.value("format_as_you_type", fallback.format_as_you_type);
    if (json.contains("shortcuts")) {
        const auto& bindings = json.at("shortcuts");
        if (!bindings.is_object())
            throw std::invalid_argument("Shortcuts must be an object");
        auto next = default_shortcuts();
        // Clear all overrides before assigning, so valid swaps can be loaded.
        for (const auto& action : shortcut_actions())
            if (bindings.contains(action.id))
                next[action.id].clear();
        // New formatting defaults must not displace a saved older binding.
        for (const auto* added :
             {"formatted_edit", "bold", "italic", "edit_link", "formatting_menu"}) {
            if (bindings.contains(added))
                continue;
            for (const auto& action : shortcut_actions())
                if (bindings.contains(action.id)) {
                    const auto chord = bindings.at(action.id).get<std::string>();
                    if (!chord.empty() && shortcut_text(parse_chord(chord)) == next[added])
                        next[added].clear();
                }
        }
        for (const auto& action : shortcut_actions())
            if (bindings.contains(action.id))
                set_shortcut(next, action.id, bindings.at(action.id).get<std::string>());
        fallback.shortcuts = std::move(next);
    }
    return fallback;
}

nlohmann::json serialize_preferences(const Preferences& preferences) {
    nlohmann::json json{{"icon_style", icon_style_choice(preferences.icons).key},
                        {"format_as_you_type", preferences.format_as_you_type},
                        {"shortcuts", preferences.shortcuts}};
    (void)parse_preferences(json);
    return json;
}

void write_preferences(const fs::path& path, const nlohmann::json& json) {
    fs::create_directories(path.parent_path());
    if (fs::is_symlink(fs::symlink_status(path)))
        throw std::runtime_error("Settings file is a symbolic link");
    const auto temp = path.parent_path() / (".settings-" + Library::new_id() + ".tmp");
    const auto bytes = json.dump(2) + '\n';
    int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        throw std::runtime_error("Cannot create settings file");
    try {
        std::size_t offset = 0;
        while (offset < bytes.size()) {
            const auto written = ::write(fd, bytes.data() + offset, bytes.size() - offset);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                throw std::runtime_error("Cannot write settings");
            offset += written;
        }
        if (::fsync(fd) < 0)
            throw std::runtime_error("Cannot flush settings");
        ::close(fd);
        fd = -1;
        fs::rename(temp, path);
    } catch (...) {
        if (fd >= 0)
            ::close(fd);
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}

fs::path normalized_library_path(const std::string& input) {
    if (input.empty())
        throw std::invalid_argument("Enter a folder path");
    std::string expanded = input;
    if (input == "~" || input.starts_with("~/")) {
        const char* home = std::getenv("HOME");
        if (!home)
            throw std::invalid_argument("Home folder is unavailable");
        expanded = std::string(home) + input.substr(1);
    }
    fs::path path(expanded);
    if (!path.is_absolute())
        throw std::invalid_argument("Use an absolute folder path or ~/…");
    if (fs::exists(path) && !fs::is_directory(path))
        throw std::invalid_argument("Choose a folder, not a file");
    return fs::weakly_canonical(path);
}

fs::path default_library() {
    std::ifstream input(global_settings_path());
    if (input) {
        const auto json = nlohmann::json::parse(input);
        if (json.contains("library"))
            return normalized_library_path(json.at("library").get<std::string>());
    }
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : ".") / "Documents" / "NoTaker";
}

void set_default_library(const fs::path& path) {
    const auto file = global_settings_path();
    nlohmann::json json = nlohmann::json::object();
    std::ifstream input(file);
    if (input) {
        json = nlohmann::json::parse(input);
        if (!json.is_object())
            throw std::runtime_error("Invalid application settings");
    }
    json["library"] = path.string();
    write_preferences(file, json);
}
}  // namespace notaker
