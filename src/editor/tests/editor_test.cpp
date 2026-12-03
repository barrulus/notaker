#include "editor.hpp"

#include <iostream>
#include <rummage/ui/offscreen.hpp>
#include <stdexcept>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace notaker;

void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

ui::KeyEvent key(xkb_keysym_t sym, bool ctrl = false, bool shift = false) {
    return {.keysym = sym, .modifiers = {.ctrl = ctrl, .shift = shift}};
}

int main() {
    try {
        auto d = std::make_shared<Document>();
        Editor e(d);
        e.key({.text = "a"});
        e.key({.text = "b"});
        e.key({.text = "c"});
        require(d->text() == "abc" && e.cursor == 3, "Typing preserves caret");
        e.key(key(XKB_KEY_z, true));
        require(d->text().empty() && e.cursor == 0, "Grouped typing undo");
        e.key(key(XKB_KEY_z, true, true));
        require(d->text() == "abc" && e.cursor == 3, "Redo caret");
        e.key(key(XKB_KEY_Left));
        e.key({.text = "X"});
        e.key(key(XKB_KEY_z, true));
        require(d->text() == "abc" && e.cursor == 2, "Movement breaks undo group");
        d->reset("á👩‍💻z");
        e.select(d->size() - 1, d->size() - 1);
        e.key(key(XKB_KEY_BackSpace));
        require(d->text() == "áz" && e.cursor == 3, "Backspace removes whole emoji grapheme");
        e.key(key(XKB_KEY_BackSpace));
        require(d->text() == "z" && e.cursor == 0, "Backspace removes combining cluster");
        d->reset("one two three");
        e.select(0, 0);
        e.key(key(XKB_KEY_Right, true));
        require(e.cursor == 5, "Ctrl+Right recognizes nonbreaking Unicode space");
        e.key(key(XKB_KEY_Right, true, true));
        require(e.selected() == "two ", "Word selection recognizes Unicode em space");
        e.key(key(XKB_KEY_Left, true));
        require(e.cursor == 5 && e.anchor == 5, "Ctrl+Left finds Unicode word boundary");
        e.key(key(XKB_KEY_BackSpace, true));
        require(d->text() == "two three", "Ctrl+Backspace removes word and Unicode separator");
        e.key(key(XKB_KEY_z, true));
        require(d->text() == "one two three", "Unicode word deletion undo restores exact bytes");
        d->reset("one\ntwo");
        e.select(0, d->size());
        e.key(key(XKB_KEY_Tab));
        require(d->text() == "    one\n    two", "Indent selected lines");
        e.key(key(XKB_KEY_Tab, false, true));
        require(d->text() == "one\ntwo", "Unindent selected lines");
        e.select(5, 5);
        e.key(key(XKB_KEY_Home, false, true));
        require(e.selected() == "t", "Shift+Home selects to logical row start");
        e.key(key(XKB_KEY_End, true, true));
        require(e.selected() == "wo", "Ctrl+Shift+End selects to document end");
        e.key(key(XKB_KEY_Home, true));
        require(e.cursor == 0 && e.anchor == 0, "Ctrl+Home collapses selection at document start");
        d->reset("last");
        e.select(4, 4);
        e.key(key(XKB_KEY_Tab, false, true));
        require(d->text() == "last", "Unindent final line without newline");
        d->reset("a\r\nb");
        e.select(1, 1);
        e.key(key(XKB_KEY_Return));
        require(d->text() == "a\r\n\r\nb", "CRLF return");
        d->reset("ab");
        e.select(1, 1);
        e.key({.input_edit = ui::TextInputEdit{.preedit = "に", .begin = 3, .end = 3}});
        require(d->text() == "ab", "Preedit is not persisted");
        e.key({.input_edit = ui::TextInputEdit{.commit = std::string("日本")}});
        require(d->text() == "a日本b" && e.cursor == 7, "Composition commit");
        e.key({.input_edit = ui::TextInputEdit{.commit = std::string("x"), .before = 3}});
        require(d->text() == "a日xb", "Composition surrounding deletion");
        const auto before = d->text();
        e.key({.input_edit = ui::TextInputEdit{.commit = std::string("\xff")}});
        require(d->text() == before, "Invalid composition is rejected");
        d->reset(std::string(6000, 'x'));
        e.select(0, 6000);
        auto input = e.input_state();
        require(input.text.size() <= 4000 && input.cursor >= 0 && input.anchor >= 0 &&
                    static_cast<std::size_t>(input.cursor) <= input.text.size(),
                "Large selection input state bounded");
        // Two windows share a document but can receive paste before their next redraw.
        d->reset("long shared document");
        e.select(5, d->size());
        Editor other(d);
        other.select(0, d->size());
        other.insert("é");
        require(e.selected().empty(), "Stale shared selection clamps after shrink");
        e.insert("x");
        require(d->text() == "éx", "Paste with stale shared caret stays in bounds");
        e.cursor = 1;  // A formerly valid byte offset now falls inside a UTF-8 scalar.
        e.anchor = 2;
        require(e.selected() == "é", "Selection normalizes UTF-8 boundaries");
        e.normalize_selection();
        require(e.cursor == 0 && e.anchor == 2, "Explicit caret normalization");

        bool writable = false;
        e.can_edit = [&] { return writable; };
        const auto locked_text = d->text();
        e.insert("blocked");
        e.key(key(XKB_KEY_z, true));
        require(d->text() == locked_text, "Operation freeze guards insert and undo");
        using Edit = rummage::core::AccessibleEdit;
        auto accessible = e.accessible_node();
        require(!accessible.editable, "Operation freeze reflected in accessibility");
        require(!accessible.perform(
                    {.kind = Edit::Kind::set_text, .text = "blocked", .first = 0, .last = 1}),
                "Accessibility cannot bypass operation freeze");
        bool copied = false, pasted = false;
        e.copy_text = [&](std::string) { copied = true; };
        e.paste_text = [&] { pasted = true; };
        require(!accessible.perform({.kind = Edit::Kind::cut, .first = 0, .last = 1}) &&
                    !accessible.perform({.kind = Edit::Kind::paste}) && !copied && !pasted,
                "Frozen accessibility cut and paste have no side effects");
        writable = true;
        require(accessible.perform(
                    {.kind = Edit::Kind::set_text, .text = "日", .first = 0, .last = 1}) &&
                    d->text() == "日x",
                "Retained accessibility callback rechecks edit permission dynamically");
        e.insert(std::string("a\0b", 3));
        e.insert(std::string("\xff"));
        e.key({.text = std::string("x\0y", 3)});
        require(d->text() == "日x", "Invalid UTF-8 and NUL insertions are rejected");
        require(!accessible.perform({.kind = Edit::Kind::set_text, .text = std::string("a\0b", 3)}),
                "Accessibility rejects NUL text");
        auto transient = std::make_unique<Editor>(d);
        auto stale = transient->accessible_node();
        transient.reset();
        require(!stale.perform({.kind = Edit::Kind::set_text, .text = "lost"}) &&
                    !stale.perform({.kind = Edit::Kind::focus}) && d->text() == "日x",
                "Retained accessibility callback is inert after editor destruction");
        Diagnostic oversized{0, 1, std::string(1024 * 1024, 'x'), "LONG"};
        auto tooltip = diagnostic_tooltip_text(oversized);
        require(tooltip.size() <= 4096 && Document::valid_utf8(tooltip) &&
                    tooltip.find("additional diagnostic text omitted") != std::string::npos &&
                    oversized.message.size() == 1024 * 1024,
                "Tooltip bounds displayed text while retaining full diagnostic");
        oversized.message = "a";
        for (int i = 0; i < 5000; ++i)
            oversized.message += "́";
        tooltip = diagnostic_tooltip_text(oversized);
        require(tooltip.size() <= 4096 && Document::valid_utf8(tooltip) &&
                    tooltip.find("á") == std::string::npos,
                "Tooltip drops an incomplete long combining grapheme");
        oversized.code.assign(1024 * 1024, 'c');
        tooltip = diagnostic_tooltip_text(oversized);
        require(tooltip.size() <= 4096 && Document::valid_utf8(tooltip),
                "Diagnostic code is included in tooltip input budget");
        std::cout << "Editor editing tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
