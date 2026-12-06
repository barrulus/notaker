#include "formatted_editor.hpp"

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
                expected.insert(
                    at, at > 0 && at < view.size() && view[at - 1] == '\n' && view[at] == '\n'
                            ? "\nZ\n"
                            : "Z");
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
