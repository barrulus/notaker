#!/usr/bin/env python3
"""Real isolated AT-SPI registry/libatspi/Orca integration, not human acceptance."""

import argparse
import json
import os
import re
import shutil
import signal
import struct
import subprocess
import tempfile
import time
import traceback
from pathlib import Path

from gui_smoke import Scenario, require, wait_for
from wayland_keyboard import PhysicalKeyboard


class AccessibilityScenario(Scenario):
    def bus(self, name):
        address = f"unix:path={self.runtime}/{name}.sock"
        config = self.root / f"{name}.conf"
        config.write_text(
            f"""<busconfig><type>session</type><listen>{address}</listen><auth>EXTERNAL</auth><policy context="default"><allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/></policy></busconfig>"""
        )
        self.launch(["dbus-daemon", "--nofork", "--config-file", config], name)
        wait_for(name + " socket", lambda: (self.runtime / f"{name}.sock").exists())
        return address

    def exercise(self):
        self.start()
        session = self.bus("session")
        self.env.update(
            DBUS_SESSION_BUS_ADDRESS=session,
            DCONF_PROFILE="/dev/null",
            NO_AT_BRIDGE="0",
            PULSE_SERVER=f"unix:{self.runtime}/no-audio",
            SPEECHD_ADDRESS=f"unix_socket:{self.runtime}/no-speech",
        )
        self.launch(
            [
                self.args.atspi / "libexec/at-spi-bus-launcher",
                "--launch-immediately",
            ],
            "accessibility-launcher",
        )

        def bus_address():
            response = self.run(
                [
                    "dbus-send",
                    "--session",
                    "--print-reply",
                    "--dest=org.a11y.Bus",
                    "/org/a11y/bus",
                    "org.a11y.Bus.GetAddress",
                ]
            ).stdout.decode()
            match = re.search(r'string "([^"]+)"', response)
            return match[1] if match else None

        a11y = wait_for("real accessibility bus launcher", bus_address)
        self.env["AT_SPI_BUS_ADDRESS"] = a11y
        registry_env = dict(self.env, DBUS_SESSION_BUS_ADDRESS=a11y)
        registry = self.launch(
            [self.args.atspi / "libexec/at-spi2-registryd"],
            "registry",
            env=registry_env,
        )
        self.launch(
            [
                "dbus-monitor",
                "--address",
                a11y,
                "interface='org.a11y.atspi.DeviceEventController'",
                "interface='org.a11y.atspi.DeviceEventListener'",
            ],
            "keyboard-protocol",
        )
        app = self.launch(
            [self.args.binary.resolve(), "--library", self.library], "app"
        )
        self.focus("notaker")
        self.type_text("Initial accessible journal.")
        self.key("s", ctrl=True)
        probe = self.run(
            [
                "python3",
                Path(__file__).with_name("atspi_probe.py"),
                "--library",
                self.args.atspi / "lib/libatspi.so.0",
                "--output",
                self.root / "atspi.json",
            ]
        )
        (self.root / "probe.log").write_bytes(probe.stdout + probe.stderr)
        wait_for(
            "AT-SPI text persisted", lambda: self.notes_containing("AT-SPI café 日本語")
        )
        wait_for(
            "AT-SPI Theme action persisted",
            lambda: json.loads((self.library / ".notaker/ui.json").read_text()).get(
                "light"
            ),
        )
        self.key("Escape")  # Return from the Settings popover to the note editor.
        self.record(
            "Real libatspi client verified icon labels, edited Unicode text, moved caret and activated Settings → Theme"
        )
        apps = self.run([self.args.orca, "--list-apps"])
        (self.root / "orca-apps.log").write_bytes(apps.stdout + apps.stderr)
        require(
            b"NoTaker" in apps.stdout + apps.stderr, "Orca did not discover NoTaker"
        )
        self.record(
            "Actual Orca --list-apps recognizes NoTaker on the private accessibility bus"
        )
        physical = PhysicalKeyboard(self.env)
        orca = self.launch(
            [self.args.orca, "--debug-file", self.root / "orca-debug.log", "--debug"],
            "orca",
        )
        time.sleep(2)
        require(orca.poll() is None, "Orca exited before navigation; inspect orca.log")
        self.focus("notaker")
        self.key("Home", ctrl=True)
        self.key("Right")
        self.key("Right")
        self.type_text(" accessible ")
        self.key("s", ctrl=True)
        time.sleep(2)
        self.screenshot("accessibility-editor")
        debug = (
            (self.root / "orca-debug.log").read_text(errors="replace")
            if (self.root / "orca-debug.log").exists()
            else ""
        )
        require(orca.poll() is None, "Orca exited during navigation; inspect orca.log")
        require(
            "Processing object:text-caret-moved" in debug and "Note editor" in debug,
            "Orca did not process editor navigation events",
        )
        require(
            "SPEECH OUTPUT: 'Note editor entry AT-SPI café 日本語'" in debug,
            "Orca did not generate the editor's initial spoken text",
        )
        require(
            "BRAILLE LINE:" in debug and "AT accessible -SPI café 日本語" in debug,
            "Orca did not retrieve updated text for its presentation pipeline",
        )
        require(
            "TextEventReason.NAVIGATION_BY_CHARACTER" in debug
            and "TextEventReason.TYPING" in debug
            and "SPEECH OUTPUT: 'c'" in debug,
            "Orca did not receive real keys and generate navigation/typing speech",
        )
        note = wait_for(
            "typed accessible journal",
            lambda: self.notes_containing("AT accessible -SPI"),
        )[0]
        before = note.read_text()
        physical.upload()
        for code, pressed in ((110, 1), (35, 1), (35, 0), (110, 0)):
            physical.send(
                6,
                1,
                struct.pack(
                    "=III", int(time.monotonic() * 1000) & 0xFFFFFFFF, code, pressed
                ),
            )
            physical.sync()
            time.sleep(0.05)
        time.sleep(
            1.5
        )  # Let the ordinary autosave debounce expose any leaked initial key.
        shortcut_text = note.read_text()
        shortcut_consumed = shortcut_text == before
        debug = (self.root / "orca-debug.log").read_text(errors="replace")
        require(
            "LEARN MODE PRESENTER: Is now active" in debug,
            "Orca did not enter learn mode",
        )
        self.key("q")
        self.key("Escape")
        time.sleep(0.5)
        require(
            note.read_text() == shortcut_text,
            "Orca modal keyboard grab leaked typed keys into document",
        )
        before_new = note.read_text()
        self.run(["wtype", "-M", "ctrl", "-k", "n", "-m", "ctrl", "queued new journal"])
        self.key("s", ctrl=True)
        new_notes = wait_for(
            "new-note command followed immediately by queued typing",
            lambda: self.notes_containing("queued new journal"),
        )
        require(
            note.read_text() == before_new,
            "Queued typing crossed into the previous journal",
        )
        note = new_notes[0]
        # A stopped listener must neither freeze the UI nor replay the timed-out
        # key a second time when it eventually responds.
        os.kill(orca.pid, signal.SIGSTOP)
        self.key("End", ctrl=True)
        self.type_text(" timeout-fallback")
        self.key("s", ctrl=True)
        wait_for(
            "typing with stopped screen reader",
            lambda: " timeout-fallback" in note.read_text(),
        )
        os.kill(orca.pid, signal.SIGCONT)
        time.sleep(0.5)
        require(
            note.read_text().count(" timeout-fallback") == 1,
            "Timed-out key replay duplicated text",
        )
        (self.root / "orca-observation.json").write_text(
            json.dumps(
                {
                    "process_running": orca.poll() is None,
                    "mentions_notaker": "notaker" in debug.lower(),
                    "mentions_editor": "Note editor" in debug,
                    "navigation_events_processed": True,
                    "speech_text_generated": True,
                    "updated_braille_text_generated": True,
                    "keyboard_navigation_speech": True,
                    "modal_key_consumed": True,
                    "initiating_shortcut_consumed": shortcut_consumed,
                    "stopped_listener_fallback_without_duplicates": True,
                    "new_note_then_queued_typing": True,
                    "speech_audited_by_human": False,
                },
                indent=2,
            )
        )
        self.record(
            "Captured real Orca debug/event evidence; audible output and human screen-reader acceptance remain separate"
        )
        require(
            shortcut_consumed or self.args.allow_legacy_shortcut_leak,
            "Orca/libatspi legacy backend executed Insert+h but returned not-consumed; see orca-observation.json",
        )
        require(
            registry.poll() is None and app.poll() is None,
            "Application or accessibility registry exited unexpectedly",
        )
        self.ipc("msg", "window-close", self.window("notaker")["id"])
        require(
            app.wait(timeout=10) == 0,
            "Application did not close cleanly after accessibility actions",
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument(
        "--atspi", type=Path, required=True, help="at-spi2-core package prefix"
    )
    parser.add_argument("--orca", type=Path, required=True)
    parser.add_argument(
        "--allow-legacy-shortcut-leak",
        action="store_true",
        help="Record known Orca/libatspi initiating-shortcut leakage while testing remaining flows",
    )
    parser.add_argument(
        "--umbriel",
        default=shutil.which("umbriel") or "/run/current-system/sw/bin/umbriel",
    )
    args = parser.parse_args()
    args.notes = 0
    with tempfile.TemporaryDirectory(prefix="nta11y-") as runtime:
        os.chmod(runtime, 0o700)
        scenario = AccessibilityScenario(args, runtime)
        try:
            scenario.exercise()
        except Exception as error:
            (scenario.root / "failure.txt").write_text(traceback.format_exc())
            if isinstance(error, subprocess.CalledProcessError):
                (scenario.root / "failure-command.log").write_bytes(
                    (error.stdout or b"") + (error.stderr or b"")
                )
            raise
        finally:
            scenario.cleanup()
    print("Accessibility artifacts:", args.artifacts)


if __name__ == "__main__":
    main()
