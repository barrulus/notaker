#include "noctalia.hpp"

#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <stdexcept>
#include <unistd.h>

namespace notaker {
namespace fs = std::filesystem;

namespace {
fs::path env_path(const char* key, fs::path fallback) {
    const char* value = std::getenv(key);
    return value && *value ? fs::path(value) : std::move(fallback);
}

std::string read_palette_file(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        throw std::runtime_error("Cannot read " + path.string());
    std::string result(65537, '\0');
    stream.read(result.data(), result.size());
    result.resize(static_cast<std::size_t>(stream.gcount()));
    if (result.size() > 65536 || stream.bad())
        throw std::runtime_error("Palette file cannot be read or is too large");
    return result;
}

void install(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    if (fs::exists(path)) {
        if (read_palette_file(path) != content)
            throw std::runtime_error("Keeping existing file: " + path.string());
        return;
    }
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        throw std::runtime_error("Cannot create " + path.string());
    std::size_t written = 0;
    while (written < content.size()) {
        const auto count = ::write(fd, content.data() + written, content.size() - written);
        if (count <= 0) {
            ::close(fd);
            fs::remove(path);
            throw std::runtime_error("Cannot write " + path.string());
        }
        written += static_cast<std::size_t>(count);
    }
    ::close(fd);
}
}  // namespace

NoctaliaPaths noctalia_paths() {
    const auto home = env_path("HOME", ".");
    const auto config = env_path("XDG_CONFIG_HOME", home / ".config");
    const auto native = env_path("NOCTALIA_CONFIG_HOME", config) / "noctalia";
    const auto legacy = env_path("NOCTALIA_CONFIG_DIR", config / "noctalia");
    return {config / "notaker" / "noctalia.json", legacy / "colors.json", native / "notaker.toml",
            config / "notaker" / "noctalia-template.json"};
}

ThemeSet parse_noctalia_palette(const nlohmann::json& source) {
    if (!source.is_object())
        throw std::invalid_argument("Noctalia palette must be an object");
    auto color = [&](const char* modern, const char* legacy, const char* alias = nullptr) {
        const auto key = source.contains(modern)           ? modern
                         : alias && source.contains(alias) ? alias
                                                           : legacy;
        if (!source.contains(key) || !source[key].is_string())
            throw std::invalid_argument(std::string("Missing Noctalia colour: ") + modern);
        const auto value = source[key].get<std::string>();
        if (value.size() != 7 || value[0] != '#' ||
            value.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
            throw std::invalid_argument(std::string("Invalid Noctalia colour: ") + modern);
        return value;
    };
    const auto background = color("surface", "mSurface");
    const auto value = std::stoul(background.substr(1), nullptr, 16);
    const bool light =
        ((value >> 16) * .2126 + ((value >> 8) & 255) * .7152 + (value & 255) * .0722) > 127.5;
    ThemeSet set;
    set.light = light;
    set.colors = {{"background", background},
                  {"panel", color("surface_container", "mSurfaceVariant", "surface_variant")},
                  {"text", color("on_surface", "mOnSurface")},
                  {"muted", color("on_surface_variant", "mOnSurfaceVariant")},
                  {"accent", color("primary", "mPrimary")},
                  {"error", color("error", "mError")},
                  {"keyword", color("primary", "mPrimary")},
                  {"string", color("secondary", "mSecondary")},
                  {"number", color("tertiary", "mTertiary")},
                  {"type", color("tertiary", "mTertiary")}};
    // Derive low-emphasis surfaces from the supplied palette rather than mixing
    // Noctalia with the app's unrelated built-in accent colours.
    auto blend = [&](const std::string& a, const std::string& b, float amount) {
        auto rgb = [](const std::string& hex) {
            return ui::Color::rgb(
                static_cast<std::uint32_t>(std::stoul(hex.substr(1), nullptr, 16)));
        };
        const auto first = rgb(a), second = rgb(b);
        return theme_color_hex({first.r + (second.r - first.r) * amount,
                                first.g + (second.g - first.g) * amount,
                                first.b + (second.b - first.b) * amount, 1});
    };
    set.colors["raised"] = blend(set.colors.at("panel"), set.colors.at("text"), .06F);
    set.colors["selection"] = blend(background, set.colors.at("accent"), light ? .22F : .30F);
    return set;
}

NoctaliaPalette load_noctalia_palette(const NoctaliaPaths& paths) {
    try {
        // An invalid modern export must never silently fall back to a stale v4 file.
        const auto path = fs::exists(paths.output) ? paths.output : paths.legacy;
        if (!fs::exists(path))
            return {{}, "Waiting for Noctalia’s palette · using previous colours"};
        return {parse_noctalia_palette(nlohmann::json::parse(read_palette_file(path))),
                path == paths.output ? "Following Noctalia · updates automatically"
                                     : "Following Noctalia · legacy palette"};
    } catch (const std::exception&) {
        return {{}, "Palette unavailable or invalid · keeping previous colours"};
    }
}

void connect_noctalia(const NoctaliaPaths& paths) {
    nlohmann::ordered_json content;
    for (const auto* role : {"surface", "surface_container", "on_surface", "on_surface_variant",
                             "primary", "secondary", "tertiary", "error"})
        content[role] = std::string("{{colors.") + role + ".default.hex}}";
    const std::string input = content.dump(2) + "\n";
    // JSON double-quoted strings are valid TOML basic strings, including escaped paths.
    const std::string config =
        "# NoTaker palette bridge. Remove this file to disconnect.\n"
        "[theme.templates.user.notaker]\ninput_path = " +
        nlohmann::json(paths.input.string()).dump() +
        "\noutput_path = " + nlohmann::json(paths.output.string()).dump() + "\n";
    // Check both before creating either, preserving any existing hand-written setup.
    for (const auto& [path, expected] :
         {std::pair{paths.input, input}, std::pair{paths.config, config}})
        if (fs::exists(path) && read_palette_file(path) != expected)
            throw std::runtime_error("Keeping existing file: " + path.string());
    install(paths.input, input);
    install(paths.config, config);
}
}  // namespace notaker
