#!/usr/bin/env python3
"""Exercise ordinary Live writing, table actions and images on a private desktop."""

import argparse
import os
import tempfile
from pathlib import Path

from gui_smoke import png_fixture, require, wait_for
from live_edit_smoke import LiveScenario
from performance_smoke import events


def run(args):
    with tempfile.TemporaryDirectory(prefix="ntwriting-") as runtime:
        os.chmod(runtime, 0o700)
        s = LiveScenario(args, runtime)
        try:
            note = s.library / "Journal/writing.md"
            note.parent.mkdir(parents=True)
            note.write_text("First")
            picture = s.library / "attachments/fixture.png"
            picture.parent.mkdir()
            picture.write_bytes(png_fixture())
            trace = s.root / "events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            s.start()
            app = s.launch([args.binary.resolve(), "--library", s.library], "app")
            s.focus("notaker")
            wait_for("live note loaded", lambda: any(
                e.get("event") == "page_mode" and e.get("mode") == "live" for e in events(trace)))
            s.key("End", ctrl=True)
            for _ in range(3):
                s.key("Return")
            s.type_text("Second")
            s.key("s", ctrl=True)
            wait_for("spaced note saved", lambda: note.read_text() == "First\n\n\n\n\n\nSecond")
            s.screenshot("01-blank-lines")

            s.key("a", ctrl=True)
            s.clipboard("text/plain", b"Before\n\nAfter", "paragraph-paste")
            s.key("v", ctrl=True)
            s.key("s", ctrl=True)
            wait_for("paragraph paste saved", lambda: note.read_text() == "Before\n\nAfter")

            fixture = ("# Writing\n\n| Name | Status |\n| --- | :---: |\n| Alpha | Open |\n\n"
                       "![Fixture](../attachments/fixture.png)\n\nAfter")
            s.key("p", ctrl=True)
            s.key("a", ctrl=True)
            s.clipboard("text/plain", fixture.encode(), "table-fixture")
            s.key("v", ctrl=True)
            s.key("Home", ctrl=True)
            for _ in range(4):
                s.key("Down")
            s.key("Home")
            s.key("Right")
            s.key("Right")
            s.key("p", ctrl=True)

            def table_action(index):
                prior = len(events(trace))
                s.click("notaker", 405, 255)
                for _ in range(index):
                    s.key("Down")
                s.screenshot("02-table-actions")
                s.key("Return")
                wait_for("table action", lambda: any(
                    e.get("event") == "table_action" and e.get("action") == index
                    and not e.get("error") for e in events(trace)[prior:]))

            table_action(6)
            s.type_text("Owner")
            s.key("s", ctrl=True)
            wait_for("new column edited", lambda: "Owner" in note.read_text())
            table_action(8)
            s.key("s", ctrl=True)
            wait_for("column moved", lambda: any(
                line.find("Owner") < line.find("Alpha") for line in note.read_text().splitlines()
                if "Owner" in line and "Alpha" in line))
            table_action(7)
            s.key("s", ctrl=True)
            wait_for("column deleted", lambda: "Owner" not in note.read_text())
            require("| --- | :---: |" in note.read_text(), "Column changes damaged alignment")
            s.screenshot("03-table-edited")

            s.key("End", ctrl=True)
            s.screenshot("04-live-image")
            before_remove = note.read_text()
            s.key("Tab")
            s.key("Tab")
            s.key("Return")
            s.key("s", ctrl=True)
            wait_for("image reference removed", lambda: "![Fixture]" not in note.read_text())
            require(picture.read_bytes() == png_fixture(), "Removing image deleted its attachment")
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for("image removal undone", lambda: note.read_text() == before_remove)
            before_switch = note.read_bytes()
            s.key("p", ctrl=True)
            s.key("p", ctrl=True)
            require(note.read_bytes() == before_switch, "Mode round trip changed note bytes")
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application did not close cleanly")
            s.record("Live writing, paragraph paste, table actions and image removal/undo passed")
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
