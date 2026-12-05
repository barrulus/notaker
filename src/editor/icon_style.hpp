#pragma once

#include <array>
#include <string_view>

namespace notaker {
enum class IconStyle { outline, bold, duotone };

struct IconStyleChoice {
    IconStyle style;
    const char* key;
    const char* label;
};

inline constexpr std::array icon_styles{
    IconStyleChoice{IconStyle::outline, "outline", "Outline"},
    IconStyleChoice{IconStyle::bold, "bold", "Bold"},
    IconStyleChoice{IconStyle::duotone, "duotone", "Duotone"},
};

inline const IconStyleChoice& icon_style_choice(IconStyle style) {
    for (const auto& choice : icon_styles)
        if (choice.style == style)
            return choice;
    return icon_styles.front();
}

inline IconStyle parse_icon_style(std::string_view key) {
    for (const auto& choice : icon_styles)
        if (choice.key == key)
            return choice.style;
    return IconStyle::outline;
}
}  // namespace notaker
