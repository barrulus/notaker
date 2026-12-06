#!/usr/bin/env python3
"""Exercise custom formatter commands, persistence and highlighting on private Wayland."""

import json
import sys

from settings_smoke import SettingsScenario
from chrome_smoke import main
from gui_smoke import require, wait_for


class CodeSettingsScenario(SettingsScenario):
    def add_formatter(self, language, command):
        self.settings_row(76)
        self.type_text(language)
        self.key("Return")
        if command:
            self.type_text(command)
        else:
            self.key("BackSpace")
        self.key("Return")

    def exercise(self):
        self.start()
        config = self.library / ".notaker/tools.json"
        config.parent.mkdir(parents=True, exist_ok=True)
        preserved = {"servers": {"python": {"command": ["ruff", "server"]}},
                     "custom_metadata": {"keep": True}, "timeout_ms": 1200}
        config.write_text(json.dumps(preserved))
        formatter = self.root / "formatter with spaces"
        capture = self.root / "arguments.json"
        formatter.write_text(
            f"#!{sys.executable}\nimport json, sys\n"
            f"open({str(capture)!r}, 'w').write(json.dumps(sys.argv[1:]))\n"
            "sys.stdout.write(sys.stdin.read().replace('hello   world', 'hello world'))\n"
        )
        formatter.chmod(0o755)
        command = f"'{formatter}' --label 'two words'"
        app = self.launch([self.args.binary.resolve(), "--library", self.library], "code-settings")
        self.focus("notaker")
        original = "# Code settings\n\n```aardvark\nhello   world\n```\n"
        self.type_text(original)
        self.key("s", ctrl=True)
        note = wait_for("fixture note", lambda: next(iter(self.notes_containing("hello   world")), None))
        self.open_settings(4)
        self.add_formatter("aardvark", command)
        self.screenshot("01-custom-formatter")
        self.key("Escape")
        require(json.loads(config.read_text()) == preserved, "Cancel wrote formatter settings")
        self.open_settings(4)
        self.add_formatter("aardvark", command)
        self.save_settings()
        saved = wait_for("saved formatter", lambda: json.loads(config.read_text()).get("formatters"))
        require(saved["aardvark"] == [str(formatter), "--label", "two words"], "Command quoting changed")
        require(all(json.loads(config.read_text())[key] == value for key, value in preserved.items()),
                "Saving formatter settings changed unrelated configuration")
        self.key("F6")
        wait_for("formatter invoked", capture.exists)
        require(json.loads(capture.read_text()) == ["--label", "two words"], "Arguments were not literal")
        self.screenshot("02-formatting-preview")
        self.key("Return", ctrl=True)
        self.key("s", ctrl=True)
        wait_for("custom format applied", lambda: "hello world" in note.read_text())
        self.key("z", ctrl=True)
        self.key("s", ctrl=True)
        wait_for("one-step undo", lambda: "hello   world" in note.read_text())

        self.open_settings(4)
        self.add_formatter("aardvark", "notaker-missing-formatter --stdin")
        self.screenshot("03-missing-command")
        self.save_settings()
        wait_for("missing command saved", lambda: json.loads(config.read_text())["formatters"]["aardvark"][0] == "notaker-missing-formatter")
        self.key("F6")
        self.key("s", ctrl=True)
        require("hello   world" in note.read_text(), "Missing formatter changed source")
        self.open_settings(4)
        self.add_formatter("aardvark", command)
        self.save_settings()
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "App failed to exit")
        app = self.launch([self.args.binary.resolve(), "--library", self.library], "code-settings-restart")
        self.focus("notaker")
        self.open_settings(4)
        self.screenshot("04-persisted-command")
        self.add_formatter("aardvark", "")
        self.save_settings()
        wait_for("custom command removed", lambda: "aardvark" not in json.loads(config.read_text())["formatters"])

        self.open_settings(4)
        self.add_formatter("aardvark", command)
        external = json.loads(config.read_text())
        external["external_change"] = True
        config.write_text(json.dumps(external))
        self.save_settings()
        self.screenshot("05-external-change-protected")
        require(json.loads(config.read_text()) == external, "Settings overwrote external changes")
        self.key("Escape")

        # Highlighting remains available with no formatter configuration.
        self.key("End", ctrl=True)
        self.type_text("\n```typescript\ninterface User { name: string }\nconst greeting = `Hello ${user.name}`;\n```\n\n```lua\n--[[ a multiline\ncomment ]]\nlocal value = 42\n```\n")
        self.screenshot("06-language-highlighting")
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Restarted app failed to exit")
        self.record("Custom language commands preserve literal arguments and unrelated JSON; Cancel, save, restart, reset, missing tools, external changes, preview and undo work")


if __name__ == "__main__":
    main(CodeSettingsScenario)
