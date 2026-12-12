#!/usr/bin/env python3
"""Check the live-edit default, table size picker, mode controls and tooltips."""

import argparse
import os
import tempfile
from pathlib import Path

from chrome_smoke import ChromeScenario
from gui_smoke import require, wait_for
from performance_smoke import events


class LiveScenario(ChromeScenario):
    initial_editor_mode = None


def run(args):
    with tempfile.TemporaryDirectory(prefix="ntlive-") as runtime:
        os.chmod(runtime, 0o700)
        s = LiveScenario(args, runtime)
        try:
            s.start()
            trace = s.root / "events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            binary = args.binary.resolve()
            app = s.launch([binary, "--library", s.library], "app")
            s.focus("notaker")
            wait_for("live editing by default", lambda: any(
                e.get("event") == "page_mode" and e.get("mode") == "live"
                and not e.get("scratch") for e in events(trace)))
            s.type_text("Title")
            capture = wait_for("first autosave", lambda: next(iter(s.notes_containing("Title")), None))
            s.type_text(" completed after autosave")
            wait_for("full first-line title", lambda:
                     'title: "Title completed after autosave"' in capture.read_text())
            s.key("Return")
            s.type_text("Second line")
            s.key("Return")
            s.key("Return")
            s.type_text("```python")
            s.key("Return")
            s.type_text('some_value = ["hello"]')
            s.key("Return")
            s.type_text("```")
            s.key("Return")
            s.type_text("After code")
            s.key("s", ctrl=True)
            expected_body = ('Title completed after autosave\nSecond line\n\n'
                             '```python\nsome_value = ["hello"]\n```\nAfter code')
            wait_for("single newlines and unescaped code", lambda:
                     capture.read_text().split("---\n", 2)[2] == expected_body)
            s.key("F2")
            s.type_text("Pinned live title")
            s.key("Return")
            s.key("Home", ctrl=True)
            s.key("End", shift=True)
            s.type_text("Corrected first line")
            s.key("s", ctrl=True)
            wait_for("explicit title retained", lambda:
                     'title: "Pinned live title"' in capture.read_text() and
                     "Corrected first line\nSecond line" in capture.read_text())
            s.screenshot("00-live-lines-code-and-title")
            s.key("n", ctrl=True)
            s.type_text("Live default note")
            s.key("s", ctrl=True)
            note = wait_for("live prose saved", lambda: next(iter(s.notes_containing("Live default note")), None))
            original = note.read_bytes()
            s.key("i", ctrl=True, alt=True)
            wait_for("table picker", lambda: any(e.get("event") == "table_picker_open" for e in events(trace)))
            s.screenshot("01-table-size-picker")
            s.type_text("0")
            s.key("Return")
            s.screenshot("01a-invalid-table-size")
            require(note.read_bytes() == original, "Invalid dimensions changed the note")
            s.key("Escape")
            require(note.read_bytes() == original, "Cancelling table insertion changed the note")

            s.key("i", ctrl=True, alt=True)
            s.key("a", ctrl=True)
            s.type_text("4")
            s.key("Tab")
            s.key("a", ctrl=True)
            s.type_text("2")
            s.screenshot("02-four-columns-two-rows")
            s.key("Return", ctrl=True)
            wait_for("chosen table dimensions", lambda: any(
                e.get("event") == "table_inserted" and e.get("columns") == 4
                and e.get("rows") == 2 for e in events(trace)))
            s.key("s", ctrl=True)

            def rows():
                return [line for line in note.read_text().splitlines() if line.startswith("|")]

            wait_for("table saved", lambda: len(rows()) == 4)
            require(all(line.count("|") == 5 for line in rows()), "Incorrect column count")
            for index, value in enumerate(("Project", "Owner", "Due", "State",
                                           "Desktop polish", "Me", "Today", "Done")):
                if index:
                    s.key("Tab")
                s.type_text(value)
            s.key("s", ctrl=True)
            wait_for("live cells saved", lambda: "Desktop polish" in note.read_text() and "Done" in note.read_text())
            s.screenshot("03-live-grid-and-toolbar")
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for("cell undo", lambda: "Done" not in note.read_text())
            s.key("z", ctrl=True, shift=True)
            s.key("s", ctrl=True)
            wait_for("cell redo", lambda: "Done" in note.read_text())

            # Text controls and icon controls must both explain their action.
            prior = len(events(trace))
            s.hover("notaker", 399, 256, "04-bold-tooltip")
            wait_for("formatting tooltip", lambda: any(
                e.get("event") == "tooltip_shown" and "Bold" in e.get("label", "")
                for e in events(trace)[prior:]))
            prior = len(events(trace))
            s.hover("notaker", 388, 216, "05-read-tooltip")
            wait_for("text-button tooltip", lambda: any(
                e.get("event") == "tooltip_shown" and "Read" in e.get("label", "")
                for e in events(trace)[prior:]))
            prior = len(events(trace))
            s.hover("notaker", 34, 85, "06-notebook-tooltip")
            wait_for("icon tooltip", lambda: any(
                e.get("event") == "tooltip_shown" and "notebook" in e.get("label", "").lower()
                for e in events(trace)[prior:]))

            before_modes = note.read_bytes()
            s.click("notaker", 388, 216)
            s.screenshot("07-read-mode")
            s.click("notaker", 450, 216)
            s.screenshot("08-source-mode")
            require(note.read_bytes() == before_modes, "Changing modes rewrote source")
            s.click("notaker", 320, 216)

            main = s.focus("notaker")
            if not main.get("floating", False):
                s.ipc("msg", "window-toggle-floating", main["id"])
                wait_for("floating window", lambda: s.window("notaker").get("floating"))
            main = s.window("notaker")
            s.drag("notaker", (main["w"] - 2, main["h"] / 2), (400, main["h"] / 2))
            wait_for("minimum width", lambda: s.window("notaker")["w"] == 760)
            s.screenshot("09-minimum-width-live-editor")

            s.click("notaker", 450, 216)
            prior = len(events(trace))
            s.key("n", ctrl=True)
            wait_for("chosen Source mode retained", lambda: any(
                e.get("event") == "page_mode" and e.get("mode") == "source"
                for e in events(trace)[prior:]))
            s.type_text("# Source mode retained")
            s.key("s", ctrl=True)
            source_note = wait_for("source note saved", lambda: next(iter(s.notes_containing("# Source mode retained")), None))
            require("\\#" not in source_note.read_text(), "Source typing was escaped as live text")
            s.click("notaker", 320, 216)
            prior = len(events(trace))
            s.key("n", ctrl=True, alt=True)
            s.type_text("mode-test.py")
            s.key("Return")
            wait_for("source file created", lambda: list(s.library.glob("Notebooks/**/mode-test.py")))
            wait_for("code stays in Source", lambda: any(
                e.get("event") == "page_mode" and e.get("mode") == "source"
                for e in events(trace)[prior:]))
            prior = len(events(trace))
            s.key("n", ctrl=True)
            wait_for("Markdown returns to Live edit", lambda: any(
                e.get("event") == "page_mode" and e.get("mode") == "live"
                for e in events(trace)[prior:]))
            prior = len(events(trace))
            s.type_text("::task")
            s.key("space")
            wait_for("task shortcut works in Live edit", lambda: any(
                e.get("event") == "task_form_opened" for e in events(trace)[prior:]))
            # Creation opens a title prompt over the task form.
            s.key("Escape")
            s.key("Escape")

            prior = len(events(trace))
            s.key("j", ctrl=True)
            s.focus("notaker-scratch")
            wait_for("scratch starts live", lambda: any(
                e.get("event") == "page_mode" and e.get("mode") == "live" and e.get("scratch")
                for e in events(trace)[prior:]))
            s.type_text("Scratch opens in live edit")
            s.key("s", ctrl=True)
            wait_for("scratch live save", lambda: s.notes_containing("Scratch opens in live edit"))
            s.key("i", ctrl=True, alt=True)
            s.screenshot("10-scratch-table-picker")
            s.key("Escape")
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application did not close cleanly")
            s.record("Main and scratch start live; sized table insertion, grid editing, undo, mode controls and tooltips work")
        finally:
            s.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--umbriel", default="/run/current-system/sw/bin/umbriel")
    parser.add_argument("--pointer-client", type=Path, required=True)
    parser.add_argument("--notes", type=int, default=0)
    run(parser.parse_args())
