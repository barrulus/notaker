#pragma once
#include <filesystem>
#include <optional>
#include <string>

#include "theme.hpp"

namespace notaker {
struct NoctaliaPaths {
    std::filesystem::path output, legacy, config, input;
};

NoctaliaPaths noctalia_paths();
// Accepts a resolved v5 token map or legacy v4 colors.json; all required roles
// validate before a new palette can replace the last known good palette.
ThemeSet parse_noctalia_palette(const nlohmann::json&);

struct NoctaliaPalette {
    std::optional<ThemeSet> colors;
    std::string status;
};

NoctaliaPalette load_noctalia_palette(const NoctaliaPaths&);
// Installs only dedicated NoTaker files, refusing to replace user-owned content.
// The caller may then request Noctalia to reload/apply its templates.
void connect_noctalia(const NoctaliaPaths&);
}  // namespace notaker
