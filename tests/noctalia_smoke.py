#!/usr/bin/env python3
"""Verify opting in, palette refresh, invalid updates and opt-out on private Wayland."""
import json
import time
from pathlib import Path

from chrome_smoke import ChromeScenario, main
from gui_smoke import require, wait_for
from performance_smoke import events


class NoctaliaScenario(ChromeScenario):
    initial_editor_mode = None

    def exercise(self):
        self.start()
        config = self.root / "config"
        self.env["NOCTALIA_CONFIG_HOME"] = str(config)
        self.env["NOCTALIA_CONFIG_DIR"] = str(config / "noctalia")
        trace = self.root / "events.jsonl"
        self.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
        # Isolate shell IPC as well as files: the test verifies our exact requests,
        # while Noctalia's real template CLI separately verifies the rendered export.
        helpers = self.root / "bin"
        helpers.mkdir()
        stub = helpers / "noctalia"
        stub.write_text('#!/bin/sh\nprintf "%s\\n" "$*" >> "$XDG_CONFIG_HOME/noctalia-requests"\n')
        stub.chmod(0o755)
        self.env["PATH"] = str(helpers) + ":" + self.env["PATH"]
        output = config / "notaker/noctalia.json"
        output.parent.mkdir(parents=True)
        dark = dict(surface="#191721", surface_container="#24212E", on_surface="#EFEAF7",
                    on_surface_variant="#B9B3C7", primary="#C4ADF5", secondary="#A6D9CA",
                    tertiary="#E5BEA4", error="#FFB4AB")
        output.write_text(json.dumps(dark))
        app = self.launch([self.args.binary.resolve(), "--library", self.library], "noctalia-app")
        self.focus("notaker")
        self.type_text("A quieter place to think\n\nCapture ideas. Make room for the details.")
        self.key("s", ctrl=True)

        def last_palette():
            return next((e for e in reversed(events(trace)) if e.get("event") == "palette_applied"), {})

        def expect(background):
            wait_for("palette " + background, lambda: last_palette().get("background") == background)

        self.settings(0)
        window = self.window("notaker")
        width, height = min(620, window["w"] - 24), min(650, window["h"] - 32)
        x, y = (window["w"] - width) / 2, (window["h"] - height) / 2

        def choose(index):
            self.click("notaker", x + 100, y + 61)
            self.click("notaker", x + 100, y + 99 + index * 34)

        choose(2)
        expect(dark["surface"])
        self.screenshot("01-noctalia-preview")
        require(not (config / "noctalia/notaker.toml").exists(), "Preview installed a shell template")
        self.click("notaker", x + width - 136, y + height - 24)
        state = self.library / ".notaker/theme.json"
        wait_for("Noctalia saved", lambda: state.exists() and json.loads(state.read_text())["active"] == "Noctalia")
        wait_for("palette bridge installed", lambda: (config / "noctalia/notaker.toml").exists())
        calls = config / "noctalia-requests"
        wait_for("shell reload and templates requested", lambda: calls.exists() and "msg templates-apply" in calls.read_text())
        require("msg config-reload" in calls.read_text(), "No shell reload requested")
        self.key("Escape")  # Leave the parent settings dialog.
        self.screenshot("02-noctalia-main")
        self.key("j", ctrl=True)
        self.focus("notaker-scratch")
        self.type_text("A fresh thought\n\nReady when you need it.")
        self.screenshot("03-noctalia-scratch")
        self.focus("notaker")
        light = dict(dark, surface="#FAF8FD", surface_container="#EFECF5", on_surface="#282331",
                     on_surface_variant="#696174", primary="#65518D", secondary="#31695D",
                     tertiary="#80543C", error="#BA1A1A")
        replacement = output.with_suffix(".tmp")
        replacement.write_text(json.dumps(light))
        replacement.replace(output)
        expect(light["surface"])
        require(last_palette()["light"], "External light palette did not update light mode")
        self.screenshot("04-noctalia-light")
        self.focus("notaker-scratch")
        self.screenshot("05-noctalia-light-scratch")
        self.focus("notaker")
        output.write_text("{partial")
        time.sleep(2.5)
        require(last_palette()["background"] == light["surface"], "Invalid update replaced valid colours")
        output.write_text(json.dumps(dark))
        expect(dark["surface"])
        self.settings(0)
        choose(0)
        self.click("notaker", x + width - 136, y + height - 24)
        wait_for("opt out saved", lambda: json.loads(state.read_text())["active"] == "Dark")
        self.key("Escape")
        output.write_text(json.dumps(light))
        time.sleep(2.5)
        require(last_palette()["name"] == "Dark", "External changes overrode explicit local theme")
        self.key("q", ctrl=True)
        require(app.wait(timeout=10) == 0, "Application failed to exit")
        self.record("Noctalia preview/save, bridge requests, atomic live updates in both windows, light mode, invalid data recovery and opt-out passed")


if __name__ == "__main__":
    main(NoctaliaScenario)
