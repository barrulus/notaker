#include "markup.hpp"

#include <iostream>
#include <stdexcept>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "formatted_editor.hpp"

using namespace notaker;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::string apply(std::string source, std::size_t begin, std::size_t end, Markup action,
                  std::string argument = {}) {
    const auto change = markup_edit(source, begin, end, action, argument);
    require(change.error.empty(), change.error);
    source.replace(change.begin, change.count, change.text);
    require(change.anchor <= source.size() && change.cursor <= source.size(),
            "Selection outside result");
    return source;
}

int main() {
    try {
        for (const auto [action, marker] : {std::pair{Markup::bold, "**"},
                                            {Markup::italic, "*"},
                                            {Markup::strikethrough, "~~"}}) {
            auto source = std::make_shared<Document>("Before café after");
            FormattedEditor e(source);
            e.editor.select(7, 12);
            e.apply_markup(action);
            require(source->text() == "Before " + std::string(marker) + "café" + marker + " after",
                    "Inline wrapper incorrect");
            require(e.editor.selected() == "café", "Formatting lost Unicode selection");
            require(markup_state(source->text(), e.source_selection().first,
                                 e.source_selection().second)
                        .active(action),
                    "Active inline style missing");
            e.apply_markup(action);
            require(source->text() == "Before café after", "Inline formatting did not toggle off");
            e.key({.keysym = XKB_KEY_z, .modifiers = {.ctrl = true}});
            require(source->text().find(marker) != std::string::npos, "Formatting undo failed");
        }
        require(apply("hello", 0, 5, Markup::code) == "`hello`", "Inline code failed");
        require(apply("a`b", 0, 3, Markup::code) == "``a`b``", "Inline code delimiter collision");
        require(apply("**word**", 0, 8, Markup::bold) == "word",
                "Source selection did not toggle bold");
        require(apply(" hello ", 0, 7, Markup::bold) == " **hello** ", "Whitespace broke emphasis");
        require(apply("Heading", 0, 0, Markup::heading2) == "## Heading", "Heading insertion");
        require(apply("## Heading", 3, 10, Markup::heading3) == "### Heading",
                "Heading conversion");
        require(apply("Heading\n=======\nBody", 0, 7, Markup::paragraph) == "Heading\nBody",
                "Setext conversion");
        require(apply("one\ntwo\nthree", 0, 8, Markup::bullets) == "- one\n- two\nthree",
                "Selection includes following line");
        require(apply("one\r\ntwo", 0, 8, Markup::numbers) == "1. one\r\n2. two",
                "Numbered list or CRLF incorrect");
        require(apply("- one\n- two", 0, 11, Markup::checklist) == "- [ ] one\n- [ ] two",
                "Checklist conversion");
        require(apply("- [x] one", 6, 9, Markup::checklist) == "one", "Checklist toggle");
        require(apply("one\ntwo", 0, 7, Markup::quote) == "> one\n> two", "Quote selection");
        require(apply("> one\n> two", 0, 11, Markup::quote) == "one\ntwo", "Quote toggle");
        require(apply("- one\n- two", 0, 11, Markup::indent) == "  - one\n  - two", "List indent");
        require(apply("  - one\n  - two", 0, 15, Markup::outdent) == "- one\n- two",
                "List outdent");
        require(apply("one\n---\ntwo", 0, 11, Markup::quote) == "> one\n> ---\n> two",
                "Block conversion discarded a divider");
        require(apply("label", 0, 5, Markup::link, "https://example.test/a b") ==
                    "[label](https://example.test/a%20b)",
                "Link escaping");
        require(apply("[label](old)", 1, 6, Markup::link, "new") == "[label](new)",
                "Link update nested wrappers");
        require(apply("[label](old)", 1, 6, Markup::link) == "label", "Remove link");
        require(apply("", 0, 0, Markup::image, "picture.png") == "![Image](picture.png)",
                "Image insertion");
        require(apply("one **bold** *italic*", 0, 21, Markup::clear) == "one bold italic",
                "Clear styles lost text");
        require(apply("before **bold** after", 2, 18, Markup::clear) == "before bold after",
                "Partial run clearing lost text");
        require(apply("x = 1", 0, 5, Markup::code_block, "python") == "```python\nx = 1\n```\n",
                "Code block insertion");
        require(apply("a\r\nb", 0, 4, Markup::code_block, "text") == "```text\r\na\r\nb\r\n```\r\n",
                "CRLF code insertion");
        require(!markup_edit("```cpp\nx\n```", 7, 8, Markup::bold).error.empty(),
                "Code payload formatted as prose");
        require(!markup_edit("| A | B |\n| --- | --- |", 2, 3, Markup::heading1).error.empty(),
                "Table structure changed");
        require(apply("[label](old)", 3, 3, Markup::link, "new") == "[label](new)",
                "Caret link edit nested wrappers");
        require(apply("```cpp\nx = 1\n```\n", 8, 8, Markup::code_block, "python") ==
                    "```python\nx = 1\n```\n",
                "Code language edit changed payload");
        require(!markup_edit("| A | B |\n| --- | --- |", 2, 7, Markup::code).error.empty(),
                "Inline code swallowed table columns");
        auto divider_source = std::make_shared<Document>("Before");
        FormattedEditor divider(divider_source);
        divider.editor.select(6, 6);
        divider.apply_markup(Markup::rule);
        require(divider.editor.document->text().find("---") != std::string::npos,
                "Inserted divider is invisible in Live mode");
        divider.insert("After");
        require(divider_source->text().find("---\n\nAfter") != std::string::npos,
                "Divider insertion left an unusable caret");
        require(apply("**bold**", 3, 5, Markup::bold) == "**b**ol**d**",
                "Partial style toggle corrupted wrappers");
        require(apply("**bold** plain", 2, 14, Markup::bold) == "**bold plain**",
                "Mixed selection created nested identical styles");
        require(apply("\\*literal\\*", 0, 11, Markup::code) == "`*literal*`",
                "Code conversion exposed escape characters");
        require(apply("`*literal*`", 1, 10, Markup::code) == "\\*literal\\*",
                "Removing code interpreted its content as markup");
        auto source = std::make_shared<Document>();
        FormattedEditor e(source);
        e.apply_markup(Markup::bold);
        require(e.editor.selected() == "text", "Empty selection should provide replaceable text");
        e.insert("New bold text");
        require(source->text() == "**New bold text**", "Placeholder typing lost formatting");
        e.apply_markup(Markup::heading1);
        require(source->text() == "# **New bold text**",
                "Heading command changed inline formatting");
        e.can_edit = [] { return false; };
        e.apply_markup(Markup::quote);
        require(source->text() == "# **New bold text**", "Read-only formatting changed source");
        e.can_edit = {};
        e.editor.key({.input_edit = ui::TextInputEdit{.preedit = "draft"}});
        e.apply_markup(Markup::quote);
        require(source->text() == "# **New bold text**", "Formatting interrupted composition");
        std::cout
            << "Markup styles, lists, code, links, selections, Unicode, CRLF and undo passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
