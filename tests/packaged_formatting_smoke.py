#!/usr/bin/env python3
"""Validate the native package with missing and externally supplied formatters.

Run in the explicit formatter-validation shell. Desktop/helper processes retain
that PATH. The first application receives an empty PATH, proving Markdown,
editing and revisions need no external formatter; the second inherits the system
PATH and exercises every adapter and the complete formatting GUI workflow.
"""

import argparse
import json
import os
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

import formatting_smoke
from gui_smoke import Scenario, require, wait_for
from performance_smoke import events

FORMATTERS = (
    "biome",
    "rustfmt",
    "zig",
    "nixfmt",
    "shfmt",
    "stylua",
    "ruff",
    "clang-format",
)


def process_path(process):
    require(process.poll() is None, "Application exited during PATH audit")
    entries = Path(f"/proc/{process.pid}/environ").read_bytes().split(b"\0")
    return next(
        (entry[5:].decode() for entry in entries if entry.startswith(b"PATH=")), ""
    )


def missing_tools(args):
    args = argparse.Namespace(**vars(args), notes=0)
    args.artifacts = args.artifacts / "without-formatters"
    with tempfile.TemporaryDirectory(prefix="ntsystem-") as runtime:
        os.chmod(runtime, 0o700)
        s = Scenario(args, runtime)
        try:
            journal = s.library / "Journal" / "native.md"
            journal.parent.mkdir(parents=True)
            original = (
                "# Built-in Markdown\n\nNative **bold** and *italic* text.\n\n"
                "```python\nvalue=1\n```\n\n```cpp\nint main(){return 0;}\n```\n"
            )
            journal.write_text(original)
            s.start()
            trace = s.root / "events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            empty = s.root / "empty-caller-path"
            empty.mkdir()
            app = s.launch(
                [args.binary.resolve(), "--library", s.library],
                "app",
                env=dict(s.env, PATH=str(empty)),
            )
            s.focus("notaker")
            effective = process_path(app)
            require(effective == str(empty), "Package unexpectedly changed caller PATH")
            require(
                all(shutil.which(tool, path=effective) is None for tool in FORMATTERS),
                "A formatter is present in the isolated application PATH",
            )
            s.copied_text(b"Built-in Markdown")
            s.key("Home", ctrl=True)
            s.key("p", ctrl=True)
            wait_for(
                "built-in Markdown preview",
                lambda: any(e.get("event") == "preview_ready" for e in events(trace)),
            )
            s.screenshot("01-built-in-markdown")
            s.key("p", ctrl=True)
            prior = len(events(trace))
            s.key("F6")
            preview = wait_for(
                "missing formatter response",
                lambda: next(
                    (
                        e
                        for e in events(trace)[prior:]
                        if e.get("event") == "format_preview"
                    ),
                    None,
                ),
            )
            require(
                preview.get("changed_blocks") == 0
                and preview.get("skipped_blocks") == 2,
                "Missing formatters did not reject both source blocks",
            )
            require(
                formatting_smoke.body(journal) == original,
                "Missing formatter changed source",
            )
            s.screenshot("02-missing-formatters")
            s.key("Escape")
            require(
                formatting_smoke.body(journal) == original,
                "Dismissing missing formatter panel changed source",
            )
            s.key("End", ctrl=True)
            addition = "\nNative edit without external tools.\n"
            s.type_text(addition)
            s.key("s", ctrl=True)
            wait_for(
                "native Markdown edit saved",
                lambda: formatting_smoke.body(journal) == original + addition,
            )
            history = s.library / ".notaker" / "history"
            wait_for(
                "native revision snapshots",
                lambda: any(
                    original in path.read_text() for path in history.rglob("*.md")
                ),
            )
            s.key("h", ctrl=True)
            time.sleep(0.3)
            s.screenshot("03-native-history")
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application failed clean close")
            (s.root / "result.json").write_text(
                json.dumps(
                    {
                        "caller_path": str(empty),
                        "effective_path": effective,
                        "no_external_formatters": True,
                        "built_in_markdown_preview": True,
                        "missing_formatters_preserved_source": True,
                        "native_edit_saved": True,
                        "native_revisions_saved": True,
                        "formatter_preview": preview,
                    },
                    indent=2,
                )
                + "\n"
            )
            s.record(
                "Built-in Markdown, editing and revisions work with an empty PATH; missing formatters preserve source"
            )
        except Exception:
            try:
                s.screenshot("99-failure")
            except (OSError, RuntimeError, subprocess.SubprocessError):
                pass
            raise
        finally:
            s.cleanup()


def supplied_tools(args):
    args = argparse.Namespace(**vars(args))
    args.artifacts = args.artifacts / "system-formatters"
    binary = args.binary.resolve()
    formatter_test = args.formatter_test.resolve()
    require(formatter_test.is_file(), "Formatter test executable is missing")
    original_launch = Scenario.launch
    observations = []

    def audited_launch(self, argv, name, env=None, stdin=None):
        process = original_launch(self, argv, name, env=env, stdin=stdin)
        if Path(argv[0]).resolve() != binary:
            return process
        caller_env = env or self.env
        effective = process_path(process)
        require(
            effective == caller_env.get("PATH", ""),
            "Package changed externally supplied formatter PATH",
        )
        resolved = {tool: shutil.which(tool, path=effective) for tool in FORMATTERS}
        require(
            all(resolved.values()), "Run in the explicit formatter-validation shell"
        )
        if not observations:
            completed = subprocess.run(
                [str(formatter_test)],
                env=dict(caller_env, PATH=effective, NOTAKER_TEST_REAL_FORMATTERS="1"),
                cwd=self.root,
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=120,
                check=False,
            )
            (self.root / "system-formatters.log").write_text(completed.stdout)
            require(
                completed.returncode == 0,
                "Real formatter audit failed; see system-formatters.log",
            )
            require(
                completed.stdout.count("PASS real formatter:") == 12,
                "Real formatter audit did not exercise all 12 language labels",
            )
        observations.append(
            {
                "launch": name,
                "binary": str(binary),
                "caller_path": caller_env.get("PATH", ""),
                "effective_path": effective,
                "formatters": resolved,
                "real_formatter_languages_passed": 12,
            }
        )
        (self.root / "system-environment.json").write_text(
            json.dumps(observations, indent=2) + "\n"
        )
        return process

    Scenario.launch = audited_launch
    try:
        formatting_smoke.run(args)
        require(
            len(observations) >= 2, "Initial and reopened launches were not audited"
        )
    finally:
        Scenario.launch = original_launch


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--pointer-client", type=Path, required=True)
    parser.add_argument("--formatter-test", type=Path, required=True)
    parser.add_argument("--umbriel", default=shutil.which("umbriel"))
    args = parser.parse_args()
    missing_tools(args)
    supplied_tools(args)
    print("System-only package validation passed:", args.artifacts)


if __name__ == "__main__":
    main()
