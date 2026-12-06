#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace notaker {
enum class TableOperation {
    insert_row_above,
    insert_row_below,
    delete_row,
    move_row_up,
    move_row_down,
    insert_column_left,
    insert_column_right,
    delete_column,
    move_column_left,
    move_column_right
};

struct TableEditResult {
    std::string source, error;
    std::size_t selection_begin{}, selection_end{};

    explicit operator bool() const { return error.empty(); }
};

// Operates on one parser-verified, top-level Markdown table. The caller owns undo
// and version checks. On failure source is an unchanged copy of the input.
TableEditResult edit_markdown_table(std::string_view source, std::size_t cursor,
                                    TableOperation operation);
}  // namespace notaker
