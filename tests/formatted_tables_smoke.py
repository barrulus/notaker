#!/usr/bin/env python3
"""Edit a Markdown table through the native formatted editor on a private desktop."""

import argparse
import os
import tempfile
from pathlib import Path

from chrome_smoke import ChromeScenario
from gui_smoke import require, wait_for
from performance_smoke import events


def run(args):
    with tempfile.TemporaryDirectory(prefix="nttables-") as runtime:
        os.chmod(runtime, 0o700)
        s = ChromeScenario(args, runtime)
        try:
            note = s.library / "Journal/table.md"
            note.parent.mkdir(parents=True)
            original = "# Table editing\n\n| Name | Status |\n| --- | :---: |\n| Alpha | Open |\n"
            note.write_text(original)
            trace = s.root / "events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            s.start()
            app = s.launch([args.binary.resolve(), "--library", s.library], "app")
            s.focus("notaker")
            wait_for("table loaded", lambda: any(e.get("event") == "document_loaded" for e in events(trace)))
            s.key("Home", ctrl=True)
            for _ in range(4):
                s.key("Down")
            s.key("Home")
            for _ in range(2):
                s.key("Right")
            for _ in range(5):
                s.key("Right", shift=True)
            s.key("p", ctrl=True, shift=True)
            wait_for("formatted mode", lambda: any(e.get("event") == "formatted_mode" and e.get("enabled") for e in events(trace)))
            s.type_text("Beta")
            s.key("s", ctrl=True)
            wait_for("edited cell", lambda: "| Beta | Open |" in note.read_text())
            require("| --- | :---: |" in note.read_text(), "Cell editing changed alignment delimiters")
            s.screenshot("01-table-cell-editing")
            s.key("Tab")
            s.type_text("Done | checked")
            s.key("s", ctrl=True)
            wait_for("escaped table pipe", lambda: r"Done \| checked" in note.read_text())
            s.key("Tab")
            s.type_text("Gamma")
            s.key("Tab")
            s.type_text("Pending")
            s.key("s", ctrl=True)
            wait_for("new row", lambda: "Gamma" in note.read_text() and "Pending" in note.read_text())
            s.screenshot("02-table-row-added")
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for("table edit undo", lambda: "Pending" not in note.read_text())
            s.key("z", ctrl=True, shift=True)
            s.key("s", ctrl=True)
            wait_for("table edit redo", lambda: "Pending" in note.read_text())
            main = s.focus("notaker")
            if not main.get("floating", False):
                s.ipc("msg", "window-toggle-floating", main["id"])
                wait_for("floating window", lambda: s.window("notaker").get("floating"))
            main = s.window("notaker")
            s.drag("notaker", (main["w"] - 2, main["h"] / 2), (400, main["h"] / 2))
            wait_for("minimum width", lambda: s.window("notaker")["w"] == 760)
            s.screenshot("03-minimum-width-formatted-toolbar")
            before_switch = note.read_bytes()
            s.key("p", ctrl=True)
            s.screenshot("04-table-source-roundtrip")
            require(note.read_bytes() == before_switch, "Mode switch changed Markdown")
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application did not close cleanly")
            s.record("Native formatted table edits, escaped pipes, Tab row creation and undo/redo preserve Markdown")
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
