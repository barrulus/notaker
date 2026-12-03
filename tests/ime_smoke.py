#!/usr/bin/env python3
"""Run real IBus/libpinyin through Wayland input-method-v2 and text-input-v3."""

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import tempfile
import time
import traceback
import xml.etree.ElementTree as ET
from pathlib import Path

from accessibility_smoke import AccessibilityScenario
from gui_smoke import require, wait_for
from wayland_keyboard import PhysicalKeyboard


class ImeScenario(AccessibilityScenario):
    def select_engine(self, name):
        # The CLI also runs X11 setxkbmap by default, which returns failure on
        # this Wayland-only desktop even when SetGlobalEngine succeeds. Check
        # the actual bus engine and record the auxiliary CLI result explicitly.
        result = subprocess.run(
            [self.args.ibus / "bin/ibus", "engine", name],
            env=self.env,
            capture_output=True,
            timeout=10,
            check=False,
        )
        with (self.root / "engine-switches.log").open("ab") as log:
            log.write(f"{name}: CLI status {result.returncode}\n".encode())
            log.write(result.stdout + result.stderr)
        require(
            self.run([self.args.ibus / "bin/ibus", "engine"]).stdout.strip()
            == name.encode(),
            "Requested IBus engine did not activate: " + name,
        )

    def exercise(self):
        self.start()
        session = self.bus("session")
        self.env.update(
            DBUS_SESSION_BUS_ADDRESS=session,
            IBUS_ADDRESS=f"unix:path={self.runtime}/ibus.sock",
            GSETTINGS_BACKEND="memory",
            DCONF_PROFILE="/dev/null",
            GTK_IM_MODULE="ibus",
            QT_IM_MODULE="ibus",
            XMODIFIERS="@im=ibus",
        )
        daemon = self.launch(
            [
                self.args.ibus / "bin/ibus-daemon",
                "--single",
                "--panel=disable",
                "--config=disable",
                "--emoji-extension=disable",
                "--cache=none",
                "--desktop=umbriel",
                "--address=" + self.env["IBUS_ADDRESS"],
            ],
            "ibus-daemon",
        )
        wait_for("private IBus socket", lambda: (self.runtime / "ibus.sock").exists())
        self.launch([self.args.ibus / "libexec/ibus-portal"], "ibus-portal")
        engines = wait_for(
            "IBus engines",
            lambda: self.run([self.args.ibus / "bin/ibus", "list-engine"]).stdout,
        )
        (self.root / "ibus-engines.txt").write_bytes(engines)
        require(b"libpinyin" in engines, "IBus package has no libpinyin engine")
        config = self.launch([self.args.ibus / "libexec/ibus-dconf"], "ibus-config")
        binary = self.args.binary.resolve()
        app = self.launch(
            [binary, "--library", self.library],
            "app",
            env=dict(self.env, WAYLAND_DEBUG="client"),
        )
        self.focus("notaker")
        self.type_text("IME: ")
        self.key("s", ctrl=True)
        note = wait_for("initial journal", lambda: self.notes_containing("IME: "))[0]
        physical = PhysicalKeyboard(self.env)
        # Make this keyboard the active seat keyboard before IBus grabs its first map.
        physical.press(42)  # Harmless Shift press/release; no engine is active yet.
        bridge = self.launch(
            [self.args.ibus / "libexec/ibus-wayland"],
            "ibus-wayland",
            env=dict(self.env, WAYLAND_DEBUG="client"),
        )
        require(
            config.poll() is None,
            "IBus configuration component exited; inspect ibus-config.log",
        )
        component = ET.parse(self.args.ibus / "share/ibus/component/libpinyin.xml")
        engine_command = shlex.split(component.findtext("exec"))
        ibus_version = (
            self.run([self.args.ibus / "bin/ibus", "version"]).stdout.decode().strip()
        )
        engine_metadata = ET.fromstring(self.run([engine_command[0], "--xml"]).stdout)
        pinyin_version = engine_metadata.findtext("engine[name='libpinyin']/version")
        require(bool(pinyin_version), "libpinyin engine did not report its version")
        engine = self.launch(engine_command, "libpinyin-engine")
        self.select_engine("libpinyin")
        physical.type("nihao")

        def preedit():
            return re.search(
                r'\.preedit_string\("([^\"]+)"',
                (self.root / "app.log").read_text(errors="replace"),
            )

        wait_for("real libpinyin preedit at application", preedit)
        # Let the autosave interval elapse: composition must never become durable text.
        time.sleep(1.0)
        require(
            "nihao" not in note.read_text() and "你好" not in note.read_text(),
            "Uncommitted IME preedit leaked into stored document",
        )
        self.screenshot("01-pinyin-preedit")
        physical.type(" ")
        physical.press(31, modifiers=4)
        wait_for("Chinese engine commit saved", lambda: "你好" in note.read_text())
        trace = (self.root / "app.log").read_text(errors="replace")
        require(
            'commit_string("你好")' in trace,
            "Saved Chinese text was not received as a text-input-v3 commit",
        )
        self.screenshot("02-pinyin-committed")
        self.record(
            "Real IBus/libpinyin preedit stayed outside document; candidate selection committed and saved 你好"
        )
        self.select_engine("xkb:us::eng")
        physical.type(" plain")
        physical.press(31, modifiers=4)
        wait_for(
            "keyboard restored after engine switch",
            lambda: "你好 plain" in note.read_text(),
        )
        self.run([binary, "--library", self.library, "--scratch"])
        self.focus("notaker-scratch")
        physical.upload()
        self.select_engine("libpinyin")
        physical.type("nihao")
        physical.type(" ")
        physical.press(31, modifiers=4)
        wait_for(
            "scratch Chinese commit", lambda: len(self.notes_containing("你好")) == 2
        )
        self.screenshot("03-scratch-pinyin")
        require(
            daemon.poll() is None
            and bridge.poll() is None
            and app.poll() is None
            and engine.poll() is None,
            "IME/application process exited",
        )
        self.record(
            "Real CJK input follows scratch focus; switching back to the US keyboard restores ordinary typing"
        )
        physical.close()
        self.ipc("msg", "window-close", self.window("notaker-scratch")["id"])
        self.ipc("msg", "window-close", self.window("notaker")["id"])
        require(
            app.wait(timeout=10) == 0, "Application failed clean exit after IME use"
        )

        (self.root / "ime.json").write_text(
            json.dumps(
                {
                    "versions": {"ibus": ibus_version, "libpinyin": pinyin_version},
                    "protocols": ["input-method-v2", "text-input-v3"],
                    "preedit_not_saved": True,
                    "preedit_hold_seconds": 1.0,
                    "main_commit": True,
                    "scratch_commit": True,
                    "committed_text": "你好",
                    "keyboard_restored": True,
                    "clean_exit": True,
                },
                ensure_ascii=False,
                indent=2,
            )
            + "\n"
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument(
        "--ibus",
        type=Path,
        required=True,
        help="ibus-with-plugins prefix containing libpinyin",
    )
    parser.add_argument(
        "--umbriel",
        default=shutil.which("umbriel") or "/run/current-system/sw/bin/umbriel",
    )
    args = parser.parse_args()
    args.notes = 0
    with tempfile.TemporaryDirectory(prefix="ntime-") as runtime:
        os.chmod(runtime, 0o700)
        scenario = ImeScenario(args, runtime)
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
    print("Real IME artifacts:", args.artifacts)


if __name__ == "__main__":
    main()
