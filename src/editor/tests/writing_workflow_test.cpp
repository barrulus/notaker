#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "formatted_editor.hpp"
#include "prose_paste.hpp"

using namespace notaker;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

ui::KeyEvent key(xkb_keysym_t sym, bool ctrl = false, bool shift = false) {
    return {.keysym = sym, .modifiers = {.ctrl = ctrl, .shift = shift}};
}

void expect_view(FormattedEditor& editor, const std::string& expected) {
    require(editor.error.empty(), editor.error);
    const auto actual = editor.editor.document->text();
    require(actual == expected,
            "Expected rendered text [" + expected + "] but got [" + actual + "]");
}

void round_trip(FormattedEditor& editor, const std::shared_ptr<Document>& source) {
    const auto text = source->text();
    const auto view = editor.editor.document->text();
    const auto cursor = editor.source_cursor();
    const auto anchor = editor.source_anchor();
    FormattedEditor reopened(source);
    reopened.select_source(cursor, anchor);
    expect_view(reopened, view);
    require(source->text() == text, "Opening and selecting in Live edit changed source bytes");
    require(reopened.editor.cursor == editor.editor.cursor &&
                reopened.editor.anchor == editor.editor.anchor,
            "Source/Live round trip moved the selection");
}
}  // namespace

int main() {
    unsigned failures = 0;
    auto test = [&](const char* name, const std::function<void()>& run) {
        try {
            run();
            std::cout << "PASS: " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL: " << name << ": " << e.what() << '\n';
        }
    };

    test("plain-text paste conversion retains blank lines and surrounding prose", [] {
        require(formatted_prose_paste("one\n\ntwo\nthree", "\n") == "one\n\ntwo  \nthree",
                "Pasted paragraph breaks gained hard-break spaces");
        require(formatted_prose_paste("one\r\n\r\ntwo\r\nthree", "\n") == "one\n\ntwo  \nthree",
                "Windows clipboard newlines did not normalize to Unix note newlines");
        require(formatted_prose_paste("one\n\ntwo\nthree", "\r\n") == "one\r\n\r\ntwo  \r\nthree",
                "Pasted Unix text did not use Windows note newlines");
        require(formatted_prose_paste("\nMiddle\n", "\n", "Before", "After") == "  \nMiddle  \n",
                "Leading and trailing pasted breaks disappear inside existing prose");
        require(formatted_prose_paste("\nMiddle\n", "\n") == "\nMiddle\n",
                "Leading and trailing blank lines in an empty note gained spaces");
        require(formatted_prose_paste("\n\n", "\n", "Before", "After") == "\n\n",
                "Pasted blank paragraph became whitespace-filled lines");
        require(formatted_prose_paste("**literal** & [text]\nnext", "\n") ==
                    "\\*\\*literal\\*\\* \\& \\[text\\]  \nnext",
                "Pasted Markdown punctuation was interpreted instead of escaped");
    });

    test("write, undo, redo and reopen a spaced note", [] {
        auto source = std::make_shared<Document>();
        FormattedEditor editor(source);
        editor.key({.text = "First thought"});
        for (int i = 0; i < 3; ++i)
            editor.key(key(XKB_KEY_Return));
        const auto before = source->text();
        editor.key({.text = "Another thought"});
        expect_view(editor, "First thought\n\n\nAnother thought");
        round_trip(editor, source);
        editor.key(key(XKB_KEY_z, true));
        require(source->text() == before, "Undo failed to restore spacing before typing");
        editor.key(key(XKB_KEY_z, true, true));
        expect_view(editor, "First thought\n\n\nAnother thought");
    });

    test("Enter and deletion preserve each LF and CRLF line", [] {
        for (const std::string newline : {"\n", "\r\n"}) {
            auto source = std::make_shared<Document>("First" + newline + newline + "Last");
            FormattedEditor editor(source);
            editor.editor.select(6, 6);
            editor.key(key(XKB_KEY_BackSpace));
            expect_view(editor, "First\nLast");
            require(source->text() == "First" + newline + "Last", "Backspace removed wrong bytes");
            editor.key(key(XKB_KEY_Delete));
            expect_view(editor, "FirstLast");
            require(source->text() == "FirstLast", "Delete left a carriage return or blank line");
            editor.key(key(XKB_KEY_Return));
            expect_view(editor, "First\nLast");
            editor.key(key(XKB_KEY_z, true));
            expect_view(editor, "FirstLast");
            editor.key(key(XKB_KEY_z, true, true));
            expect_view(editor, "First\nLast");
            round_trip(editor, source);

            source->reset("First" + newline + "Last");
            editor.refresh();
            editor.select_source(5, 5);
            editor.key(key(XKB_KEY_Return));
            require(source->text() == "First" + newline + newline + "Last", "Enter doubled CRLF");
            expect_view(editor, "First\n\nLast");
            editor.key(key(XKB_KEY_Delete));
            expect_view(editor, "First\nLast");
            editor.key(key(XKB_KEY_BackSpace));
            expect_view(editor, "FirstLast");
        }
    });

    test("type and edit fenced code without escaping markers", [] {
        for (const std::string marker : {"```", "~~~"}) {
            auto source = std::make_shared<Document>();
            FormattedEditor editor(source);
            for (char c : marker + "cpp")
                editor.key({.text = std::string(1, c)});
            editor.key(key(XKB_KEY_Return));
            editor.key({.text = "auto& some_value = values[0];"});
            editor.key(key(XKB_KEY_Return));
            editor.key(key(XKB_KEY_Return));
            editor.key({.text = "std::vector<int> other_value;"});
            editor.key(key(XKB_KEY_Return));
            for (char c : marker)
                editor.key({.text = std::string(1, c)});
            editor.key(key(XKB_KEY_Return));
            editor.key({.text = "After code"});
            const auto expected =
                marker + "cpp\nauto& some_value = values[0];\n\nstd::vector<int> other_value;\n" +
                marker + "\nAfter code";
            require(source->text() == expected, "Typed fence changed source: " + source->text());
            expect_view(editor, expected);
            require(parse_markdown(source->text()).fences.size() == 1 &&
                        parse_markdown(source->text()).fences.front().closed,
                    "Typed code was not parsed as a closed code block");
            round_trip(editor, source);
            editor.key(key(XKB_KEY_z, true));
            require(!source->text().ends_with("After code"), "Code typing cannot be undone");
            editor.key(key(XKB_KEY_z, true, true));
            require(source->text() == expected, "Code typing cannot be redone");
        }
    });

    test("paste a CRLF code fence and remove an empty code line", [] {
        auto source = std::make_shared<Document>("Before\r\n\r\n");
        FormattedEditor editor(source);
        editor.select_source(source->size(), source->size());
        editor.insert("```python\r\nprint('hello')\r\n\r\nprint('world')\r\n```\r\n");
        expect_view(editor, "Before\n\n```python\nprint('hello')\n\nprint('world')\n```\n");
        const auto before = source->text();
        const auto blank = editor.editor.document->text().find("\n\nprint");
        editor.editor.select(blank + 1, blank + 1);
        editor.key(key(XKB_KEY_Delete));
        expect_view(editor, "Before\n\n```python\nprint('hello')\nprint('world')\n```\n");
        require(source->text().find("print('hello')\r\nprint('world')") != std::string::npos,
                "Deleting a code line damaged CRLF");
        round_trip(editor, source);
        editor.key(key(XKB_KEY_z, true));
        require(source->text() == before, "Code deletion undo did not restore exact bytes");
    });

    test("paste over a whole multi-paragraph note", [] {
        auto source = std::make_shared<Document>("Old paragraph\n\nAnother paragraph");
        FormattedEditor editor(source);
        editor.key(key(XKB_KEY_a, true));
        editor.insert("First pasted line\nSecond pasted line");
        expect_view(editor, "First pasted line\nSecond pasted line");
        round_trip(editor, source);
        editor.key(key(XKB_KEY_z, true));
        require(source->text() == "Old paragraph\n\nAnother paragraph",
                "Paste undo changed old note");
    });

    test("paste paragraphs into prose", [] {
        auto source = std::make_shared<Document>("Prefix ");
        FormattedEditor editor(source);
        editor.select_source(source->size(), source->size());
        editor.insert("one\n\ntwo\nthree");
        expect_view(editor, "Prefix one\n\ntwo\nthree");
        round_trip(editor, source);
    });

    test("paste leading and trailing line breaks into a sentence", [] {
        auto source = std::make_shared<Document>("BeforeAfter");
        FormattedEditor editor(source);
        editor.editor.select(6, 6);
        editor.insert("\nMiddle\n");
        expect_view(editor, "Before\nMiddle\nAfter");
        round_trip(editor, source);
        editor.key(key(XKB_KEY_z, true));
        require(source->text() == "BeforeAfter", "Undo failed to restore the joined sentence");
    });

    test("paste leading and trailing blank lines into an empty note", [] {
        auto source = std::make_shared<Document>();
        FormattedEditor editor(source);
        editor.insert("\nMiddle\n");
        expect_view(editor, "\nMiddle\n");
        round_trip(editor, source);
    });

    test("paste paragraphs over selected bold text", [] {
        auto source = std::make_shared<Document>("Before **bold** after");
        FormattedEditor editor(source);
        const auto word = editor.editor.document->text().find("bold");
        editor.editor.select(word, word + 4);
        editor.insert("First\n\nSecond");
        expect_view(editor, "Before First\n\nSecond after");
        round_trip(editor, source);
        editor.key(key(XKB_KEY_z, true));
        require(source->text() == "Before **bold** after", "Undo failed to restore bold selection");
    });

    test("type immediately below a heading", [] {
        auto source = std::make_shared<Document>("# Heading\n\n\n\nBody");
        FormattedEditor editor(source);
        const auto first_gap = editor.editor.document->text().find('\n');
        editor.editor.select(first_gap + 1, first_gap + 1);
        editor.key({.text = "New paragraph"});
        expect_view(editor, "Heading\nNew paragraph\n\n\nBody");
        round_trip(editor, source);
    });

    test("type immediately above a heading", [] {
        auto source = std::make_shared<Document>("Body\n\n\n\n# Heading");
        FormattedEditor editor(source);
        const auto heading = editor.editor.document->text().find("Heading");
        editor.editor.select(heading - 1, heading - 1);
        editor.key({.text = "New paragraph"});
        expect_view(editor, "Body\n\n\nNew paragraph\nHeading");
        round_trip(editor, source);
    });

    test("split a formatted checklist item and exit the list", [] {
        auto source = std::make_shared<Document>("- [ ] **FirstSecond**");
        FormattedEditor editor(source);
        const auto middle = editor.editor.document->text().find("Second");
        editor.editor.select(middle, middle);
        editor.key(key(XKB_KEY_Return));
        require(source->text() == "- [ ] **First**\n- [ ] **Second**",
                "Splitting a bold checklist item did not preserve formatting: " + source->text());
        editor.select_source(source->size(), source->size());
        editor.key(key(XKB_KEY_Return));
        editor.key(key(XKB_KEY_Return));
        editor.key({.text = "Summary"});
        require(source->text().ends_with("**Second**\n\nSummary"),
                "Exiting a formatted checklist lost the summary: " + source->text());
        round_trip(editor, source);
    });

    test("continue and exit a Windows-line-ending numbered list", [] {
        auto source = std::make_shared<Document>("9. First\r\n");
        FormattedEditor editor(source);
        editor.select_source(8, 8);
        editor.key(key(XKB_KEY_Return));
        editor.key({.text = "Second"});
        require(source->text() == "9. First\r\n10. Second\r\n",
                "Numbered continuation changed CRLF bytes");
        editor.key(key(XKB_KEY_Return));
        editor.key(key(XKB_KEY_Return));
        editor.key({.text = "Done"});
        require(source->text() == "9. First\r\n10. Second\r\n\r\nDone\r\n",
                "Exiting a numbered list changed CRLF bytes: " + source->text());
        round_trip(editor, source);
    });

    test("replace prose across formatting and paragraph boundaries", [] {
        auto source = std::make_shared<Document>(
            "Keep this.\n\nOne **bold** sentence.\n\nAnother sentence.\n\nKeep that.");
        FormattedEditor editor(source);
        const auto view = editor.editor.document->text();
        const auto first = view.find("One"), last = view.find("\n\nKeep that.");
        editor.editor.select(first, last);
        editor.insert("Replacement");
        require(source->text() == "Keep this.\n\nReplacement\n\nKeep that.",
                "Replacing selected paragraphs changed unrelated text: " + source->text());
        round_trip(editor, source);
        editor.key(key(XKB_KEY_z, true));
        require(source->text() ==
                    "Keep this.\n\nOne **bold** sentence.\n\nAnother sentence.\n\nKeep that.",
                "Selection replacement undo failed");
    });

    test("paste Unicode into a link then reopen and continue typing", [] {
        auto source = std::make_shared<Document>("Before [label](https://example.test) after");
        FormattedEditor editor(source);
        const auto label = editor.editor.document->text().find("label");
        editor.editor.select(label, label + 5);
        editor.insert("日本語 👩‍💻");
        round_trip(editor, source);
        FormattedEditor reopened(source);
        reopened.select_source(editor.source_cursor(), editor.source_cursor());
        reopened.key({.text = "!"});
        require(source->text() == "Before [日本語 👩‍💻!](https://example.test) after",
                "Reopening at the link end changed insertion affinity: " + source->text());
    });

    test("external edit preserves a selected phrase", [] {
        auto source = std::make_shared<Document>("One\n\nSelected phrase\n\nLast");
        FormattedEditor editor(source);
        const auto phrase = editor.editor.document->text().find("Selected phrase");
        editor.editor.select(phrase, phrase + 15);
        source->replace(0, 0, "External paragraph\n\n");
        editor.refresh();
        require(editor.editor.selected() == "Selected phrase",
                "External insertion lost the selected phrase");
        editor.insert("Updated phrase");
        require(source->text() == "External paragraph\n\nOne\n\nUpdated phrase\n\nLast",
                "Typing after an external edit changed the wrong paragraph");
        round_trip(editor, source);
    });

    return failures ? 1 : 0;
}
