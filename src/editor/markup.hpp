#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace notaker {
enum class Markup {
    paragraph,
    heading1,
    heading2,
    heading3,
    heading4,
    heading5,
    heading6,
    bold,
    italic,
    strikethrough,
    code,
    link,
    image,
    bullets,
    numbers,
    checklist,
    quote,
    code_block,
    rule,
    indent,
    outdent,
    clear,
    table,
    attachment,
    undo,
    redo
};

const char* markup_label(Markup);

// One atomic source edit, with the resulting selection in source byte offsets.
struct MarkupEdit {
    std::size_t begin{}, count{}, anchor{}, cursor{};
    std::string text, error;
};

MarkupEdit markup_edit(std::string_view source, std::size_t begin, std::size_t end, Markup action,
                       std::string_view argument = {});

struct MarkupState {
    unsigned inline_flags{};
    unsigned heading{};
    bool bullets{}, numbers{}, checklist{}, quote{}, code_block{};
    bool active(Markup) const;
};

MarkupState markup_state(std::string_view source, std::size_t begin, std::size_t end);
}  // namespace notaker
