#!/usr/bin/env python3
"""Formatter discovery, modal saves and click-to-confirm trash on private Wayland."""

import json
import sys

from chrome_smoke import main
from settings_smoke import SettingsScenario
from gui_smoke import require, wait_for


class DiscoveryScenario(SettingsScenario):
    def theme_geometry(self):
        window = self.window("notaker")
        width, height = min(620, window["w"] - 24), min(650, window["h"] - 32)
        return (window["w"] - width) / 2, (window["h"] - height) / 2, width, height

    def exercise(self):
        self.start()
        bin_dir = self.root / "tools"
        bin_dir.mkdir()
        calls = self.root / "formatter-arguments.json"
        ruff = bin_dir / "ruff"
        ruff.write_text(f"#!{sys.executable}\nimport json, sys\n"
                        f"open({str(calls)!r}, 'w').write(json.dumps(sys.argv[1:]))\n"
                        "sys.stdout.write(sys.stdin.read().replace('x=1', 'x = 1'))\n")
        ruff.chmod(0o755)
        (bin_dir / "stylua").write_text("not executable")
        child_env = dict(self.env, PATH=str(bin_dir))
        app = self.launch([self.args.binary.resolve(), "--library", self.library],
                          "discovery-app", env=child_env)
        self.focus("notaker")
        self.type_text("# Discovery fixture\n\n```python\nx=1\n```\n")
        self.key("s", ctrl=True)
        note = wait_for("fixture note", lambda: next(iter(self.notes_containing("Discovery fixture")), None))
        config = self.library / ".notaker/tools.json"
        self.open_settings(4)
        self.screenshot("01-empty-formatter-list")
        require(not config.exists(), "Opening settings auto-configured formatters")
        self.key("Escape")

        window = self.window("notaker")
        self.click("notaker", window["w"] - 180, window["h"] - 16)
        self.screenshot("02-first-run-scan")
        self.key("Escape")
        require(not config.exists(), "Cancelled scan wrote tools.json")
        wait_for("first-run offer dismissed", lambda: self.ui().get("formatter_offer_dismissed"))

        self.open_settings(4)
        self.settings_row(116)
        self.save_settings()
        wait_for("scan saved", config.exists)
        require(json.loads(config.read_text())["adapters"] == {"python": str(ruff)},
                "Scan included unavailable or nonexecutable tools")
        self.type_text("After settings save.\n")
        self.key("s", ctrl=True)
        wait_for("settings save closed dialog", lambda: "After settings save." in note.read_text())
        self.key("F6")
        wait_for("detected adapter invoked", calls.exists)
        self.key("Return", ctrl=True)
        self.key("s", ctrl=True)
        wait_for("detected adapter applied", lambda: "x = 1" in note.read_text())
        require("--isolated" in json.loads(calls.read_text()), "Scan lost adapter isolation")
        self.key("Escape")

        # A later scan discovers new tools without replacing existing custom choices.
        data = json.loads(config.read_text())
        data["formatters"] = {"py": ["my-chosen-formatter"]}
        data["servers"] = {"python": {"command": ["my-server"]}}
        config.write_text(json.dumps(data))
        (bin_dir / "shfmt").symlink_to(ruff)
        self.open_settings(4)
        self.settings_row(116)
        self.save_settings()
        wait_for("new tool added", lambda: "bash" in json.loads(config.read_text())["adapters"])
        saved = json.loads(config.read_text())
        require(saved["formatters"] == data["formatters"] and saved["servers"] == data["servers"],
                "Scan replaced user configuration")
        self.open_settings(4)
        self.settings_row(116)
        self.screenshot("03-rescan-keeps-custom-commands")
        self.save_settings()
        require(json.loads(config.read_text()) == saved, "Repeated scan changed configuration")

        # Save as, changed Save, and unchanged Save must all dismiss the colour dialog.
        theme = self.library / ".notaker/theme.json"
        self.settings(0)
        x, y, width, height = self.theme_geometry()
        self.click("notaker", x + 100, y + 46 + 55)
        self.type_text("Discovery colours")
        self.key("Return")
        wait_for("colour set saved", lambda: theme.exists() and json.loads(theme.read_text())["active"] == "Discovery colours")
        self.save_settings()
        self.type_text("After colour Save as.\n")
        self.key("s", ctrl=True)
        wait_for("Save as closed colour dialog", lambda: "After colour Save as." in note.read_text())

        self.settings(0)
        self.click("notaker", x + 100, y + 46 + 99)
        self.type_text("85")
        self.key("Return")
        self.click("notaker", x + width - 136, y + height - 24)
        wait_for("opacity saved", lambda: abs(json.loads(theme.read_text())["sets"]["Discovery colours"]["opacity"] - 0.85) < 0.001)
        self.save_settings()
        self.type_text("After colour Save.\n")
        self.key("s", ctrl=True)
        wait_for("Save closed colour dialog", lambda: "After colour Save." in note.read_text())
        self.settings(0)
        self.click("notaker", x + width - 136, y + height - 24)
        self.save_settings()
        self.type_text("After unchanged Save.\n")
        self.key("s", ctrl=True)
        wait_for("unchanged Save closed dialog", lambda: "After unchanged Save." in note.read_text())

        # No, Escape and the default Enter leave the note intact; Yes trashes it.
        def trash():
            self.click("notaker", 299 + 6 * 42, 217)
        window = self.window("notaker")
        dialog_x = max(12, (window["w"] - 440) / 2)
        dialog_y = max(48, (window["h"] - 150) / 2)
        trash()
        self.screenshot("04-delete-confirmation")
        self.click("notaker", dialog_x + 293, dialog_y + 120)
        require(note.exists(), "No deleted the note")
        trash()
        self.key("Escape")
        require(note.exists(), "Escape deleted the note")
        trash()
        self.key("Return")
        require(note.exists(), "Default Enter deleted the note")
        trash()
        self.click("notaker", dialog_x + 381, dialog_y + 120)
        wait_for("Yes moved note to trash", lambda: not note.exists())
        self.screenshot("05-note-trashed")
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "App failed to exit")
        app = self.launch([self.args.binary.resolve(), "--library", self.library],
                          "discovery-restart", env=child_env)
        self.focus("notaker")
        self.screenshot("06-first-run-offer-stays-dismissed")
        require(self.ui().get("formatter_offer_dismissed"), "Scan offer returned after restart")
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Restart failed to exit")
        self.record("Explicit scans add only installed formatters and preserve custom commands; Save closes settings and colour dialogs; Yes/No confirms trash without typing")


if __name__ == "__main__":
    main(DiscoveryScenario)
