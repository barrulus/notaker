#include "formatted_editor.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace notaker;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

ui::KeyEvent key(xkb_keysym_t value, bool ctrl = false, bool shift = false) {
    return {.keysym = value, .modifiers = {.ctrl = ctrl, .shift = shift}};
}

void select(FormattedEditor& e, std::string_view text) {
    const auto at = e.editor.document->text().find(text);
    require(at != std::string::npos, "Rendered text missing");
    e.editor.select(at, at + text.size());
}

int main() {
    try {
        auto source = std::make_shared<Document>(
            "# Heading\n\nHello **bold** and [link](https://example.test).\n");
        FormattedEditor e(source);
        require(e.editor.document->text() == "Heading\n\nHello bold and link.\n",
                "Formatted projection hides syntax");
        select(e, "bold");
        e.insert("bright");
        require(
            source->text() == "# Heading\n\nHello **bright** and [link](https://example.test).\n",
            "Inline replacement preserves surrounding Markdown");
        e.key(key(XKB_KEY_z, true));
        require(source->text().find("**bold**") != std::string::npos,
                "Formatted undo uses source history");
        e.key(key(XKB_KEY_z, true, true));
        require(source->text().find("**bright**") != std::string::npos, "Formatted redo");
        select(e, "bright");
        e.key({.text = "b"});
        e.key({.text = "r"});
        e.key({.text = "i"});
        e.key({.text = "g"});
        e.key({.text = "h"});
        e.key({.text = "t"});
        require(source->text().find("**bright**") != std::string::npos,
                "Continued typing retains inline formatting affinity");
        select(e, "link");
        e.insert("website");
        require(source->text().find("[website](https://example.test)") != std::string::npos,
                "Edit link label without changing destination");
        select(e, "bright");
        e.insert("");
        require(source->text().find("****") == std::string::npos &&
                    source->text().find("Hello  and") != std::string::npos,
                "Remove empty inline wrappers");

        source->reset("Plain &amp; escaped \\* and **café**.\n");
        e.refresh();
        select(e, "&");
        e.insert("+");
        require(source->text() == "Plain + escaped \\* and **café**.\n",
                "Entity edits replace exact source token");
        select(e, "café");
        e.insert("日本");
        require(source->text().find("**日本**") != std::string::npos,
                "Unicode replacement keeps UTF-8 boundaries");
        select(e, "*");
        e.insert("_");
        require(source->text().find("escaped \\_") != std::string::npos,
                "Escaped punctuation remains literal");

        source->reset("First");
        e.refresh();
        e.editor.select(5, 5);
        e.key(key(XKB_KEY_Return));
        e.insert("Second");
        require(source->text() == "First\n\nSecond", "Enter starts an editable paragraph");
        for (const std::string newline : {"\n", "\r\n"}) {
            source->reset("First" + newline);
            e.refresh();
            e.select_source(5, 5);
            for (int i = 0; i < 3; ++i)
                e.key(key(XKB_KEY_Return));
            const auto before_typing = e.editor.document->text();
            const auto caret = e.editor.cursor;
            const auto source_caret = e.source_cursor();
            const auto source_before = source->text();
            e.key({.text = "S"});
            auto expected = before_typing;
            expected.insert(caret, "S");
            require(e.editor.document->text() == expected && e.editor.cursor == caret + 1,
                    "Typing after repeated Enter keeps the text on the caret's blank line");
            require(source->text() == source_before.substr(0, source_caret) + "S" +
                                          source_before.substr(source_caret),
                    "Repeated Enter typing inserts at the matching source offset");
            e.key({.text = "econd"});
            e.key(key(XKB_KEY_z, true));
            require(source->text() == source_before && e.editor.document->text() == before_typing,
                    "Undo restores all blank lines before typing");
            e.key(key(XKB_KEY_z, true, true));
            FormattedEditor reopened(source);
            require(reopened.editor.document->text() == e.editor.document->text(),
                    "Reopening Live edit preserves blank-line spacing");

            const auto gap = newline + newline + newline + newline + newline + newline;
            source->reset("First" + gap + "Last");
            e.refresh();
            require(e.editor.document->text() == "First\n\n\n\n\n\nLast",
                    "Existing blank lines remain visible between paragraphs");
            e.select_source(5 + newline.size() * 3, 5 + newline.size() * 3);
            require(e.editor.cursor == 8 && e.source_cursor() == 5 + newline.size() * 3,
                    "Source selection maps to the corresponding blank line");
            e.key({.input_edit = ui::TextInputEdit{.commit = std::string("日本")}});
            require(e.editor.document->text() == "First\n\n\n日本\n\n\nLast",
                    "Composition inserts into a blank line without collapsing either gap");
            e.key(key(XKB_KEY_z, true));
            require(source->text() == "First" + gap + "Last",
                    "Undo restores exact blank-line bytes");
            e.editor.select(8, 8);
            e.key(key(XKB_KEY_BackSpace));
            require(source->text() == "First" + gap.substr(newline.size()) + "Last" &&
                        e.editor.document->text() == "First\n\n\n\n\nLast",
                    "Backspace removes only the selected blank line");

            source->reset(gap);
            e.refresh();
            e.select_source(source->size(), source->size());
            e.key({.text = "First"});
            require(
                source->text() == gap + "First" && e.editor.document->text() == "\n\n\n\n\n\nFirst",
                "Typing into a blank note retains leading blank lines");
            for (std::size_t line = 1; line < 6; ++line) {
                source->reset("First" + gap + "Last");
                e.refresh();
                e.editor.select(5 + line, 5 + line);
                e.key({.text = "Middle"});
                require(e.editor.document->text() == "First" + std::string(line, '\n') + "Middle" +
                                                         std::string(6 - line, '\n') + "Last",
                        "Typing on any blank line preserves its row and both neighbours");
            }
        }
        source->reset("Before ");
        e.refresh();
        e.editor.select(e.editor.document->size(), e.editor.document->size());
        e.insert("one\ntwo");
        require(e.editor.document->text() == "Before one\ntwo",
                "Pasted line breaks remain visible in formatted text");
        source->reset("- [x] First");
        e.refresh();
        e.editor.select(e.editor.document->size(), e.editor.document->size());
        e.key(key(XKB_KEY_Return));
        e.insert("Second");
        if (source->text() != "- [x] First\n- [ ] Second")
            throw std::runtime_error("Enter continues a checklist; got: " + source->text());
        source->reset("# Heading");
        e.refresh();
        select(e, "Heading");
        e.insert("Title");
        require(source->text() == "# Title", "Heading edits preserve level");
        e.editor.select(e.editor.document->size(), e.editor.document->size());
        e.key(key(XKB_KEY_Return));
        e.insert("Body");
        require(source->text() == "# Title\n\nBody", "Enter after a heading starts paragraph text");
        source->reset("3. First");
        e.refresh();
        e.editor.select(e.editor.document->size(), e.editor.document->size());
        e.key(key(XKB_KEY_Return));
        e.insert("Next");
        require(source->text() == "3. First\n4. Next",
                "Numbered list continuation increments its number");
        source->reset("- [ ] First\n- [ ] ");
        e.refresh();
        e.editor.select(e.editor.document->size(), e.editor.document->size());
        e.key(key(XKB_KEY_Return));
        e.insert("Paragraph");
        require(source->text() == "- [ ] First\n\nParagraph",
                "Enter exits an empty checklist item");

        source->reset("A bold word.");
        e.refresh();
        select(e, "bold");
        e.format(strong);
        require(source->text() == "A **bold** word.", "Apply bold to selection");
        select(e, "bold");
        e.format(strong);
        require(source->text() == "A bold word.", "Toggle bold off");
        select(e, "bold");
        e.set_link("https://example.test/a b");
        require(source->text() == "A [bold](https://example.test/a%20b) word.",
                "Create a link with an encoded destination");
        select(e, "bold");
        e.set_link("https://example.test/new");
        require(source->text() == "A [bold](https://example.test/new) word.",
                "Change a link destination without nesting links");
        select(e, "bold");
        e.set_link("");
        require(source->text() == "A bold word.", "Remove a link while retaining its label");
        e.can_edit = [] { return false; };
        select(e, "bold");
        e.format(strong);
        e.set_link("https://example.test");
        e.insert("blocked");
        require(source->text() == "A bold word.",
                "Frozen source cannot be mutated through formatting controls");
        e.can_edit = {};
        source->reset("one **two** three");
        e.refresh();
        select(e, "two three");
        e.insert("new");
        require(source->text() == "one **new**",
                "Cross-format replacement retains first span formatting");

        source->reset("Before ``code`` after");
        e.refresh();
        select(e, "code");
        e.insert("");
        require(source->text() == "Before  after",
                "Deleting inline code removes the complete delimiter runs");

        source->reset("text");
        e.refresh();
        e.editor.select(4, 4);
        e.key({.input_edit = ui::TextInputEdit{.preedit = "に", .begin = 3, .end = 3}});
        require(source->text() == "text", "Composition is not persisted before commit");
        e.key({.input_edit = ui::TextInputEdit{.commit = std::string("日本")}});
        require(source->text() == "text日本", "Composition commits to Markdown source");
        source->reset("External edit");
        e.editor.insert("stale");
        require(source->text() == "External edit" && !e.error.empty(),
                "Stale rendered edits cannot overwrite external changes");

        source->reset(
            "Before\n\n```task\nid: shopping\ntitle: Buy gifts\ndone: false\n```\n\nAfter\n");
        e.refresh();
        require(e.editor.document->text().find("Task: Buy gifts") != std::string::npos &&
                    e.editor.document->text().find("id: shopping") == std::string::npos,
                "Task is an atomic rendered control");
        const auto task_source = source->text();
        select(e, "Buy gifts");
        e.insert("bad");
        require(source->text() == task_source,
                "Task labels cannot be overwritten by ordinary typing");
        select(e, "After");
        e.insert("Later");
        require(
            source->text().find("id: shopping\ntitle: Buy gifts\ndone: false") != std::string::npos,
            "Editing prose preserves task metadata");
        std::string toggled, opened;
        e.toggle_task = [&](const std::string& id) { toggled = id; };
        e.edit_task = [&](const std::string& id) { opened = id; };
        e.key(key(XKB_KEY_Tab));
        e.key(key(XKB_KEY_space));
        require(toggled == "shopping" && opened.empty(),
                "First task control toggles completion without opening the task editor");
        e.key(key(XKB_KEY_Tab));
        e.key(key(XKB_KEY_Return));
        require(opened == "shopping", "Task title remains a separate edit action");
        e.key(key(XKB_KEY_Tab, false, true));
        toggled.clear();
        e.can_edit = [] { return false; };
        e.key(key(XKB_KEY_space));
        require(toggled.empty(), "Frozen source cannot toggle embedded task completion");
        e.can_edit = {};
        e.editor.key({.input_edit = ui::TextInputEdit{.preedit = "draft"}});
        e.key(key(XKB_KEY_space));
        require(toggled.empty(), "Task completion waits for composition to finish");
        e.editor.key({.input_edit = ui::TextInputEdit{}});
        e.key(key(XKB_KEY_a, true));
        e.insert("Replacement");
        require(source->text() == "Replacement",
                "Select-all replacement removes complete selected task blocks and syntax");
        e.key(key(XKB_KEY_z, true));
        require(source->text().find("id: shopping") != std::string::npos,
                "Undo restores task metadata after complete replacement");
        source->reset("Hello world");
        e.refresh();
        select(e, "world");
        source->replace(0, 0, "New ");
        e.refresh();
        require(e.editor.selected() == "world",
                "External prefix insertion remaps the rendered selection");
        const std::string table_source =
            "Before\n\n| Name | Details |\n| :--- | ---: |\n| Alice | **Ready** |\n| Bob |  |\n\nAfter\n";
        source->reset(table_source);
        e.refresh();
        require(e.editor.document->text().find("Table — edit") == std::string::npos &&
                    e.editor.document->text().find("Alice") != std::string::npos,
                "Tables render editable cell text instead of Source placeholders");
        select(e, "Name");
        e.key(key(XKB_KEY_Home));
        e.key(key(XKB_KEY_Down));
        require(e.source_cursor() == source->text().find("Alice"),
                "Down navigates to the same column in the next table row");
        e.key(key(XKB_KEY_End));
        require(e.source_cursor() == source->text().find("Alice") + 5,
                "End stays at the current cell's content boundary");
        e.key(key(XKB_KEY_Up));
        require(e.source_cursor() == source->text().find("Name") + 4,
                "Up preserves the closest character position in the previous cell");
        select(e, "Ready");
        e.insert("Set");
        require(source->text().find("| Alice | **Set** |") != std::string::npos &&
                    source->text().find("| :--- | ---: |") != std::string::npos,
                "Cell edits preserve inline formatting and table alignment syntax");
        e.key(key(XKB_KEY_z, true));
        require(source->text() == table_source, "Cell undo restores exact table bytes");
        select(e, "Alice");
        e.insert("A|B");
        require(source->text().find("| A\\|B |") != std::string::npos &&
                    e.editor.document->text().find("A|B") != std::string::npos,
                "Literal pipes cannot introduce new table columns");
        e.key(key(XKB_KEY_Tab));
        require(e.editor.selected() == "Ready", "Tab selects the next cell's visible content");
        e.key(key(XKB_KEY_Tab, false, true));
        require(e.editor.selected() == "A|B", "Shift Tab selects the previous cell");
        e.key(key(XKB_KEY_Tab));
        e.key(key(XKB_KEY_Tab));
        require(e.editor.selected() == "Bob", "Tab advances to the following row");
        e.key(key(XKB_KEY_Tab));
        e.insert("two\nlines\tand | pipe");
        require(source->text().find("two lines and \\| pipe") != std::string::npos &&
                    source->text().find("\n\nAfter\n") != std::string::npos,
                "Multiline paste into an empty cell preserves table and following prose");
        const auto before_row = source->text();
        e.key(key(XKB_KEY_Tab));
        e.insert("New row");
        require(source->text().find("|  New row|  |\n\nAfter") != std::string::npos,
                "Tab from the last cell adds an editable row before following prose");
        e.key(key(XKB_KEY_z, true));
        e.key(key(XKB_KEY_z, true));
        require(source->text() == before_row, "Appending a table row is separately undoable");
        select(e, "A|B");
        const auto cell_begin = e.editor.selection().first;
        e.editor.select(cell_begin, cell_begin);
        e.key(key(XKB_KEY_BackSpace));
        require(source->text() == before_row && !e.error.empty(),
                "Backspace at the first cell boundary cannot delete a table separator");
        e.editor.select(cell_begin, e.editor.document->text().find("Bob") + 3);
        e.insert("cross cell");
        require(source->text() == before_row, "Cross-cell replacement cannot corrupt table syntax");

        source->reset("| Left | Right |\r\n| --- | --- |\r\n");
        e.refresh();
        select(e, "Right");
        e.key(key(XKB_KEY_Tab));
        e.insert("body");
        require(source->text() == "| Left | Right |\r\n| --- | --- |\r\n|  body|  |\r\n",
                "A header-only CRLF table gains its first body row after its delimiter");
        const auto frozen_table = source->text();
        e.key(key(XKB_KEY_Tab));
        e.can_edit = [] { return false; };
        e.key(key(XKB_KEY_Tab));
        e.insert_table();
        require(source->text() == frozen_table, "Read-only tables cannot gain rows or new tables");
        e.can_edit = {};

        source->reset("|  |  |\n| --- | --- |\n|  |  |\n");
        e.refresh();
        require(e.editor.document->text().find("Table — edit") == std::string::npos,
                "Empty header and body cells retain editable source mappings");
        e.select_source(2, 2);
        e.insert("Header");
        require(source->text().find("Header") != std::string::npos,
                "Empty header cells accept text");

        source->reset("Paragraph");
        e.refresh();
        e.editor.select(4, 4);
        e.insert_table();
        require(source->text().starts_with("Paragraph\n\n| Column 1 | Column 2 |\n") &&
                    e.editor.selected() == "Column 1",
                "Insert table keeps the current paragraph intact and selects its first heading");
        e.key(key(XKB_KEY_z, true));
        require(source->text() == "Paragraph", "Table insertion is one source undo operation");

        source->reset("Keep this paragraph");
        e.refresh();
        for (const auto dimensions : {std::pair{0U, 2U}, std::pair{101U, 2U},
                                      std::pair{2U, 0U}, std::pair{2U, 21U}}) {
            e.insert_table(dimensions.first, dimensions.second);
            require(source->text() == "Keep this paragraph" && !source->can_undo() && !e.error.empty(),
                    "Invalid dimensions cannot mutate source or add undo records");
        }
        e.insert_table(2, 4);
        const auto sized = source->text();
        const auto sized_parsed = parse_markdown(sized);
        require(std::count_if(sized_parsed.blocks.begin(), sized_parsed.blocks.end(),
                               [](const auto& block) { return block.kind == BlockKind::table_row; }) == 3 &&
                    sized.find("| Column 1 | Column 2 | Column 3 | Column 4 |") != std::string::npos &&
                    e.editor.selected() == "Column 1",
                "Sized insertion creates four columns and exactly two body rows plus header");
        e.key(key(XKB_KEY_z, true));
        require(source->text() == "Keep this paragraph", "Sized insertion is one undo operation");
        e.key(key(XKB_KEY_z, true, true));
        require(source->text() == sized, "Sized table redo restores exact source");
        source->reset("");
        e.refresh();
        e.insert_table(1, 1);
        require(parse_markdown(source->text()).blocks.size() == 2 &&
                    source->text().starts_with("| Column 1 |\n| --- |\n|  |"),
                "One-column one-row tables are supported");
        source->reset("");
        e.refresh();
        e.insert_table(100, 20);
        require(parse_markdown(source->text()).blocks.size() == 101 &&
                    source->text().find(" Column 20 |") != std::string::npos,
                "Maximum bounded table dimensions retain all rows and columns");
        e.key(key(XKB_KEY_z, true));
        require(source->text().empty(), "Large table insertion also has a single undo record");

        for (const auto& fixture : std::vector<std::string>{
                 "| Left | Right |\n| --- | --- |\n",
                 "Title\n=====\n",
                 "```cpp\nint x;\n```\n"}) {
            source->reset(fixture);
            e.refresh();
            e.editor.select(0, 0);
            e.insert_table();
            auto original_prefix = fixture;
            original_prefix.pop_back();
            require(source->text().starts_with(original_prefix + "\n\n| Column 1 |"),
                    "Table insertion preserves header-only tables, setext headings and code fences");
        }

        source->reset("| One | Two |\n| --- | --- |\n| before | data |\n| --- | --- |\n| last | row |\n");
        e.refresh();
        select(e, "data");
        e.key(key(XKB_KEY_Tab));
        require(e.editor.selected() == "---", "Dashes in body cells do not split table navigation");
        const auto dash_table = source->text();
        e.insert("\\| & * café");
        require(e.editor.document->text().find("\\| & * café") != std::string::npos,
                "Cell punctuation and Unicode round-trip through escaped Markdown");
        e.key(key(XKB_KEY_z, true));
        require(source->text() == dash_table, "Escaped cell undo preserves bytes");

        source->reset("| A | B |\n| --- | --- |\n| `code` | end |\n");
        e.refresh();
        const auto code_table = source->text();
        select(e, "code");
        e.insert("a|b");
        require(source->text() == code_table && !e.error.empty(),
                "Unsupported pipes in code cells leave their source unchanged");
        e.insert("a\\|b");
        require(source->text() == code_table,
                "Backslash-pipe paste in a code cell cannot split the table");
        e.insert("code\\");
        const auto slash_table = source->text();
        e.insert("|");
        require(source->text() == slash_table && !e.error.empty(),
                "Typing a pipe after a code-cell backslash cannot split the table");
        select(e, "end");
        e.set_link("https://example.test/a|b");
        require(source->text().find("https://example.test/a%7Cb") != std::string::npos,
                "Link destinations cannot introduce table columns");

        source->reset("| A | B |\n| --- | --- |\n");
        e.refresh();
        e.key(key(XKB_KEY_a, true));
        e.insert("");
        require(source->text().empty(), "Select all can remove a header-only table");

        for (const auto& value : {"- item", "+ item", "1. item", "2) item", "> quote"}) {
            source->reset("A | B\n--- | ---\nC | D\n");
            e.refresh();
            select(e, "A");
            e.insert(value);
            require(e.error.empty() &&
                        e.editor.document->text().find(value) != std::string::npos &&
                        parse_markdown(source->text()).blocks.front().kind == BlockKind::table_row,
                    "List markers in a first cell stay literal without outer pipes");
        }
        source->reset("A | B\n--- | ---\nC | D\n");
        e.refresh();
        select(e, "A");
        e.insert("1");
        e.insert(".");
        e.insert(" item");
        require(e.editor.document->text().find("1. item") != std::string::npos &&
                    parse_markdown(source->text()).blocks.front().kind == BlockKind::table_row,
                "Separately typed punctuation cannot complete a Markdown list marker");
        const auto unbounded_table = source->text();
        select(e, "1. item");
        e.insert("    indented");
        require(source->text() == unbounded_table && !e.error.empty(),
                "Prospective parsing prevents first-cell indentation from destroying a table");
        e.insert("");
        require(source->text() == unbounded_table && !e.error.empty(),
                "Removing a boundary-less header cell cannot silently drop a column");

        for (const auto& fixture : std::vector<std::string>{
                 "> | A | B |\n> | --- | --- |\n> | C | D |\n",
                 "- A | B\n  --- | ---\n  C | D\n",
                 "| A | B |\n| --- | --- |\n| only one |\n",
                 "| A | B |\n| --- | --- |\n| ![picture](x.png) | text |\n",
                 "| A | B |\n| --- | --- |\n| `a\\|b` | text |\n"}) {
            source->reset(fixture);
            e.refresh();
            require(e.editor.document->text().find("Table — edit") != std::string::npos,
                    "Complex tables retain the safe Source fallback");
        }

        const std::vector<std::string> fixtures{
            "**bold** and plain",  "some *italic* [link](https://example.test)",
            "a &amp; b \\*c",      "👩‍💻 **你好** café",
            "Paragraph\n\nSecond", "`code`"};
        for (const auto& fixture : fixtures) {
            source->reset(fixture);
            e.refresh();
            const auto view = e.editor.document->text();
            Document positions(view);
            for (std::size_t at = 0;; at = positions.next_grapheme(at)) {
                source->reset(fixture);
                e.refresh();
                e.select_source(0, 0);
                e.editor.select(at, at);
                e.insert("Z");
                auto expected = view;
                expected.insert(at, "Z");
                if (e.editor.document->text() != expected)
                    throw std::runtime_error("Boundary insertion in " + fixture + " at " +
                                             std::to_string(at) + " produced " +
                                             e.editor.document->text() + " source " +
                                             source->text() + " error " + e.error);
                e.key(key(XKB_KEY_z, true));
                require(source->text() == fixture,
                        "Boundary insertion undo restores exact Markdown bytes");
                if (at == view.size())
                    break;
            }
        }
        std::cout
            << "Formatted source mapping, edits, undo, Unicode, tasks and composition passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
