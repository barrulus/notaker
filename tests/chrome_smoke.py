#!/usr/bin/env python3
"""Exercise notebook chrome, settings and scratch destinations on private Umbriel."""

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


class ChromeScenario(Scenario):
    def pointer(self, app_id, x, y, *commands):
        self.ipc("settle")
        window = self.window(app_id)
        require(window is not None, "Missing window: " + app_id)
        self.run(
            [
                self.args.pointer_client,
                "1280",
                "720",
                "move",
                round(window["x"] + x),
                round(window["y"] + y),
                *commands,
            ]
        )

    def click(self, app_id, x, y):
        self.pointer(app_id, x, y, "click", "272")

    def hover(self, app_id, x, y, name):
        self.ipc("settle")
        window = self.window(app_id)
        pointer = self.launch(
            [
                self.args.pointer_client,
                "1280",
                "720",
                "move",
                round(window["x"] + x),
                round(window["y"] + y),
                "pause",
                "1600",
            ],
            name + "-pointer",
        )
        time.sleep(0.8)
        self.screenshot(name)
        require(pointer.wait(timeout=3) == 0, "Tooltip pointer client failed")

    def drag(self, app_id, start, finish):
        self.ipc("settle")
        window = self.window(app_id)
        commands = [
            self.args.pointer_client,
            "1280",
            "720",
            "move",
            round(window["x"] + start[0]),
            round(window["y"] + start[1]),
            "press",
            "272",
            "pause",
            "100",
        ]
        for index in range(1, 7):
            progress = index / 6
            commands.extend(
                [
                    "move",
                    round(window["x"] + start[0] + (finish[0] - start[0]) * progress),
                    round(window["y"] + start[1] + (finish[1] - start[1]) * progress),
                    "pause",
                    "60",
                ]
            )
        commands.extend(["release", "272"])
        self.run(commands)

    def ui(self):
        path = self.library / ".notaker" / "ui.json"
        return json.loads(path.read_text()) if path.exists() else {}

    def notebook_order(self):
        path = self.library / ".notaker" / "notebooks.json"
        return json.loads(path.read_text()).get("order") if path.exists() else self.ui().get("notebook_order")

    def notebook_notes(self, notebook, marker):
        if notebook == "Journal":
            return self.notes_containing(marker)
        folder = self.library / "Notebooks" / notebook
        return [p for p in folder.glob("*.md") if marker in p.read_text()]

    @staticmethod
    def tab_center(order, name):
        # Public chrome geometry: overlapped tabs begin after the New notebook control.
        x = 64
        for notebook in order:
            width = 110  # All fixture names fit the minimum rendered tab width.
            if notebook == name:
                return x + width / 2, 92
            x += width - 12
        raise AssertionError("Unknown notebook tab: " + name)

    def create_note_with_button(self, notebook, marker):
        window = self.window("notaker")
        self.click("notaker", window["w"] - 34, 85)
        self.type_text(marker)
        self.key("s", ctrl=True)
        return wait_for(
            "note created in " + notebook,
            lambda: next(iter(self.notebook_notes(notebook, marker)), None),
        )

    def settings(self, item):
        window = self.window("notaker")
        self.key("Escape")
        self.key("Escape")
        self.click("notaker", window["w"] - 75, 27)
        self.settings_tab(3 if item == 1 else 1)
        if item == 0:
            self.settings_row(0)
        elif item == 2:
            self.settings_row(212)
            self.save_settings()

    def settings_geometry(self, app_id="notaker"):
        window = self.window(app_id)
        width, height = min(760, window["w"] - 24), min(640, window["h"] - 24)
        return (window["w"] - width) / 2, (window["h"] - height) / 2, width, height

    def settings_tab(self, index, app_id="notaker"):
        x, y, width, height = self.settings_geometry(app_id)
        navigation = min(160, max(82, width * .25))
        header = 38 if height < 360 else 70
        row_height = min(36, (height - header - 52) / 5)
        self.click(app_id, x + 12 + navigation / 2, y + header + (index + .5) * row_height)

    def settings_row(self, offset, app_id="notaker"):
        x, y, width, height = self.settings_geometry(app_id)
        navigation = min(160, max(82, width * .25))
        self.click(
            app_id, x + navigation + 28 + (width - navigation - 44) / 2,
            y + (38 if height < 360 else 70) + offset + 16
        )

    def save_settings(self, app_id="notaker"):
        x, y, width, height = self.settings_geometry(app_id)
        self.click(app_id, x + width - 85, y + height - 26)

    def edit_note_title(self, note):
        original = note.read_text()
        original_id = next(
            line for line in original.splitlines() if line.startswith("id:")
        )
        body = original.split("---\n", 2)[2]
        window = self.window("notaker")
        self.click("notaker", window["w"] - 64, 148)
        self.type_text("A deliberate title")
        self.key("Return")
        wait_for(
            "visible Edit title button",
            lambda: 'title: "A deliberate title"' in note.read_text(),
        )
        require(
            note.read_text().split("---\n", 2)[2] == body,
            "Renaming changed the note body",
        )

        self.click("notaker", 330, 148)
        self.type_text("Cancelled title")
        self.key("Escape")
        require(
            'title: "A deliberate title"' in note.read_text(),
            "Cancel changed the title",
        )
        self.click("notaker", 330, 148)
        self.type_text("   ")
        self.key("Return")
        require(
            'title: "A deliberate title"' in note.read_text(), "Accepted a blank title"
        )

        # Submit the edit before the 750ms autosave delay, without separate process waits.
        self.key("End", ctrl=True)
        self.run(
            [
                "wtype",
                "Pending body edit.\n",
                "-k",
                "F2",
                "Title with pending edits",
                "-k",
                "Return",
            ]
        )
        wait_for(
            "dirty note renamed",
            lambda: 'title: "Title with pending edits"' in note.read_text(),
        )
        require("Pending body edit.\n" in note.read_text(), "Rename lost pending text")
        require(
            original_id in note.read_text().splitlines(), "Rename changed note identity"
        )
        self.screenshot("02-editable-title")
        self.record(
            "Title button, clickable heading and F2 support renaming, cancellation, blank validation and pending body edits"
        )

    def choose_icon_style(self, name):
        self.settings(3)
        self.settings_row(78 + 40 * ("outline", "bold", "duotone").index(name))
        self.screenshot("icons-" + name + "-picker")
        self.save_settings()
        wait_for("icon style " + name, lambda: self.ui().get("icon_style") == name)

    def minimum_width_overflow(self, trace):
        main = self.focus("notaker")
        if not main.get("floating", False):
            self.ipc("msg", "window-toggle-floating", main["id"])
            wait_for(
                "main floating for resize",
                lambda: self.window("notaker").get("floating"),
            )
        main = self.window("notaker")
        self.drag("notaker", (main["w"] - 2, main["h"] / 2), (400, main["h"] / 2))
        wait_for("main minimum width", lambda: self.window("notaker")["w"] == 760)
        self.screenshot("06-minimum-width")
        for index in range(8):
            name = f"Overflow {index:02d}"
            prior = len(events(trace))
            self.click("notaker", 34, 85)
            self.type_text(name)
            self.key("Return")
            wait_for(
                "overflow notebook " + name,
                lambda name=name: (self.library / "Notebooks" / name).is_dir(),
            )
            wait_for(
                "overflow notebook selected",
                lambda prior=prior: any(
                    e.get("event") == "document_loaded" for e in events(trace)[prior:]
                ),
            )
        self.screenshot("07-overflow-current-tab")
        self.key("Tab", ctrl=True)
        self.click("notaker", 119, 92)
        self.create_note_with_button(
            "Journal", "Keyboard revealed Journal at minimum width.\n"
        )
        self.pointer(
            "notaker", 400, 92, "axis", "horizontal", "10000", "axis-stop", "horizontal"
        )
        self.click("notaker", self.window("notaker")["w"] - 120, 92)
        self.create_note_with_button(
            "Overflow 07", "Wheel reached the final overflowing notebook.\n"
        )
        self.screenshot("08-overflow-wheel")
        self.record(
            "At 760px minimum width, keyboard switching reveals the selected tab and horizontal wheel reaches overflowing notebooks"
        )

    def exercise(self):
        journal = self.library / "Journal" / "start.md"
        journal.parent.mkdir(parents=True)
        journal.write_text("# Journal fixture\n\nNotebook chrome validation.\n")
        for notebook in ("Alpha", "Beta"):
            folder = self.library / "Notebooks" / notebook
            folder.mkdir(parents=True)
            (folder / "start.md").write_text(
                "# " + notebook + "\n\nPortable fixture.\n"
            )
        self.start()
        trace = self.root / "events.jsonl"
        self.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
        binary = self.args.binary.resolve()
        app = self.launch([binary, "--library", self.library], "app")
        self.focus("notaker")
        wait_for(
            "initial library discovery",
            lambda: any(e.get("event") == "library_ready" for e in events(trace)),
        )
        self.screenshot("01-initial-chrome")

        before_create = len(events(trace))
        self.click("notaker", 34, 85)
        self.type_text("Gamma")
        self.key("Return")
        wait_for(
            "new notebook from left control",
            lambda: (self.library / "Notebooks/Gamma").is_dir(),
        )
        wait_for(
            "new notebook selected",
            lambda: any(
                e.get("event") == "document_loaded"
                for e in events(trace)[before_create:]
            ),
        )
        gamma_note = self.create_note_with_button(
            "Gamma", "Created using the right New note button.\n"
        )
        self.record(
            "Left New notebook and right New note controls create distinct portable notebook/note data"
        )
        self.edit_note_title(gamma_note)
        for style in ("duotone", "outline", "bold"):
            self.choose_icon_style(style)
            self.screenshot("icons-" + style + "-dark")

        order = ["Journal", "Alpha", "Beta", "Gamma"]
        alpha_x, alpha_y = self.tab_center(order, "Alpha")
        self.drag("notaker", self.tab_center(order, "Beta"), (alpha_x - 20, alpha_y))
        expected = ["Journal", "Beta", "Alpha", "Gamma"]
        wait_for(
            "dragged notebook order persisted",
            lambda: self.notebook_order() == expected,
        )
        self.screenshot("02-reordered-tabs")
        self.key("q", ctrl=True)
        require(
            app.wait(timeout=10) == 0, "Application did not close after tab reorder"
        )
        before_restart = len(events(trace))
        app = self.launch([binary, "--library", self.library], "app-restarted")
        self.focus("notaker")
        require(self.ui().get("icon_style") == "bold", "Icon style lost after restart")
        wait_for(
            "restarted library discovery",
            lambda: any(
                e.get("event") == "library_ready"
                for e in events(trace)[before_restart:]
            ),
        )
        self.click("notaker", *self.tab_center(expected, "Beta"))
        beta_note = self.create_note_with_button(
            "Beta", "Selected the persisted second tab after restart.\n"
        )
        require(
            self.notebook_order() == expected,
            "Tab order changed after restart",
        )
        self.record(
            "Dragging reorders overlapping tabs; restart retains order and the second visible tab selects Beta"
        )

        self.hover("notaker", 388, 217, "03-read-mode-tooltip")
        prior = len(events(trace))
        self.click("notaker", 388, 217)
        wait_for(
            "read mode selector",
            lambda: any(
                e.get("event") == "preview_ready" for e in events(trace)[prior:]
            ),
        )
        self.screenshot("04-icon-preview")
        self.click("notaker", 450, 217)
        self.key("F2")
        self.drag("notaker", self.tab_center(expected, "Gamma"), (90, 92))
        require(
            self.notebook_order() == expected,
            "Modal rename prompt allowed notebook reorder",
        )
        self.type_text("Renamed with title action")
        self.key("Return")
        wait_for(
            "rename title action",
            lambda: "Renamed with title action" in beta_note.read_text(),
        )
        self.record(
            "Mode buttons expose hover help; title editing remains modal without a duplicate toolbar action"
        )

        original_theme = self.ui().get("light", False)
        self.settings(0)
        window = self.window("notaker")
        theme_width = min(620, window["w"] - 24)
        theme_height = min(650, window["h"] - 32)
        theme_x = (window["w"] - theme_width) / 2
        theme_y = (window["h"] - theme_height) / 2
        theme_body_y = theme_y + 46
        self.click("notaker", theme_x + 100, theme_body_y + 15)
        self.click(
            "notaker", theme_x + 100, theme_body_y + (53 if original_theme else 87)
        )
        self.click("notaker", theme_x + theme_width - 136, theme_y + theme_height - 24)
        wait_for(
            "theme from settings gear",
            lambda: self.ui().get("light", False) != original_theme,
        )
        self.settings(0)
        self.click("notaker", theme_x + 100, theme_body_y + 55)
        self.type_text("Smoke palette")
        self.key("Return")

        def theme_state():
            path = self.library / ".notaker" / "theme.json"
            return json.loads(path.read_text()) if path.exists() else {}

        wait_for(
            "named colour set saved",
            lambda: theme_state().get("active") == "Smoke palette",
        )
        self.settings(0)
        self.click("notaker", theme_x + 100, theme_body_y + 99)
        self.key("a", ctrl=True)
        self.type_text("70")
        self.key("Return")
        assert theme_state()["sets"]["Smoke palette"]["opacity"] == 1
        self.click("notaker", theme_x + theme_width - 136, theme_y + theme_height - 24)
        wait_for(
            "background opacity saved",
            lambda: (
                abs(
                    theme_state()
                    .get("sets", {})
                    .get("Smoke palette", {})
                    .get("opacity", 1)
                    - 0.7
                )
                < 0.001
            ),
        )
        self.settings(0)
        self.click("notaker", theme_x + 100, theme_body_y + 232)
        self.key("a", ctrl=True)
        self.type_text("#E5EEE0")
        self.key("Return")
        assert (
            theme_state()["sets"]["Smoke palette"]["colors"].get("background")
            != "#E5EEE0"
        )
        self.click("notaker", theme_x + theme_width - 136, theme_y + theme_height - 24)
        wait_for(
            "custom background colour saved",
            lambda: (
                theme_state()
                .get("sets", {})
                .get("Smoke palette", {})
                .get("colors", {})
                .get("background")
                == "#E5EEE0"
            ),
        )
        self.settings(0)
        self.screenshot("05-custom-colours-and-opacity")
        require(
            self.ui().get("icon_style") == "bold", "Theme save overwrote icon choice"
        )
        saved_theme = theme_state()
        self.click("notaker", theme_x + 100, theme_body_y + 99)
        self.key("a", ctrl=True)
        self.type_text("20")
        self.key("Return")
        self.key("Escape")
        assert theme_state() == saved_theme
        self.settings(0)
        self.click("notaker", theme_x + theme_width - 100, theme_body_y + 55)
        wait_for("custom set deleted", lambda: not theme_state().get("sets"))
        self.click("notaker", theme_x + theme_width - 57, theme_y + theme_height - 24)
        self.settings(1)
        self.screenshot("05-settings-shortcuts")
        self.key("Escape")
        self.record("Settings gear opens theme and keyboard-shortcut actions")

        self.minimum_width_overflow(trace)

        self.key("j", ctrl=True)
        scratch = self.focus("notaker-scratch")
        require(
            scratch["workspace"] == "ws-2" or scratch["workspace"].endswith(":2"),
            f"Scratch lost its distinct compositor identity: {scratch}",
        )
        seed = "Shared scratch starts in Journal.\n"
        self.type_text(seed)
        self.key("s", ctrl=True)
        journal_scratch = wait_for(
            "saved Journal scratch",
            lambda: next(iter(self.notes_containing(seed)), None),
        )
        original_id = next(
            line
            for line in journal_scratch.read_text().splitlines()
            if line.startswith("id:")
        )
        self.click("notaker-scratch", scratch["w"] - 88, 23)
        self.focus("notaker")
        require(
            seed.encode() in self.copied_text(seed.encode()),
            "Open did not share the scratch entry in main",
        )
        self.focus("notaker-scratch")
        self.key("End", ctrl=True)
        dirty = "Dirty edit retained while changing destination.\n"
        self.type_text(dirty)
        # Switching destinations must save the old note and start a separate capture.
        self.click("notaker-scratch", 100, 66)
        self.click("notaker-scratch", 100, 108 + 34 * expected.index("Gamma"))
        wait_for("previous scratch saved in Journal",
                 lambda: journal_scratch.exists() and seed + dirty in journal_scratch.read_text())
        require(original_id in journal_scratch.read_text().splitlines(),
                "Changing destination changed the previous capture's identity")
        require(not self.notebook_notes("Gamma", seed),
                "Changing destination moved or copied the previous capture")
        self.focus("notaker")
        require(
            (seed + dirty).encode() in self.copied_text((seed + dirty).encode()),
            "Shared main buffer lost the dirty scratch edit",
        )
        self.create_note_with_button("Journal", "Main stayed in the original scratch notebook.\n")
        self.record("Changing Scratch destination preserves the old note and the main window's notebook")
        scratch = self.focus("notaker-scratch")
        marker = "Scratch selected Gamma and retained this entry.\n"
        self.type_text(marker)
        self.key("s", ctrl=True)
        scratch_note = wait_for(
            "scratch saved to selected notebook",
            lambda: next(iter(self.notebook_notes("Gamma", marker)), None),
        )
        require(seed not in scratch_note.read_text() and dirty not in scratch_note.read_text(),
                "New capture inherited the previous note content")
        require(original_id not in scratch_note.read_text().splitlines(),
                "New capture reused the previous note identity")
        require(
            scratch_note != gamma_note,
            "Scratch New overwrote the earlier notebook note",
        )
        require(
            not self.notes_containing(marker),
            "Scratch destination selection still wrote to Journal",
        )
        self.click("notaker-scratch", scratch["w"] - 64, 110)
        self.type_text("Scratch title chosen by me")
        self.key("Return")
        wait_for(
            "scratch title edited",
            lambda: 'title: "Scratch title chosen by me"' in scratch_note.read_text(),
        )
        # Scratch exposes the same settings, and selection is shared with main.
        self.click("notaker-scratch", scratch["w"] - 225, 23)
        self.settings_tab(1, "notaker-scratch")
        self.settings_row(158, "notaker-scratch")
        self.save_settings("notaker-scratch")
        wait_for(
            "scratch selects Duotone", lambda: self.ui().get("icon_style") == "duotone"
        )
        self.screenshot("09-scratch-destination")
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Application did not flush scratch on quit")
        app = self.launch(
            [binary, "--library", self.library, "--scratch"], "app-scratch-restarted"
        )
        scratch = self.focus("notaker-scratch")
        require(
            scratch["workspace"] == "ws-2" or scratch["workspace"].endswith(":2"),
            "Cold scratch restart lost workspace/app ID rule",
        )
        self.require_empty_editor()
        require(
            marker in scratch_note.read_text(), "Scratch restart changed saved entry"
        )
        require(
            'title: "Scratch title chosen by me"' in scratch_note.read_text(),
            "Scratch title lost on restart",
        )
        require(
            self.ui().get("icon_style") == "duotone",
            "Scratch icon style lost after restart",
        )
        self.screenshot("10-scratch-reopened")
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Restarted scratch failed clean exit")
        self.record(
            "Scratch notebook selector routes new entries to Gamma; restart preserves saved notes and opens an empty Scratch"
        )
        (self.root / "chrome.json").write_text(
            json.dumps(
                {
                    "new_notebook_control": True,
                    "new_note_control": True,
                    "tab_order_persisted": expected,
                    "icon_actions": ["preview", "rename"],
                    "tooltip_screenshot": "03-preview-icon-tooltip.png",
                    "settings_theme": True,
                    "settings_shortcuts_screenshot": "05-settings-shortcuts.png",
                    "minimum_width": 760,
                    "overflow_keyboard_reveal": True,
                    "overflow_wheel": True,
                    "dirty_scratch_preserved": True,
                    "shared_main_keeps_notebook": True,
                    "scratch_destination": "Gamma",
                    "scratch_reopened": True,
                    "scratch_app_id": "notaker-scratch",
                },
                indent=2,
            )
            + "\n"
        )


def main(scenario_class=ChromeScenario):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--pointer-client", type=Path, required=True)
    parser.add_argument(
        "--umbriel",
        default=shutil.which("umbriel") or "/run/current-system/sw/bin/umbriel",
    )
    args = parser.parse_args()
    args.notes = 0
    with tempfile.TemporaryDirectory(prefix="ntchrome-") as runtime:
        os.chmod(runtime, 0o700)
        scenario = scenario_class(args, runtime)
        try:
            scenario.exercise()
        except Exception as error:
            (scenario.root / "failure.txt").write_text(traceback.format_exc())
            if isinstance(error, subprocess.CalledProcessError):
                (scenario.root / "failure-command.log").write_bytes(
                    (error.stdout or b"") + (error.stderr or b"")
                )
            try:
                scenario.screenshot("99-failure")
            except (OSError, RuntimeError, subprocess.SubprocessError) as capture_error:
                print("Failure screenshot:", capture_error)
            raise
        finally:
            scenario.cleanup()
    print("Chrome artifacts:", args.artifacts)


if __name__ == "__main__":
    main()
