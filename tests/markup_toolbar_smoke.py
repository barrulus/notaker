#!/usr/bin/env python3
"""Exercise Markdown toolbar commands in Live, Source, and compact Scratch."""
from chrome_smoke import ChromeScenario, main
from gui_smoke import require, wait_for


class MarkupScenario(ChromeScenario):
    initial_editor_mode = None

    def command(self, index):
        self.key("F10")
        self.key("Home")
        for _ in range(index):
            self.key("Down")
        self.key("Return")

    def exercise(self):
        self.start()
        app = self.launch([self.args.binary.resolve(), "--library", self.library], "markup-app")
        self.focus("notaker")
        self.type_text("alpha beta")
        self.key("s", ctrl=True)
        note = wait_for("note saved", lambda: next(iter(self.notes_containing("alpha beta")), None))

        def body():
            return note.read_text().split("---\n", 2)[2]

        def saved(expected):
            self.key("s", ctrl=True)
            wait_for("formatted source " + repr(expected), lambda: body() == expected)

        self.key("Home", ctrl=True)
        self.key("End", shift=True)
        self.command(7)  # H2
        saved("## alpha beta")
        # Use the visible Bold button, keeping the selection through a pointer click.
        self.click("notaker", 399, 255)
        saved("## **alpha beta**")
        self.command(2)  # Strike
        saved("## **~~alpha beta~~**")
        self.screenshot("01-active-inline-styles")
        self.command(23)  # Clear inline formatting
        saved("## alpha beta")
        self.command(5)  # Paragraph
        saved("alpha beta")
        self.command(13)  # Numbered list
        saved("1. alpha beta")
        self.command(14)  # Checklist
        saved("- [ ] alpha beta")
        self.command(15)  # Quote
        saved("> - [ ] alpha beta")
        self.command(5)
        saved("alpha beta")
        self.command(4)  # Link
        self.type_text("https://example.test/a b")
        self.key("Return")
        saved("[alpha beta](https://example.test/a%20b)")
        self.command(24)  # Undo
        saved("alpha beta")
        self.command(25)  # Redo
        saved("[alpha beta](https://example.test/a%20b)")
        self.screenshot("02-formatting-and-undo")
        self.click("notaker", 450, 216)  # Source
        self.key("a", ctrl=True)
        self.type_text("one\ntwo")
        self.key("a", ctrl=True)
        self.command(12)
        saved("- one\n- two")
        self.screenshot("03-source-toolbar")
        self.key("a", ctrl=True)
        self.type_text("Source table")
        self.command(17)
        self.key("Return")
        self.key("s", ctrl=True)
        require(b"| Column 1 |" in self.copied_text(b"| Column 1 |"),
                "Inserting a table switched away from Source")
        self.key("n", ctrl=True)
        self.type_text("code content")
        self.command(16)
        self.type_text("python")
        self.key("Return")
        self.key("s", ctrl=True)
        wait_for("code block", lambda: self.notes_containing("```python\ncode content\n```"))
        self.key("j", ctrl=True)
        scratch = self.focus("notaker-scratch")
        self.type_text("Scratch formatting")
        self.command(8)  # H3
        self.key("s", ctrl=True)
        wait_for("scratch heading", lambda: self.notes_containing("### Scratch formatting"))
        self.key("F10")
        self.screenshot("04-scratch-format-menu")
        self.key("Escape")
        if not scratch.get("floating", False):
            self.ipc("msg", "window-toggle-floating", scratch["id"])
            wait_for("floating scratch", lambda: self.window("notaker-scratch").get("floating"))
        scratch = self.window("notaker-scratch")
        self.drag("notaker-scratch", (scratch["w"] - 2, scratch["h"] / 2), (300, scratch["h"] / 2))
        self.screenshot("05-narrow-scratch-toolbar")
        self.command(18)  # Image, reachable even when toolbar is narrow
        self.type_text("images/example.png")
        self.key("Return")
        self.key("s", ctrl=True)
        wait_for("scratch image reference", lambda: self.notes_containing("images/example.png"))
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Toolbar app failed to close")
        self.record("Toolbar pointer/keyboard actions preserve selections; headings, styles, lists, links, undo/redo, Source and narrow Scratch work")


if __name__ == "__main__":
    main(MarkupScenario)
