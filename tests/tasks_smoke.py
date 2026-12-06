#!/usr/bin/env python3
"""Exercise embedded tasks on a private Wayland desktop, with Markdown assertions."""

import argparse
import datetime
import json
import os
import re
import shutil
import subprocess
import tempfile
import traceback
from pathlib import Path

from chrome_smoke import ChromeScenario
from formatting_smoke import body
from gui_smoke import require, wait_for
from performance_smoke import events


def task_fields(source):
    """Read only this fixture's documented scalar subset, without a YAML dependency."""
    result = {}
    for block in re.findall(
        r"^```task\n(.*?)^```\s*$", source, re.MULTILINE | re.DOTALL
    ):
        fields = {}
        for line in block.splitlines():
            if ":" not in line or line.startswith("#"):
                continue
            key, value = line.split(":", 1)
            value = value.strip()
            try:
                value = json.loads(value)
            except json.JSONDecodeError:
                pass
            fields[key] = value
        result[fields["id"]] = fields
    return result


def fixture_task(identity, title, target, order, dependencies="[]"):
    return (
        "```task\n"
        f"id: {identity}\ntitle: {json.dumps(title)}\ndone: false\n"
        f"target: {target}\ndepends_on: {dependencies}\norder: {order}\n"
        "custom: preserve this extension\n```\n"
    )


class TaskScenario(ChromeScenario):
    def exercise_tasks(self):
        today = datetime.date.today()
        future = today + datetime.timedelta(days=21)
        journal = self.library / "Journal" / "tasks.md"
        journal.parent.mkdir(parents=True)
        prefix = "# Task smoke source\n\nUnchanged prose café and **Markdown**.\n\n"
        original = (
            prefix
            + fixture_task("future", "High priority in three weeks", future, 1000)
            + "\nKeep the space between blocks.\n\n"
            + fixture_task("today", "Lower priority today", today, 2000)
            + "\n"
            + fixture_task("dependent", "Depends on future", today, 3000, "[future]")
            + "\nTail prose.\n"
        )
        journal.write_text(original)
        self.start()
        trace = self.root / "tasks-events.jsonl"
        self.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
        app = self.launch(
            [self.args.binary.resolve(), "--library", self.library], "app"
        )
        self.focus("notaker")
        self.copied_text(b"Task smoke source")

        def event_after(index, name):
            return next(
                (e for e in events(trace)[index:] if e.get("event") == name), None
            )

        def open_view(calendar=False):
            prior = len(events(trace))
            self.key("d" if calendar else "t", ctrl=True, shift=True)
            return wait_for(
                "task view opened", lambda: event_after(prior, "task_view_opened")
            )

        opened = open_view()
        require(
            opened.get("ordered_ids") == ["future", "today", "dependent"],
            "Future high-priority task did not precede lower-priority tasks due today",
        )
        # Public task pane geometry. Keep these two origins aligned with render().
        pane_x, pane_y = 16, 124
        first_row = pane_y + 98
        self.click("notaker", pane_x + 22, pane_y + 52)  # All filter.
        self.screenshot("01-priority-future-before-today")
        require(body(journal) == original, "Opening tasks changed note source")
        self.click("notaker", pane_x + 42, first_row + 18)
        wait_for(
            "future task checkbox saved",
            lambda: task_fields(body(journal))["future"]["done"] is True,
        )
        fields = task_fields(body(journal))
        require(
            [fields[key]["order"] for key in ("future", "today", "dependent")]
            == [1000, 2000, 3000],
            "Checkbox completion changed priority",
        )
        require(
            fields["future"]["target"] == future.isoformat(),
            "Checkbox completion changed the target date",
        )
        self.screenshot("02-checkbox-unblocks-dependent")

        self.drag(
            "notaker",
            (pane_x + 17, first_row + 2 * 38 + 18),
            (pane_x + 17, first_row + 8),
        )

        def reordered():
            fields = task_fields(body(journal))
            return fields["dependent"]["order"] < fields["future"]["order"]

        wait_for("manual priority drag persisted", reordered)
        require(
            body(journal).startswith(prefix)
            and body(journal).count("custom: preserve this extension") == 3,
            "Task edits lost prose or unknown fields",
        )
        self.screenshot("03-manual-priority")
        prior_orders = {
            key: value["order"] for key, value in task_fields(body(journal)).items()
        }
        window = self.window("notaker")
        self.click("notaker", window["w"] - 39, first_row + 18)  # Edit first task.
        self.key("d")  # Calendar date picker in task form.
        self.screenshot("03a-task-date-picker")
        self.key("Home")  # Today, independent of the existing target month.
        new_target = (today + datetime.timedelta(days=7)).isoformat()
        self.key("Down")  # One week later.
        self.key("Return")
        self.key("Return", ctrl=True)
        wait_for(
            "target date saved",
            lambda: task_fields(body(journal))["dependent"]["target"] == new_target,
        )
        require(
            {key: value["order"] for key, value in task_fields(body(journal)).items()}
            == prior_orders,
            "Editing a date changed manual task priority",
        )
        calendar = open_view(calendar=True)
        require(
            calendar.get("calendar") is True
            and calendar.get("ordered_ids") == ["dependent", "future", "today"],
            "Calendar did not retain global manual priority",
        )
        self.screenshot("04-calendar-priority")
        require(reordered(), "Opening the calendar reordered tasks by date")

        open_view()
        self.click("notaker", pane_x + 100, first_row + 18)  # Source-note link.
        self.copied_text(b"Task smoke source")
        self.key("End", ctrl=True)
        self.type_text("\n::task")
        prior = len(events(trace))
        self.key("space")
        wait_for("inline task form", lambda: event_after(prior, "task_form_opened"))
        self.type_text("Created through inline command")
        self.key("Return")
        self.key("Tab")  # Focus the multiline description field.
        description = (
            "Context for this task.\n\n- [ ] Check the details\n- [ ] Write a summary"
        )
        self.type_text(description)
        self.screenshot("05-task-description")
        prior = len(events(trace))
        self.key("Return", ctrl=True)
        wait_for("inline task created", lambda: event_after(prior, "task_created"))

        def created():
            return next(
                (
                    task
                    for task in task_fields(body(journal)).values()
                    if task.get("title") == "Created through inline command"
                ),
                None,
            )

        created_task = wait_for("new task persisted in source note", created)
        require(created_task["id"], "Created task has no stable ID")
        require(created_task.get("target") == today.isoformat(), "New tasks should default to today")
        require(
            created_task.get("description") == description,
            "Multiline description was not saved",
        )
        require("::task" not in body(journal), "Inline trigger was left behind")
        self.key("s", ctrl=True)
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Task app did not exit cleanly")
        saved = body(journal)
        app = self.launch(
            [self.args.binary.resolve(), "--library", self.library], "restarted-app"
        )
        self.focus("notaker")
        open_view()
        self.screenshot("06-restart-tasks")
        require(body(journal) == saved, "Restart changed task source or priorities")
        require(
            not (self.library / ".git").exists(),
            "App initialized an unsolicited Git repo",
        )
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Restarted task app did not exit cleanly")
        self.record(
            "Future task priority, checkbox persistence, reorder, calendar, source navigation, "
            "inline creation and restart checked against Markdown source"
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build-release/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--pointer-client", type=Path, required=True)
    parser.add_argument(
        "--umbriel",
        default=shutil.which("umbriel") or "/run/current-system/sw/bin/umbriel",
    )
    args = parser.parse_args()
    args.notes = 0
    with tempfile.TemporaryDirectory(prefix="nttasks-") as runtime:
        os.chmod(runtime, 0o700)
        scenario = TaskScenario(args, runtime)
        try:
            scenario.exercise_tasks()
        except Exception as error:
            (scenario.root / "failure.txt").write_text(traceback.format_exc())
            if isinstance(error, subprocess.CalledProcessError):
                (scenario.root / "failure-command.log").write_bytes(
                    (error.stdout or b"") + (error.stderr or b"")
                )
            raise
        finally:
            scenario.cleanup()
    print("Task artifacts:", args.artifacts)


if __name__ == "__main__":
    main()
