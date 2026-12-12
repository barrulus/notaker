#!/usr/bin/env python3
"""Create data with a previous executable, relocate it, then reopen/edit with the new build."""

import argparse
import hashlib
import json
import os
import shutil
import tempfile
from pathlib import Path

from gui_smoke import Scenario, png_fixture, require, wait_for


def hashes(root):
    return {
        str(path.relative_to(root)): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in root.rglob("*")
        if path.is_file()
        and path.relative_to(root).as_posix()
        not in (".notaker/ui.json", ".notaker/lock")
    }


def run(args):
    with tempfile.TemporaryDirectory(prefix="ntupgrade-") as runtime:
        os.chmod(runtime, 0o700)
        s = Scenario(args, runtime)
        try:
            s.start()
            old = s.launch(
                [args.baseline.resolve(), "--library", s.library, "--scratch"],
                "baseline",
            )
            s.focus("notaker-scratch")
            s.type_text("Portable scratch before upgrade.\n")
            s.key("s", ctrl=True)
            note = wait_for(
                "baseline scratch",
                lambda: next(
                    iter(s.notes_containing("Portable scratch before upgrade.")), None
                ),
            )
            s.clipboard("image/png", png_fixture(), "baseline-image")
            s.key("v", ctrl=True)
            wait_for(
                "baseline attachment", lambda: "![Pasted image]" in note.read_text()
            )
            s.key("s", ctrl=True)
            s.key("q", ctrl=True)
            require(old.wait(timeout=10) == 0, "Baseline did not close cleanly")
            old_preferences = json.loads((s.library / ".notaker/ui.json").read_text())
            original = hashes(s.library)
            require(
                any("/history/" in path for path in original),
                "Baseline created no revisions",
            )
            identity = json.loads((s.library / ".notaker/library.json").read_text())
            relocated = s.root / "relocated-library"
            s.library.rename(relocated)
            s.library = relocated
            app = s.launch(
                [args.binary.resolve(), "--library", relocated, "--scratch"], "upgraded"
            )
            s.focus("notaker-scratch")
            # Legacy scratch restoration preferences must not reopen the old note.
            s.screenshot("fresh-scratch-after-upgrade")
            require(
                hashes(relocated) == original,
                "Opening the relocated library changed existing user data",
            )
            require(
                json.loads((relocated / ".notaker/library.json").read_text())
                == identity,
                "Upgrade changed library identity/schema",
            )
            s.require_empty_editor()
            s.type_text("Added after relocation and upgrade.")
            s.key("s", ctrl=True)
            changed = wait_for(
                "upgraded scratch save",
                lambda: next(
                    iter(s.notes_containing("Added after relocation and upgrade.")),
                    None,
                ),
            )
            require(
                "Portable scratch before upgrade." not in changed.read_text()
                and bool(s.notes_containing("Portable scratch before upgrade.")),
                "Upgrade did not keep the previous capture separate",
            )
            s.key("q", ctrl=True)
            require(
                app.wait(timeout=10) == 0, "Upgraded application did not close cleanly"
            )
            after = hashes(relocated)
            for path, digest in original.items():
                if path.startswith(("attachments/", ".notaker/history/")):
                    require(
                        after.get(path) == digest,
                        "Upgrade changed immutable history/attachment: " + path,
                    )
            preferences = json.loads((relocated / ".notaker/ui.json").read_text())
            require(
                "scratch" not in preferences,
                "Legacy scratch restoration preference survived",
            )
            reopened = s.launch(
                [args.binary.resolve(), "--library", relocated, "--scratch"], "reopened"
            )
            s.focus("notaker-scratch")
            s.require_empty_editor()
            s.screenshot("upgraded-scratch")
            s.key("q", ctrl=True)
            require(reopened.wait(timeout=10) == 0, "Second reopen failed")
            result = {
                "baseline_absolute_scratch": Path(
                    old_preferences["scratch"]
                ).is_absolute(),
                "original_files_checked": len(original),
                "relocation_preserved": True,
                "immutable_history_preserved": True,
                "new_write_and_reopen": True,
                "scratch_starts_empty": True,
            }
            (s.root / "upgrade.json").write_text(json.dumps(result, indent=2) + "\n")
            print(json.dumps(result, indent=2), flush=True)
        finally:
            s.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build-release/notaker"))
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--umbriel", default=shutil.which("umbriel"))
    args = parser.parse_args()
    args.notes = 0
    require(args.baseline.is_file(), "Baseline executable required")
    run(args)
