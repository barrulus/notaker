#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace notaker {
// Convert pasted plain text to Markdown prose without changing its visible line
// breaks. Prefix/suffix are the rendered text beside the insertion point on its
// line, not additional text to insert. The caller supplies the note's newline.
inline std::string formatted_prose_paste(std::string_view value, std::string_view newline,
                                         std::string_view prefix = {},
                                         std::string_view suffix = {}) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    for (std::size_t at = 0; at < value.size(); ++at) {
        if (value[at] != '\n' && value[at] != '\r')
            continue;
        lines.push_back(value.substr(start, at - start));
        if (value[at] == '\r' && at + 1 < value.size() && value[at + 1] == '\n')
            ++at;
        start = at + 1;
    }
    lines.push_back(value.substr(start));

    const auto has_text = [](std::string_view line) {
        return line.find_first_not_of(" \t") != std::string_view::npos;
    };
    std::string result;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        for (char c : lines[i]) {
            if (std::string_view("\\`*_[]<>&#~").find(c) != std::string_view::npos)
                result += '\\';
            result += c;
        }
        if (i + 1 == lines.size())
            break;
        const bool before = has_text(lines[i]) || (i == 0 && has_text(prefix));
        const bool after = has_text(lines[i + 1]) || (i + 2 == lines.size() && has_text(suffix));
        if (before && after)
            result += "  ";
        result += newline;
    }
    return result;
}
}  // namespace notaker
