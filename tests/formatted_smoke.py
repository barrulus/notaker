#!/usr/bin/env python3
"""Check formatted editing and embedded task controls on a private desktop."""
import argparse
import json
import os
import tempfile
from pathlib import Path

from chrome_smoke import ChromeScenario
from gui_smoke import require, wait_for
from performance_smoke import events


def run(args):
    with tempfile.TemporaryDirectory(prefix="ntformatted-") as runtime:
        os.chmod(runtime, 0o700)
        s = ChromeScenario(args, runtime)
        try:
            note = s.library / "Journal" / "formatted.md"
            note.parent.mkdir(parents=True)
            original = (
                "# Rich note\n\nHello **world**.\n\n"
                "```task\nid: shopping\ntitle: Buy gifts\ndone: false\n"
                "target: 2026-12-16\ndepends_on: []\norder: 1024\n"
                "custom: retain this field\n```\n\n"
                "- [ ] Stocking fillers\n- [x] Gift cards\n\nTail prose.\n"
            )
            note.write_text(original)
            state = s.library / ".notaker"
            state.mkdir()
            (state / "ui.json").write_text(json.dumps({"formatter_offer_dismissed": True,
                                                      "scratch": "Journal/formatted.md"}))
            s.start()
            trace = s.root / "events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            s.launch([args.binary.resolve(), "--library", s.library], "app")
            s.focus("notaker")
            wait_for("loaded note", lambda: any(e.get("event") == "document_loaded" for e in events(trace)))
            s.key("p", ctrl=True)
            wait_for("preview", lambda: any(e.get("event") == "preview_ready" for e in events(trace)))
            s.screenshot("01-task-button-preview")
            s.click("notaker", 400, 385)
            wait_for("task modal", lambda: any(e.get("event") == "task_form_opened" and e.get("id") == "shopping" for e in events(trace)))
            s.screenshot("02-task-modal-from-preview")
            s.key("Escape")
            require(note.read_text() == original, "Cancelling task modal changed source")
            s.click("notaker", 400, 385)
            s.key("t")
            s.key("a", ctrl=True)
            s.type_text("Buy presents")
            s.key("Return")
            s.key("Return", ctrl=True)
            wait_for("task title saved", lambda: 'title: "Buy presents"' in note.read_text())
            require("custom: retain this field" in note.read_text(), "Task modal lost unknown metadata")
            s.click("notaker", 305, 428)
            wait_for("preview checkbox saved", lambda: "- [x] Stocking fillers" in note.read_text())
            s.key("z", ctrl=True)
            wait_for("preview checkbox undo", lambda: "- [ ] Stocking fillers" in note.read_text())
            s.click("notaker", 340, 216)
            wait_for("formatted editing enabled", lambda: any(e.get("event") == "formatted_mode" and e.get("enabled") for e in events(trace)))
            s.screenshot("03-live-formatted")
            s.key("Home", ctrl=True)
            s.key("Down")
            s.key("Down")
            s.key("Home")
            for _ in range(6):
                s.key("Right")
            for _ in range(5):
                s.key("Right", shift=True)
            s.type_text("friends")
            s.key("s", ctrl=True)
            wait_for("formatted typing saved", lambda: "Hello **friends**." in note.read_text())
            require("custom: retain this field" in note.read_text(), "Prose typing changed task metadata")
            s.screenshot("04-formatted-text-edited")
            # Select text through the rendered editor and change the link destination.
            s.key("Home", ctrl=True)
            for _ in range(4):
                s.key("Right", shift=True)
            s.key("k", ctrl=True)
            s.type_text("https://example.test/notes")
            s.key("Return")
            s.key("s", ctrl=True)
            wait_for("formatted link saved", lambda: "[Rich](https://example.test/notes)" in note.read_text())
            # Task controls are keyboard reachable in the live editor.
            s.key("Tab")
            before = len(events(trace))
            s.key("Return")
            wait_for("live task modal", lambda: any(e.get("event") == "task_form_opened" and e.get("id") == "shopping" for e in events(trace)[before:]))
            s.key("Escape")
            s.key("p", ctrl=True)
            s.screenshot("05-source-round-trip")
            require("Hello **friends**." in note.read_text() and "- [ ] Stocking fillers" in note.read_text(), "Mode switching changed source")
            s.run([args.binary.resolve(), "--library", s.library, "--scratch"])
            s.focus("notaker-scratch")
            s.key("p", ctrl=True, shift=True)
            s.copied_text(b"Tail prose.")
            s.key("End", ctrl=True)
            s.type_text("Shared tail.")
            s.key("s", ctrl=True)
            wait_for("scratch formatted edit saved", lambda: "Shared tail." in note.read_text())
            s.screenshot("06-shared-scratch-formatted")
            s.focus("notaker")
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for("shared source undo", lambda: "Shared tail." not in note.read_text())
            s.record("Task buttons, modal save/cancel, checkbox undo, live formatted typing and links preserve Markdown")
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
