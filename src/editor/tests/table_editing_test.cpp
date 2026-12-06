#include "table_editing.hpp"

#include <iostream>
#include <stdexcept>
#include <vector>

using namespace notaker;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

TableEditResult edit(const std::string& source, std::string_view cell, TableOperation operation) {
    const auto at = source.find(cell);
    require(at != std::string::npos, "Fixture cell exists");
    auto result = edit_markdown_table(source, at, operation);
    if (!result)
        throw std::runtime_error(result.error);
    return result;
}

std::string selected(const TableEditResult& result) {
    return result.source.substr(result.selection_begin,
                                result.selection_end - result.selection_begin);
}

int main() {
    try {
        const std::string before = "# Before\n\nUnknown **formatting** stays.\n\n";
        const std::string after = "\n\nAfter [reference][ref].\n\n[ref]: ../other.md\n";
        const std::string table =
            "| Name | Status |\n| :--- | ---: |\n| Alpha | Open |\n| Beta | Done |";
        const auto source = before + table + after;
        auto result = edit(source, "Alpha", TableOperation::insert_row_above);
        require(result.source == before +
                                     "| Name | Status |\n| :--- | ---: |\n|  |  |\n| Alpha | Open "
                                     "|\n| Beta | Done |" +
                                     after,
                "Insert row above keeps surrounding source and alignment unchanged");
        require(selected(result).empty(), "Inserted empty cell is selected");
        result = edit(source, "Done", TableOperation::insert_row_below);
        require(result.source.ends_with("| Beta | Done |\n|  |  |" + after),
                "Insert final body row retains following prose");
        result = edit(source, "Name", TableOperation::insert_row_above);
        require(result.source.find("| :--- | ---: |\n|  |  |\n| Alpha") != std::string::npos,
                "Inserting at header creates first body row");
        result = edit(source, "Beta", TableOperation::delete_row);
        require(result.source ==
                    before + "| Name | Status |\n| :--- | ---: |\n| Alpha | Open |" + after,
                "Delete final body row preserves following whitespace");
        require(selected(result) == "Alpha", "Delete selects a surviving cell");
        result = edit(source, "Done", TableOperation::move_row_up);
        require(
            result.source ==
                    before +
                        "| Name | Status |\n| :--- | ---: |\n| Beta | Done |\n| Alpha | Open |" +
                        after &&
                selected(result) == "Done",
            "Move body row retains selected cell and header");
        result = edit(source, "Alpha", TableOperation::move_row_down);
        require(result.source.find("| Beta | Done |\n| Alpha | Open |") != std::string::npos &&
                    selected(result) == "Alpha",
                "Move down follows the moved cell");
        result = edit(source, "Status", TableOperation::insert_column_left);
        require(result.source == before +
                                     "| Name |  | Status |\n| :--- | --- | ---: |\n| Alpha |  | "
                                     "Open |\n| Beta |  | Done |" +
                                     after,
                "Insert column adds delimiter and cells without changing original cells");
        result = edit(source, "Done", TableOperation::insert_column_right);
        require(result.source.find("| Beta | Done |  |") != std::string::npos &&
                    selected(result).empty(),
                "Insert final column selects its empty body cell");
        result = edit(source, "Name", TableOperation::delete_column);
        require(result.source == before + "| Status |\n| ---: |\n| Open |\n| Done |" + after,
                "Delete column retains remaining alignment and valid one-column syntax");
        result = edit(source, "Done", TableOperation::move_column_left);
        require(
            result.source ==
                    before +
                        "| Status | Name |\n| ---: | :--- |\n| Open | Alpha |\n| Done | Beta |" +
                        after &&
                selected(result) == "Done",
            "Moving column also moves alignment markers and selected content");
        result = edit(source, "Alpha", TableOperation::move_column_right);
        require(result.source.find("| Open | Alpha |") != std::string::npos &&
                    selected(result) == "Alpha",
                "Move column right follows its selected content");

        for (const auto operation : {TableOperation::delete_row, TableOperation::move_row_up,
                                     TableOperation::move_row_down}) {
            result = edit_markdown_table(source, source.find("Name"), operation);
            require(!result && result.source == source, "Header cannot be deleted or moved");
        }
        for (const auto& [cell, operation] : std::vector<std::pair<std::string, TableOperation>>{
                 {"Alpha", TableOperation::move_row_up},
                 {"Beta", TableOperation::move_row_down},
                 {"Alpha", TableOperation::move_column_left},
                 {"Done", TableOperation::move_column_right}}) {
            result = edit_markdown_table(source, source.find(cell), operation);
            require(!result && result.source == source,
                    "Boundary moves are rejected without edits");
        }
        const std::string one = "| A |\n| --- |\n| B |";
        result = edit_markdown_table(one, one.find('B'), TableOperation::delete_column);
        require(!result && result.source == one, "Last column cannot be deleted");
        result = edit(one, "B", TableOperation::delete_row);
        require(result.source == "| A |\n| --- |" && selected(result) == "A",
                "Deleting the last body row leaves a header-only table");
        result = edit(result.source, "A", TableOperation::insert_row_below);
        require(result.source == "| A |\n| --- |\n|  |", "Header-only table accepts a body row");
        result = edit(one + "\n", "B", TableOperation::insert_row_below);
        require(result.source == one + "\n|  |\n", "Table edits preserve a final newline");

        const std::string windows =
            "Before\r\n\r\n| A | B |\r\n| --- | --- |\r\n| C | D |\r\n\r\nAfter\r\n";
        result = edit(windows, "C", TableOperation::insert_row_below);
        require(
            result.source ==
                "Before\r\n\r\n| A | B |\r\n| --- | --- |\r\n| C | D |\r\n|  |  |\r\n\r\nAfter\r\n",
            "Inserted rows follow local CRLF convention");
        result = edit(windows, "C", TableOperation::delete_row);
        require(result.source == "Before\r\n\r\n| A | B |\r\n| --- | --- |\r\n\r\nAfter\r\n",
                "Deleting a CRLF row preserves outside source bytes");

        const std::string escapes =
            "| café \\| tea | **日本** |\n| :---: | --- |\n| `code` | \\*text\\* |";
        result = edit(escapes, "café", TableOperation::move_column_right);
        require(result.source ==
                    "| **日本** | café \\| tea |\n| --- | :---: |\n| \\*text\\* | `code` |",
                "Moving columns preserves Unicode, inline source and escaped pipes");
        result = edit("A | B\n--- | ---\nC | D", "D", TableOperation::delete_column);
        require(result.source == "|A |\n|--- |\n|C |",
                "Unbounded tables gain outer pipes when reduced to one column");
        const std::string empties = "|  |  |\n| --- | --- |\n|  |  |";
        result = edit_markdown_table(empties, 2, TableOperation::insert_column_right);
        require(result && result.source == "|  |  |  |\n| --- | --- | --- |\n|  |  |  |",
                "Entirely empty tables still have parser-verified source positions");

        for (const std::string bad :
             {"> | A | B |\n> | --- | --- |\n> | C | D |",
              "- Intro\n\n  | A | B |\n  | --- | --- |\n  | C | D |",
              "| A | B |\n| --- | --- |\n| C |", "| A | B |\n| --- | --- |\n| C | D | extra |",
              "| A | B |\n| --- | --- |\n| ![image](x.png) | D |",
              "| A | B |\n| --- | --- |\n| `a\\|b` | D |",
              "```\n| A | B |\n| --- | --- |\n| C | D |\n```"}) {
            result = edit_markdown_table(bad, bad.find('A'), TableOperation::insert_column_right);
            require(!result && result.source == bad,
                    "Unsupported tables and fenced examples remain unchanged");
        }
        const std::string preceded = "```text\n| fake |\n| --- |\n```\n\n|  |\n| --- |";
        result = edit_markdown_table(preceded, preceded.rfind("|  |") + 2,
                                     TableOperation::insert_row_below);
        require(result && result.source == preceded + "\n|  |",
                "An empty table after a fenced example resolves to the actual table");
        const auto two_empty = empties + "\n\n" + empties;
        result =
            edit_markdown_table(two_empty, empties.size() + 4, TableOperation::insert_row_below);
        require(result && result.source == empties + "\n\n|  |  |\n| --- | --- |\n|  |  |\n|  |  |",
                "Consecutive empty tables resolve independently");
        const std::string nested_empty = "- Intro\n\n  |  |\n  | --- |\n\n|  |\n| --- |";
        result = edit_markdown_table(nested_empty, nested_empty.find("  |  |") + 4,
                                     TableOperation::insert_row_below);
        require(!result && result.source == nested_empty,
                "An empty nested table cannot borrow a later top-level table's parser record");
        result = edit_markdown_table(nested_empty, nested_empty.rfind("|  |") + 2,
                                     TableOperation::insert_row_below);
        require(result && result.source == nested_empty + "\n|  |",
                "An empty top-level table following a nested table remains editable");
        const auto two = one + "\n\n" + table;
        result = edit(two, "Alpha", TableOperation::delete_row);
        require(result.source.starts_with(one + "\n\n"),
                "Editing a second table preserves the first");
        std::cout
            << "Table row/column edits, alignment, selection, CRLF and rejection checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
