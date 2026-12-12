#!/usr/bin/env python3
"""Exercise Settings, retention, key capture and library switching on private Wayland."""

import json
from pathlib import Path

from chrome_smoke import ChromeScenario, main
from gui_smoke import require, wait_for


class SettingsScenario(ChromeScenario):
    def open_settings(self, tab=0):
        self.key("Escape")
        self.key("Escape")
        self.click("notaker", self.window("notaker")["w"] - 75, 27)
        self.settings_tab(tab)

    def choose_folder(self, path, move=False):
        self.open_settings()
        self.settings_row(138 if move else 64)
        self.type_text(str(path))
        self.key("Return")
        self.save_settings()

    def exercise(self):
        self.start()
        binary = self.args.binary.resolve()
        app = self.launch([binary, "--library", self.library], "settings-app")
        self.focus("notaker")
        marker = "Settings library fixture.\n"
        self.type_text(marker)
        self.key("s", ctrl=True)
        note = wait_for(
            "initial note", lambda: next(iter(self.notes_containing(marker)), None)
        )
        original_library = self.library
        self.open_settings()
        self.screenshot("01-library-settings")
        original = note.read_text()
        self.type_text("must not reach the editor")
        require(note.read_text() == original, "Settings leaked typing into the note")

        self.settings_tab(2)
        self.settings_row(64)
        self.type_text("3")
        self.key("Return")
        self.screenshot("02-history-settings")
        self.save_settings()
        policy = self.library / ".notaker/history.json"
        wait_for(
            "history limit saved",
            lambda: (
                policy.exists() and json.loads(policy.read_text())["max_revisions"] == 3
            ),
        )
        for index in range(5):
            self.type_text(f"Revision {index}.\n")
            self.key("s", ctrl=True)
        wait_for("last revision written", lambda: "Revision 4." in note.read_text())
        require(
            len(list((self.library / ".notaker/history").glob("*/*.revision.json")))
            <= 3,
            "Saved history exceeds configured limit",
        )
        self.open_settings(2)
        self.settings_row(64)
        self.type_text("1")
        self.key("Return")
        self.key("Escape")
        require(
            json.loads(policy.read_text())["max_revisions"] == 3,
            "Cancel saved history changes",
        )
        self.record(
            "Settings isolates input; history limits enforce retention and Cancel discards edits"
        )

        self.open_settings(3)
        for _ in range(3):
            self.key("Next")  # Scroll to Edit note title
        self.settings_row(106 + 16 * 40 - 360)
        self.key("s", ctrl=True)
        self.screenshot("03-conflicting-shortcut")
        self.key("F9")
        self.save_settings()
        prefs = self.library / ".notaker/preferences.json"
        wait_for(
            "shortcut saved",
            lambda: (
                prefs.exists()
                and json.loads(prefs.read_text())["shortcuts"]["rename"] == "F9"
            ),
        )
        self.key("F9")
        self.type_text("Custom shortcut title")
        self.key("Return")
        wait_for(
            "rebound action",
            lambda: 'title: "Custom shortcut title"' in note.read_text(),
        )
        self.open_settings(3)
        self.screenshot("04-keyboard-settings")
        self.key("Escape")
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Settings app failed to quit")
        app = self.launch([binary, "--library", self.library], "settings-restarted")
        self.focus("notaker")
        self.key("F9")
        self.type_text("Shortcut persisted after restart")
        self.key("Return")
        wait_for(
            "restarted shortcut",
            lambda: "Shortcut persisted after restart" in note.read_text(),
        )
        self.record(
            "Conflicting shortcut rejected; custom binding dispatches and survives restart"
        )

        self.key("End", ctrl=True)
        self.type_text("Pending text before moving.\n")
        moved = self.root / "moved-library"
        self.choose_folder(moved, move=True)
        default_file = Path(self.env["XDG_CONFIG_HOME"]) / "notaker/settings.json"
        wait_for(
            "moved library selected",
            lambda: (
                default_file.exists()
                and json.loads(default_file.read_text())["library"] == str(moved)
            ),
        )
        moved_note = moved / note.relative_to(original_library)
        require(
            "Pending text before moving." in moved_note.read_text(),
            "Move lost pending text",
        )
        require(note.exists(), "Move removed original backup")
        self.library = moved
        self.focus("notaker")
        self.open_settings()
        self.screenshot("05-moved-library")
        self.key("Escape")
        self.key("F9")
        self.type_text("Title in moved library")
        self.key("Return")
        wait_for(
            "moved library is writable",
            lambda: 'title: "Title in moved library"' in moved_note.read_text(),
        )

        invalid = self.root / "unsupported-library"
        (invalid / ".notaker").mkdir(parents=True)
        (invalid / ".notaker/library.json").write_text('{"format_version": 99}')
        previous_window = self.window("notaker")["id"]
        self.choose_folder(invalid)
        wait_for(
            "failed destination reopens original",
            lambda: (
                self.window("notaker")
                and self.window("notaker")["id"] != previous_window
            ),
        )
        self.focus("notaker")
        self.screenshot("06-failed-destination")
        self.key("Escape")
        require(
            b"Pending text before moving."
            in self.copied_text(b"Pending text before moving."),
            "Failed switch did not restore the original library",
        )
        require(
            json.loads(default_file.read_text())["library"] == str(moved),
            "Failed switch changed the default location",
        )

        other = self.root / "other-library"
        self.choose_folder(other)
        wait_for(
            "other library selected",
            lambda: json.loads(default_file.read_text())["library"] == str(other),
        )
        self.library = other
        self.focus("notaker")
        self.type_text("New default library.\n")
        self.key("s", ctrl=True)
        wait_for(
            "new library note", lambda: self.notes_containing("New default library.")
        )
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Switched app did not quit")
        app = self.launch([binary], "settings-default-launch")
        self.focus("notaker")
        require(
            b"New default library." in self.copied_text(b"New default library."),
            "Default launch opened the wrong notes folder",
        )
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Default app did not quit")
        self.record(
            "Move preserves notes/history and original backup; open switches libraries; next launch uses new default"
        )


if __name__ == "__main__":
    main(SettingsScenario)
