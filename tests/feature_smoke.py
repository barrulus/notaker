#!/usr/bin/env python3
"""Real GUI checks for heading links, nested-fence tools and import cancellation."""

import argparse
import json
import os
import shutil
import tempfile
import time
from pathlib import Path

from gui_smoke import Scenario, require, wait_for
from performance_smoke import events


def run(args):
    with tempfile.TemporaryDirectory(prefix="ntfeatures-") as runtime:
        os.chmod(runtime, 0o700)
        s = Scenario(args, runtime)
        try:
            journal = s.library / "Journal" / "links.md"
            target = s.library / "Notebooks" / "Targets" / "target.md"
            journal.parent.mkdir(parents=True)
            target.parent.mkdir(parents=True)
            original = (
                "[Within this note](#destination)\n\n[Another note](../Notebooks/Targets/target.md#d%C3%A9stination)\n\n"
                + "A filler paragraph.\n\n" * 30
                + "## Destination\n\nReached the same-note heading.\n"
            )
            journal.write_text(original)
            target.write_text(
                "# Other note\n\n"
                + "Another filler paragraph.\n\n" * 30
                + "## Déstination\n\nReached the cross-note heading.\n"
            )
            s.start()
            trace = s.root / "events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            app = s.launch([args.binary.resolve(), "--library", s.library], "app")
            window = s.focus("notaker")
            wait_for(
                "loaded source",
                lambda: any(
                    e.get("event") == "document_loaded"
                    and e.get("bytes") == len(original.encode())
                    for e in events(trace)
                ),
            )
            s.key("p", ctrl=True)
            wait_for(
                "Markdown preview",
                lambda: any(e.get("event") == "preview_ready" for e in events(trace)),
            )

            def click(x, y):
                s.ipc("settle")
                s.run(
                    [
                        args.pointer_client,
                        "1280",
                        "720",
                        "move",
                        round(window["x"] + x),
                        round(window["y"] + y),
                        "click",
                        "272",
                    ]
                )

            click(320, 278)
            wait_for(
                "same-note anchor",
                lambda: any(
                    e.get("event") == "anchor_navigation"
                    and e.get("found")
                    and e.get("scroll", 0) > 100
                    for e in events(trace)
                ),
            )
            s.screenshot("01-same-note-anchor")
            s.key("Home", ctrl=True)
            time.sleep(0.1)
            prior = sum(e.get("event") == "anchor_navigation" for e in events(trace))
            click(320, 318)
            wait_for(
                "cross-note Unicode fragment",
                lambda: (
                    sum(
                        e.get("event") == "anchor_navigation" and e.get("found")
                        for e in events(trace)
                    )
                    > prior
                ),
            )
            s.screenshot("02-cross-note-anchor")
            require(journal.read_text() == original, "Anchor navigation rewrote source")
            s.record(
                "Same-note and cross-note percent-encoded Unicode anchors navigate without source changes"
            )

            s.key("p", ctrl=True)
            s.key("n", ctrl=True)
            source = "Intro outside block.\n\n> - ```cpp\n>   int main(){return 0;}\n>   ```\n\nOutro outside block.\n"
            s.clipboard("text/plain;charset=utf-8", source.encode(), "nested-clipboard")
            s.key("v", ctrl=True)
            s.key("s", ctrl=True)
            note = wait_for(
                "nested Markdown saved",
                lambda: next(
                    (
                        p
                        for p in target.parent.glob("*.md")
                        if p != target and "Intro outside block." in p.read_text()
                    ),
                    None,
                ),
            )
            s.key("Home", ctrl=True)
            for _ in range(3):
                s.key("Down")
            s.key("F6")
            time.sleep(0.5)
            s.screenshot("03-nested-formatter-preview")
            s.key("Return", ctrl=True)
            wait_for(
                "nested formatting applied",
                lambda: ">   int main() { return 0; }" in note.read_text(),
            )
            text = note.read_text()
            require(
                "Intro outside block.\n\n> - ```cpp\n" in text
                and ">   ```\n\nOutro outside block.\n" in text,
                "Formatting changed Markdown container/source",
            )
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for("single-step nested undo", lambda: source in note.read_text())
            s.record(
                "Nested list/quote fence formats visibly, preserves surrounding source, and undoes as one edit"
            )

            # Sparse source has negligible allocated size. Cancel before it can be copied.
            large = s.root / "large-import.bin"
            with large.open("wb") as out:
                out.write(b"Cancel fixture remains untouched.\n")
                out.truncate(4 * 1024**3)
            source_stat = large.stat()
            before = note.read_bytes()
            s.clipboard(
                "text/uri-list", (large.as_uri() + "\r\n").encode(), "file-clipboard"
            )
            prior = len(events(trace))
            s.run(["wtype", "-M", "ctrl", "-k", "v", "-m", "ctrl"])
            wait_for(
                "attachment import started",
                lambda: any(
                    e.get("event") == "attachment_started"
                    for e in events(trace)[prior:]
                ),
            )
            s.run(["wtype", "-k", "Escape"])
            wait_for(
                "attachment import cancelled",
                lambda: any(
                    e.get("event") == "attachment_cancelled"
                    for e in events(trace)[prior:]
                ),
            )
            require(note.read_bytes() == before, "Cancelled import changed note")
            require(
                not any(p.is_file() for p in (s.library / "attachments").rglob("*")),
                "Cancelled copy left attachment bytes behind",
            )
            require(
                large.stat().st_size == source_stat.st_size
                and large.stat().st_blocks == source_stat.st_blocks,
                "Cancelled import changed original",
            )
            s.screenshot("04-import-cancelled")
            s.record(
                "Escape cancels a live file import, removes partial copies, and preserves note and original"
            )
            large.unlink()

            s.key("n", ctrl=True, alt=True)
            s.type_text("literal_fence.py")
            s.key("Return")
            python_file = target.parent / "literal_fence.py"
            wait_for("standalone Python created", python_file.is_file)
            literal = "```cpp\nint main(){return 0;}\n```"
            python_source = 'before=1\nsnippet="""\n' + literal + '\n"""\nafter=2\n'
            s.clipboard(
                "text/plain;charset=utf-8", python_source.encode(), "python-clipboard"
            )
            s.key("v", ctrl=True)
            s.key("s", ctrl=True)
            wait_for(
                "standalone Python saved",
                lambda: python_file.read_text() == python_source,
            )
            s.key("Home", ctrl=True)
            s.key("Down")
            s.key("Down")
            s.key("Down")
            s.key("F6")
            time.sleep(0.5)
            s.key("Return", ctrl=True)
            wait_for(
                "whole Python file formatted",
                lambda: (
                    "before = 1\n" in python_file.read_text()
                    and "after = 2\n" in python_file.read_text()
                ),
            )
            require(
                literal in python_file.read_text(),
                "Python formatter changed literal Markdown/code content",
            )
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for(
                "standalone formatting undo",
                lambda: python_file.read_text() == python_source,
            )
            s.screenshot("05-standalone-literal-fence")
            s.record(
                "Standalone Python formats as one file while preserving a literal Markdown fence"
            )

            s.key("n", ctrl=True, alt=True)
            s.type_text("literal_fence.txt")
            s.key("Return")
            plain_file = target.parent / "literal_fence.txt"
            wait_for("plain text file created", plain_file.is_file)
            plain_source = "```cpp\nint main(){return 0;}\n```\n"
            s.clipboard(
                "text/plain;charset=utf-8", plain_source.encode(), "plain-clipboard"
            )
            s.key("v", ctrl=True)
            s.key("s", ctrl=True)
            wait_for("plain text saved", lambda: plain_file.read_text() == plain_source)
            s.key("Home", ctrl=True)
            s.key("Down")
            s.key("F6")
            time.sleep(0.5)
            s.key("Return", ctrl=True)
            s.key("s", ctrl=True)
            time.sleep(0.2)
            require(
                plain_file.read_text() == "```cpp\n\nint main(){return 0;}\n```\n",
                "Plain text was formatted instead of handling Return as an ordinary edit",
            )
            s.record(
                "Plain text retains literal code fences without invoking a snippet formatter"
            )

            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application failed on close")
            (s.root / "result.json").write_text(
                json.dumps(
                    {
                        "anchors": True,
                        "nested_format_undo": True,
                        "standalone_literal_fence": True,
                        "plain_text_literal_fence": True,
                        "import_cancel": True,
                    },
                    indent=2,
                )
                + "\n"
            )
        finally:
            s.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build-release/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--pointer-client", type=Path, required=True)
    parser.add_argument("--umbriel", default=shutil.which("umbriel"))
    run(parser.parse_args())
