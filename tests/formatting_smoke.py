#!/usr/bin/env python3
"""Whole-page and opt-in automatic formatting on a private Wayland desktop."""

import argparse
import json
import os
import shutil
import subprocess
import tempfile
import time
import traceback
from pathlib import Path

from gui_smoke import Scenario, require, wait_for
from performance_smoke import events


def body(path):
    text = path.read_text()
    if text.startswith("---\n"):
        end = text.find("\n---\n", 4)
        if end >= 0:
            return text[end + 5 :]
    return text


def run(args):
    with tempfile.TemporaryDirectory(prefix="ntformat-") as runtime:
        os.chmod(runtime, 0o700)
        args.notes = 0
        s = Scenario(args, runtime)
        try:
            journal = s.library / "Journal" / "formatting.md"
            journal.parent.mkdir(parents=True)
            original = (
                "Prose before café — leave this byte-for-byte.\n\n"
                "```python\nvalue=1\n```\n\n"
                "Middle prose with `inline code`.\n\n"
                "```cpp\nint main(){return 0;}\n```\n\n"
                "```py\ndef twice(x):return x*2\n```\n\n"
                "Selection target\n"
            )
            python_one = s.run(
                ["ruff", "format", "--stdin-filename", "fixture.py", "-"],
                input=b"value=1\n",
            ).stdout.decode()
            python_two = s.run(
                ["ruff", "format", "--stdin-filename", "fixture.py", "-"],
                input=b"def twice(x):return x*2\n",
            ).stdout.decode()
            cpp = s.run(
                ["clang-format"], input=b"int main(){return 0;}\n"
            ).stdout.decode()
            formatted = (
                original.replace("value=1\n", python_one)
                .replace("int main(){return 0;}\n", cpp)
                .replace("def twice(x):return x*2\n", python_two)
            )
            journal.write_text(original)
            s.start()
            adapter_config = {"adapters": {"python": shutil.which("ruff"), "cpp": shutil.which("clang-format")}}
            (s.library / ".notaker").mkdir(exist_ok=True)
            (s.library / ".notaker/tools.json").write_text(json.dumps(adapter_config))
            trace = s.root / "formatting-events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            binary = args.binary.resolve()
            app = s.launch([binary, "--library", s.library], "app")
            s.focus("notaker")
            s.copied_text(b"Prose before")
            s.key("Home", ctrl=True)

            def event_after(index, name):
                return next(
                    (e for e in events(trace)[index:] if e.get("event") == name), None
                )

            def replace(text, name):
                s.clipboard("text/plain;charset=utf-8", text.encode(), name)
                wait_for(
                    "fixture clipboard ready",
                    lambda: s.run(["wl-paste", "--no-newline"]).stdout == text.encode(),
                )
                s.key("a", ctrl=True)
                s.key("v", ctrl=True)

            prior = len(events(trace))
            s.key("F6")
            wait_for(
                "whole-page formatting preview",
                lambda: event_after(prior, "format_preview"),
            )
            require(
                body(journal) == original, "Formatting preview changed persisted source"
            )
            s.screenshot("01-whole-page-preview")
            s.key("Return", ctrl=True)
            wait_for(
                "all labelled fences formatted", lambda: body(journal) == formatted
            )
            s.screenshot("02-whole-page-applied")
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for(
                "single undo restores whole page", lambda: body(journal) == original
            )
            s.record(
                "F6 from prose formats every Python/C++ fence, preserves prose and undoes as one edit"
            )

            window = s.window("notaker")
            s.run(
                [
                    args.pointer_client,
                    "1280",
                    "720",
                    "move",
                    round(window["x"] + window["w"] - 75),
                    round(window["y"] + 27),
                    "click",
                    "272",
                ]
            )
            # Settings is a dialog: focus Style, then its formatting toggle.
            s.key("Tab")
            s.key("Tab")
            s.key("Return")
            for _ in range(10):
                s.key("Tab")
            s.key("Return")
            s.key("s", ctrl=True)
            settings = s.library / ".notaker" / "ui.json"
            wait_for(
                "automatic formatting preference saved",
                lambda: (
                    json.loads(settings.read_text()).get("format_as_you_type") is True
                ),
            )

            s.screenshot("03-format-as-you-type-setting")
            s.key("Escape")

            # Move the selection after inserting the fixture but before debounce.
            # Formatting earlier fences must preserve the selected prose range.
            malformed = "```python\ndef broken(:\n```\n\n"
            automatic_source = original.replace(
                "Selection target\n", malformed + "Selection target\n"
            )
            automatic_expected = formatted.replace(
                "Selection target\n", malformed + "Selection target\n"
            )
            replace(automatic_source, "automatic-clipboard")
            s.run(
                [
                    "wtype",
                    "-M",
                    "ctrl",
                    "-k",
                    "End",
                    "-m",
                    "ctrl",
                    "-k",
                    "Up",
                    "-k",
                    "Home",
                    "-M",
                    "shift",
                    "-k",
                    "End",
                    "-m",
                    "shift",
                ]
            )
            wait_for(
                "automatic whole-page formatting with malformed block retained",
                lambda: body(journal) == automatic_expected,
                timeout=20,
            )
            s.clipboard("text/plain", b"selection readiness", "selection-probe")
            s.key("c", ctrl=True)
            wait_for(
                "selection preserved across formatting edits",
                lambda: (
                    s.run(["wl-paste", "--no-newline"]).stdout == b"Selection target"
                ),
            )
            s.screenshot("04-automatic-partial-success")
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for(
                "automatic formatting undo", lambda: body(journal) == automatic_source
            )
            time.sleep(1.8)
            require(
                body(journal) == automatic_source,
                "Undo retriggered automatic formatting",
            )
            s.record(
                "Typing mode preserves selection and malformed code, formats other fences, and leaves undo intact"
            )

            # A delayed external adapter supplies an observable stale request.
            # The real process runner owns cancellation, stdout and error handling.
            fake = s.root / "delayed_formatter.py"
            calls = s.root / "formatter-calls.jsonl"
            fake.write_text(
                "import json, pathlib, re, sys, time\n"
                "source = sys.stdin.read()\n"
                "with pathlib.Path(sys.argv[1]).open('a') as out:\n"
                "    out.write(json.dumps({'source': source, 'started': time.monotonic()}) + '\\n')\n"
                "time.sleep(1.8)\n"
                "sys.stdout.write(re.sub(r'\\s*=\\s*', ' = ', source))\n"
            )
            (s.library / ".notaker" / "tools.json").write_text(
                json.dumps(
                    {
                        "timeout_ms": 5000,
                        "formatters": {
                            "cpp": [shutil.which("python3"), str(fake), str(calls)]
                        },
                    }
                )
            )
            stale = "Stale fixture\n\n```cpp\nint stale_value=1; // OLD_SNAPSHOT\n```\n"
            newest = (
                "Latest fixture\n\n```cpp\nint newest_value=2; // NEW_SNAPSHOT\n```\n"
            )
            replace(stale, "stale-clipboard")
            wait_for(
                "delayed old formatter started",
                lambda: any(
                    "OLD_SNAPSHOT" in c.get("source", "") for c in events(calls)
                ),
            )
            replace(newest, "newest-clipboard")
            s.key("s", ctrl=True)
            wait_for(
                "newer typing saved before format result",
                lambda: "NEW_SNAPSHOT" in body(journal),
            )
            wait_for(
                "newest delayed formatter started",
                lambda: any(
                    "NEW_SNAPSHOT" in c.get("source", "") for c in events(calls)
                ),
            )
            s.run(
                [
                    "wtype",
                    "-M",
                    "ctrl",
                    "-k",
                    "Home",
                    "-m",
                    "ctrl",
                    "-M",
                    "shift",
                    "-k",
                    "End",
                    "-m",
                    "shift",
                ]
            )
            deadline = time.monotonic() + 15
            newest_expected = newest.replace("newest_value=2", "newest_value = 2")
            while time.monotonic() < deadline and body(journal) != newest_expected:
                require(
                    "OLD_SNAPSHOT" not in body(journal),
                    "Stale formatter overwrote newer typing",
                )
                time.sleep(0.05)
            require(
                body(journal) == newest_expected,
                "Latest delayed formatter result was not applied",
            )
            s.clipboard("text/plain", b"selection readiness", "delayed-selection-probe")
            s.key("c", ctrl=True)
            wait_for(
                "selection changed during formatting is retained",
                lambda: s.run(["wl-paste", "--no-newline"]).stdout == b"Latest fixture",
            )
            s.screenshot("05-stale-result-protection")
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for(
                "delayed automatic formatting undo", lambda: body(journal) == newest
            )
            count_before = len(events(calls))
            time.sleep(2.2)
            require(
                body(journal) == newest and len(events(calls)) == count_before,
                "Undo launched another automatic formatter",
            )
            s.record(
                "A delayed old formatter cannot replace newer typing; undo does not spawn a format loop"
            )

            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application failed clean restart")
            app = s.launch([binary, "--library", s.library], "reopened-app")
            s.focus("notaker")
            s.copied_text(b"NEW_SNAPSHOT")
            replace(
                stale.replace("stale_value=1", "reopened_value=3"), "reopened-clipboard"
            )
            wait_for(
                "typing preference effective after restart",
                lambda: "reopened_value = 3" in body(journal),
                timeout=15,
            )
            require(
                json.loads(settings.read_text()).get("format_as_you_type") is True,
                "Automatic formatting preference was lost on restart",
            )

            # Reset the adapter to real clang-format for shared scratch editing.
            (s.library / ".notaker" / "tools.json").write_text(json.dumps(adapter_config))
            s.run([binary, "--library", s.library, "--scratch"])
            s.focus("notaker-scratch")
            scratch = "Shared scratch formatting\n\n```cpp\nint shared=3;\n```\n"
            replace(scratch, "scratch-clipboard")
            scratch_file = wait_for(
                "scratch automatic formatting saved",
                lambda: next(
                    (
                        p
                        for p in s.library.glob("Journal/**/*.md")
                        if "Shared scratch formatting" in p.read_text()
                        and "int shared = 3;" in p.read_text()
                    ),
                    None,
                ),
            )
            window = s.focus("notaker")
            s.run(
                [
                    args.pointer_client,
                    "1280",
                    "720",
                    "move",
                    round(window["x"] + 135),
                    round(window["y"] + 232),
                    "click",
                    "272",
                ]
            )
            s.copied_text(b"Shared scratch formatting")
            replace(scratch.replace("shared=3", "shared=4"), "shared-main-clipboard")
            wait_for(
                "main shared-note formatting saved",
                lambda: "int shared = 4;" in body(scratch_file),
            )
            s.focus("notaker-scratch")
            s.copied_text(b"int shared = 4;")
            s.screenshot("06-shared-scratch-autoformat")
            s.record(
                "Automatic preference survives restart and formatted edits propagate across shared scratch/main sessions"
            )
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application failed clean close")
            (s.root / "result.json").write_text(
                json.dumps(
                    {
                        "whole_page_mixed_languages": True,
                        "prose_preserved": True,
                        "manual_single_undo": True,
                        "automatic_opt_in_persisted": True,
                        "malformed_block_preserved": True,
                        "selection_preserved": True,
                        "stale_results_rejected": True,
                        "undo_without_format_loop": True,
                        "shared_scratch_session": True,
                    },
                    indent=2,
                )
                + "\n"
            )
        except Exception:
            (s.root / "failure.txt").write_text(traceback.format_exc())
            try:
                s.screenshot("99-failure")
            except (OSError, RuntimeError, subprocess.SubprocessError) as error:
                print("Failure screenshot:", error)
            raise
        finally:
            s.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build-release/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--pointer-client", type=Path, required=True)
    parser.add_argument("--umbriel", default=shutil.which("umbriel"))
    run(parser.parse_args())
