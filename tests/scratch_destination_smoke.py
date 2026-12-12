#!/usr/bin/env python3
"""Verify Scratch destination changes preserve existing and shared captures."""

import argparse
import json
import os
import tempfile
from pathlib import Path

from chrome_smoke import ChromeScenario
from gui_smoke import require, wait_for
from notebook_hierarchy_smoke import metadata


def run(args):
    with tempfile.TemporaryDirectory(prefix="ntscratch-") as runtime:
        os.chmod(runtime, 0o700)
        s = ChromeScenario(args, runtime)
        try:
            (s.library / "Notebooks/Target").mkdir(parents=True)
            s.start()
            binary = args.binary.resolve()
            app = s.launch([binary, "--library", s.library, "--scratch"], "app")
            scratch = s.focus("notaker-scratch")

            def destination(index):
                s.click("notaker-scratch", 100, 66)
                s.key("Home")
                for _ in range(index):
                    s.key("Down")
                s.key("Return")

            def capture(book, marker):
                s.type_text(marker + "\n")
                s.key("s", ctrl=True)
                return wait_for("saved " + marker, lambda: next(
                    iter(s.notebook_notes(book, marker)), None))

            original = capture("Journal", "Original capture")
            original_id = metadata(s.library, original)["id"]
            # Open shares the existing session with main.
            s.click("notaker-scratch", scratch["w"] - 88, 23)
            s.focus("notaker")
            s.copied_text(b"Original capture")
            s.focus("notaker-scratch")
            s.key("End", ctrl=True)
            s.type_text("Pending edit stays here.\n")
            destination(1)
            wait_for("old capture flushed", lambda: original.exists() and
                     "Pending edit stays here." in original.read_text())
            old_bytes = original.read_bytes()
            new = capture("Target", "Separate target capture")
            require(metadata(s.library, new)["id"] != original_id, "Reused note identity")
            require("Original capture" not in new.read_text(), "Copied previous content")
            require(original.read_bytes() == old_bytes, "Changed the original capture")
            s.focus("notaker")
            s.copied_text(b"Pending edit stays here.")
            s.key("n", ctrl=True)
            main_note = capture("Journal", "Main still uses Journal")
            require(main_note != original, "Main overwrote the shared capture")

            s.focus("notaker-scratch")
            destination(1)
            s.copied_text(b"Separate target capture")
            s.key("End", ctrl=True)
            # A newly typed draft must also be flushed to its original notebook.
            s.click("notaker-scratch", scratch["w"] - 165, 23)
            s.type_text("Unfinished target draft\n")
            destination(0)
            wait_for("draft preserved", lambda: s.notebook_notes("Target", "Unfinished target draft"))
            final = capture("Journal", "Fresh return to Journal")
            require(final != original and metadata(s.library, final)["id"] != original_id,
                    "Returning to a notebook reused the previous capture")
            require("Separate target capture" not in final.read_text(), "Moved target content")
            require(new.exists() and original.read_bytes() == old_bytes, "Lost a previous note")
            # Calling an open Scratch keeps the capture; closing it starts a new one.
            s.run([binary, "--library", s.library, "--scratch"])
            s.focus("notaker-scratch")
            s.copied_text(b"Fresh return to Journal")
            s.ipc("msg", "window-close", s.window("notaker-scratch")["id"])
            wait_for("scratch closed", lambda: s.window("notaker-scratch") is None)
            s.run([binary, "--library", s.library, "--scratch"])
            s.focus("notaker-scratch")
            s.require_empty_editor()
            s.screenshot("scratch-new-capture")
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Failed to flush captures")
            app = s.launch([binary, "--library", s.library, "--scratch"], "reopened")
            s.focus("notaker-scratch")
            s.require_empty_editor()
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Restart failed to close")
            s.record("Scratch creates distinct captures, preserves dirty shared notes and notebook selection, retains an open capture, and starts empty after close or restart")
            (s.root / "result.json").write_text(json.dumps({"passed": True}) + "\n")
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
