#!/usr/bin/env python3
"""Exercise sections, page hierarchy and portable ordering on a private desktop."""

import argparse
import json
import os
import tempfile
from pathlib import Path

from chrome_smoke import ChromeScenario
from gui_smoke import require, wait_for
from performance_smoke import events


def metadata(library, note):
    relative = note.relative_to(library).as_posix()
    for path in (library / ".notaker/metadata").glob("*.json"):
        value = json.loads(path.read_text())
        if value.get("path") == relative:
            return value
    return {}


def run(args):
    with tempfile.TemporaryDirectory(prefix="nthierarchy-") as runtime:
        os.chmod(runtime, 0o700)
        s = ChromeScenario(args, runtime)
        try:
            notebook = s.library / "Notebooks/Projects"
            notebook.mkdir(parents=True)
            (notebook / "existing.md").write_text("Existing unfiled page.\n")
            trace = s.root / "events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            s.start()
            binary = args.binary.resolve()
            app = s.launch([binary, "--library", s.library], "app")
            s.focus("notaker")
            wait_for("library discovery", lambda: any(e.get("event") == "library_ready" for e in events(trace)))
            s.key("Tab", ctrl=True)

            s.click("notaker", 224, 143)
            s.type_text("Planning")
            s.key("Return")
            section = notebook / "Planning"
            wait_for("section created", lambda: (section / ".notaker-section.json").exists())

            def save_page(marker):
                s.type_text(marker + "\n")
                s.key("s", ctrl=True)
                return wait_for(
                    "saved " + marker,
                    lambda: next((p for p in section.glob("*.md") if marker in p.read_text()), None),
                )

            def page_action(index):
                s.key("F10", shift=True)
                s.key("Home")
                for _ in range(index):
                    s.key("Down")
                s.key("Return")

            s.key("n", ctrl=True)
            parent = save_page("Release planning")
            parent_id = metadata(s.library, parent)["id"]
            s.pointer("notaker", 140, 236, "click", "273")
            s.key("Home")
            s.key("Down")
            s.key("Return")
            child = save_page("Implementation details")
            wait_for("child relation saved", lambda: metadata(s.library, child).get("parent_id") == parent_id)
            s.screenshot("01-section-with-subpage")
            require(parent.parent == child.parent == section, "Nesting must keep ordinary sibling files")

            # Right-click targets the row under the pointer, not the selected child.
            s.pointer("notaker", 140, 236, "click", "273")
            wait_for("context targets parent", lambda: any(
                e.get("event") == "page_menu_opened" and e.get("id") == parent_id
                for e in events(trace)))
            s.screenshot("01b-page-context-menu")
            s.key("Home")
            for _ in range(8):
                s.key("Down")
            s.key("Return")
            s.key("a", ctrl=True)
            s.type_text("Release roadmap")
            s.key("Return")
            wait_for("context rename", lambda: 'title: "Release roadmap"' in parent.read_text())
            require('title: "Implementation details"' in child.read_text(),
                    "Context action renamed the previously selected child")
            # The child's visible overflow button opens the same menu.
            s.click("notaker", 225, 288)
            s.key("Escape")

            # Promote, drag to reorder, then drop in the parent's centre to nest.
            page_action(3)
            wait_for("child promoted", lambda: not metadata(s.library, child).get("parent_id"))
            s.drag("notaker", (140, 300), (140, 212))
            wait_for("drag reordered siblings", lambda: metadata(s.library, child).get("order", 0) < metadata(s.library, parent).get("order", 0))
            s.drag("notaker", (140, 236), (140, 300))
            wait_for("child nested again", lambda: metadata(s.library, child).get("parent_id") == parent_id)
            before_cycle = len(events(trace))
            s.drag("notaker", (140, 236), (140, 300))
            wait_for("cycle rejected", lambda: any(e.get("event") == "hierarchy_changed" and e.get("error") for e in events(trace)[before_cycle:]))
            require(not metadata(s.library, parent).get("parent_id"), "Drag created a hierarchy cycle")

            # Collapsing the parent must not remove children from global search.
            s.click("notaker", 24, 224)
            s.screenshot("02-collapsed-parent")
            s.key("f", ctrl=True)
            s.type_text("Implementation details")
            s.key("Return")
            wait_for("search finds hidden child", lambda: any(e.get("event") == "search_complete" and e.get("matches") == 1 for e in events(trace)))
            s.screenshot("03-search-finds-subpage")
            s.pointer("notaker", 140, 200, "click", "273")
            child_id = metadata(s.library, child)["id"]
            wait_for("search result context", lambda: any(
                e.get("event") == "page_menu_opened" and e.get("id") == child_id
                for e in events(trace)))
            s.key("Escape")
            s.key("Escape")

            # Moving a parent files all descendants into the destination section.
            s.click("notaker", 140, 236)
            page_action(6)
            s.key("a", ctrl=True)
            s.type_text("Filed")
            s.key("Return")
            moved_parent = notebook / "Filed" / parent.name
            moved_child = notebook / "Filed" / child.name
            wait_for("subtree moved", lambda: moved_parent.exists() and moved_child.exists()
                     and not parent.exists() and not child.exists()
                     and metadata(s.library, moved_child).get("parent_id") == parent_id)
            require(not parent.exists() and not child.exists(), "Move left duplicate source files")
            parent, child = moved_parent, moved_child
            require(metadata(s.library, child).get("parent_id") == parent_id, "Move lost hierarchy")
            s.screenshot("04-subtree-moved")

            main = s.focus("notaker")
            if not main.get("floating", False):
                s.ipc("msg", "window-toggle-floating", main["id"])
                wait_for("floating window", lambda: s.window("notaker").get("floating"))
            main = s.window("notaker")
            s.drag("notaker", (main["w"] - 2, main["h"] / 2), (400, main["h"] / 2))
            wait_for("minimum width", lambda: s.window("notaker")["w"] == 760)
            s.screenshot("05-minimum-width-hierarchy")
            main = s.window("notaker")
            s.drag("notaker", (main["w"] / 2, main["h"] - 2), (main["w"] / 2, 300))
            wait_for("minimum height", lambda: s.window("notaker")["h"] == 460)
            s.pointer("notaker", 140, 236, "click", "273")
            s.screenshot("06-minimum-size-context-menu")
            s.key("Escape")

            # Reordering notebook tabs is content metadata, not ignored window state.
            s.drag("notaker", (270, 92), (70, 92))
            order_path = s.library / ".notaker/notebooks.json"
            wait_for("portable notebook order", order_path.exists)
            order_bytes = order_path.read_bytes()
            parent_bytes, child_bytes = parent.read_bytes(), child.read_bytes()
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application did not close cleanly")
            before = len(events(trace))
            app = s.launch([binary, "--library", s.library], "app-reopened")
            s.focus("notaker")
            wait_for("reopened discovery", lambda: any(e.get("event") == "library_ready" for e in events(trace)[before:]))
            require(order_path.read_bytes() == order_bytes, "Opening changed portable notebook order")
            require(metadata(s.library, child).get("parent_id") == parent_id, "Restart lost subpage relation")
            require(parent.read_bytes() == parent_bytes and child.read_bytes() == child_bytes,
                    "Hierarchy operations or reopening rewrote note bodies")
            s.record("Sections, nesting, drag ordering, cycle rejection, subtree moves, search, minimum width and portable ordering survive restart")
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Reopened application did not close cleanly")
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
