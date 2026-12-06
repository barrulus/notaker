#include <functional>
#include <iostream>
#include <stdexcept>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "formatted_editor.hpp"

using namespace notaker;

namespace {
const std::string table =
    "Before\n\n| Name | Status |\n| :--- | ---: |\n| Alpha | Open |\n| Beta | Done |\n\nAfter";

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

ui::KeyEvent undo(bool redo = false) {
    return {.keysym = XKB_KEY_z, .modifiers = {.ctrl = true, .shift = redo}};
}

void select(FormattedEditor& editor, const std::string& text) {
    editor.refresh();
    const auto at = editor.editor.document->text().find(text);
    require(at != std::string::npos, "Missing visible cell: " + text);
    editor.editor.select(at, at + text.size());
    require(editor.in_table(), "Selected text should be inside a table cell");
}

void expect_success(FormattedEditor& editor) {
    require(editor.error.empty(), "Table action failed: " + editor.error);
    require(editor.in_table(), "Table action left the selection outside the table");
}
}  // namespace

int main() {
    unsigned failures = 0;
    auto test = [&](const char* name, const std::function<void()>& run) {
        try {
            run();
            std::cout << "PASS: " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL: " << name << ": " << error.what() << '\n';
        }
    };

    test("insert row, type into selected cell, then undo and redo from both editors", [] {
        auto source = std::make_shared<Document>(table);
        FormattedEditor live(source);
        Editor source_editor(source);
        select(live, "Open");
        live.edit_table(TableOperation::insert_row_above);
        expect_success(live);
        const auto inserted = source->text();
        require(inserted.find("| :--- | ---: |\n|  |  |\n| Alpha | Open |") != std::string::npos,
                "Inserted row is not above the original row");
        live.key({.text = "New status"});
        const auto typed = source->text();
        require(typed.find("|  |  New status|\n| Alpha | Open |") != std::string::npos,
                "Typing did not fill the selected column of the inserted row: " + typed);
        source_editor.key(undo());
        live.refresh();
        require(source->text() == inserted, "Source undo should undo only the new cell's typing");
        source_editor.key(undo());
        live.refresh();
        require(source->text() == table, "Source undo should then undo the table operation");
        live.key(undo(true));
        require(source->text() == inserted, "Live redo should restore the table operation");
        live.key(undo(true));
        require(source->text() == typed, "Live redo should restore the cell's typing");
    });

    test("new column stays selected for immediate typing", [] {
        auto source = std::make_shared<Document>(table);
        FormattedEditor live(source);
        select(live, "Alpha");
        live.edit_table(TableOperation::insert_column_right);
        expect_success(live);
        live.insert("Owner");
        require(source->text().find("| Alpha |  Owner| Open |") != std::string::npos,
                "Typing should target the inserted column in the original body row");
        require(source->text().find("| :--- | --- | ---: |") != std::string::npos,
                "The inserted column's delimiter should retain neighbouring alignment");
    });

    test("moving rows and columns retains the selected cell", [] {
        auto source = std::make_shared<Document>(table);
        FormattedEditor live(source);
        select(live, "Done");
        live.edit_table(TableOperation::move_row_up);
        expect_success(live);
        require(live.editor.selected() == "Done", "Moving a row lost the selected cell text");
        live.edit_table(TableOperation::move_column_left);
        expect_success(live);
        require(live.editor.selected() == "Done", "Moving a column lost the selected cell text");
        live.insert("Reviewed");
        require(source->text().find("| Reviewed | Beta |\n| Open | Alpha |") != std::string::npos,
                "Typing should replace the moved cell at its new row and column");
    });

    test("deleting rows and columns selects a surviving neighbour", [] {
        auto source = std::make_shared<Document>(table);
        FormattedEditor live(source);
        select(live, "Done");
        live.edit_table(TableOperation::delete_row);
        expect_success(live);
        require(live.editor.selected() == "Open", "Deleting last row should select previous row");
        live.edit_table(TableOperation::delete_column);
        expect_success(live);
        require(live.editor.selected() == "Alpha",
                "Deleting last column should select previous column");
        live.insert("Kept");
        require(source->text() == "Before\n\n| Name |\n| :--- |\n| Kept |\n\nAfter",
                "Typing should replace only the surviving selected cell");
        live.edit_table(TableOperation::delete_column);
        require(!live.error.empty(), "The final-column guard should report an error");
        require(source->text() == "Before\n\n| Name |\n| :--- |\n| Kept |\n\nAfter",
                "Rejecting final-column deletion should preserve the note");
    });

    test("stale table selection cannot mutate externally changed source", [] {
        auto source = std::make_shared<Document>(table);
        FormattedEditor live(source);
        select(live, "Alpha");
        source->replace(0, 0, "External paragraph\n\n");
        const auto external = source->text();
        const auto version = source->version();
        live.edit_table(TableOperation::delete_row);
        require(!live.error.empty(), "Stale table action should report the changed note");
        require(source->text() == external && source->version() == version,
                "Stale table action modified the external version");
        select(live, "Alpha");
        live.edit_table(TableOperation::insert_row_below);
        expect_success(live);
        require(source->text().starts_with("External paragraph\n\nBefore\n\n"),
                "Reselecting should retain external changes");
    });

    test("frozen table action leaves source and undo history unchanged", [] {
        auto source = std::make_shared<Document>(table);
        FormattedEditor live(source);
        select(live, "Alpha");
        live.can_edit = [] { return false; };
        const auto version = source->version();
        live.edit_table(TableOperation::delete_row);
        require(source->text() == table && source->version() == version && !source->can_undo(),
                "Frozen table action created an edit or undo record");
    });

    test("table action preserves active composition until it commits", [] {
        auto source = std::make_shared<Document>(table);
        FormattedEditor live(source);
        select(live, "Alpha");
        live.key({.input_edit = ui::TextInputEdit{.preedit = "日本", .begin = 6, .end = 6}});
        live.edit_table(TableOperation::delete_row);
        require(!live.error.empty() && live.editor.composing(),
                "Composing table action should report an error without clearing preedit");
        require(source->text() == table && !source->can_undo(),
                "Composing table action persisted text or changed the table");
        live.key({.input_edit = ui::TextInputEdit{.commit = std::string("日本")}});
        require(source->text().find("| 日本 | Open |") != std::string::npos &&
                    source->text().find("| Beta | Done |") != std::string::npos,
                "Composition should still commit into its original selected cell");
    });

    return failures ? 1 : 0;
}
