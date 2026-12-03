#!/usr/bin/env python3
"""Isolated compositor interoperability checks; no live desktop socket is used.

Uses gui_smoke's private runtime/process cleanup. Stock niri runs nested inside
a private headless Weston; headless-capable forks can run directly. Umbriel supports real file DnD
and independent Foot clipboard exchange when the optional helpers are supplied.
"""

import argparse
import base64
import json
import math
import os
import re
import shutil
import stat
import tempfile
import traceback
from pathlib import Path

from gui_smoke import Scenario, require, wait_for


class DesktopScenario(Scenario):
    def start(self):
        if self.args.backend == "umbriel":
            super().start()
            config = self.root / "umbriel.toml"
            text = config.read_text().replace(
                "workspaces = 3", f"workspaces = 3\nscale = {self.args.scale}"
            )
            text += """\n[[window_rule]]\nmatch.app_id = "^notaker-transfer-source$"\ndefault_workspace = 1\ndefault_floating = true\ndefault_position = { x = 25, y = 25, anchor = "top_left" }\n"""
            config.write_text(text)
            self.ipc("msg", "config-reload")
            self.ipc("settle")
            return
        niri_help = self.run([self.args.niri, "msg", "--help"]).stdout
        nested = b"create-virtual-output" not in niri_help
        output = "winit" if nested else "HEADLESS-1"
        config = self.root / "niri.kdl"
        config.write_text(f"""output "{output}" {{ scale {self.args.scale}; }}
workspace "Notes"
workspace "Scratch"
window-rule {{ match app-id="^notaker$"; open-on-workspace "Notes"; }}
window-rule {{ match app-id="^notaker-scratch$"; open-on-workspace "Scratch"; open-floating true; }}
animations {{ off; }}
hotkey-overlay {{ skip-at-startup; }}
""")
        self.env["NIRI_DISABLE_SYSTEM_MANAGER_NOTIFY"] = "1"
        if nested:
            self.env.pop("NIRI_BACKEND", None)
            self.launch(
                [
                    "weston",
                    "--backend=headless",
                    "--renderer=gl",
                    "--socket=notaker-parent",
                    "--width=1600",
                    "--height=1000",
                    "--idle-time=0",
                    "--no-config",
                ],
                "parent-weston",
            )
            wait_for(
                "private Weston parent socket",
                lambda: (self.runtime / "notaker-parent").exists(),
            )
            self.env["WAYLAND_DISPLAY"] = "notaker-parent"
            self.env["WINIT_UNIX_BACKEND"] = "wayland"
        else:
            self.env["NIRI_BACKEND"] = "headless"
        self.run([self.args.niri, "validate", "-c", config])
        self.compositor = self.launch([self.args.niri, "-c", config], "compositor")

        def ready():
            require(
                self.compositor.poll() is None,
                "Private niri exited; inspect compositor.log",
            )
            paths = list(self.runtime.glob("niri*.sock"))
            return paths[0] if paths else None

        self.env["NIRI_SOCKET"] = str(wait_for("private niri IPC", ready))
        socket = wait_for(
            "private niri Wayland socket",
            lambda: next(
                (
                    p
                    for p in self.runtime.glob("wayland-*")
                    if stat.S_ISSOCK(p.stat().st_mode)
                ),
                None,
            ),
        )
        self.env["WAYLAND_DISPLAY"] = socket.name
        outputs = json.loads(self.niri("outputs"))
        if not nested and "HEADLESS-1" not in outputs:
            self.niri(
                "create-virtual-output",
                "--name",
                "HEADLESS-1",
                "--width",
                "1600",
                "--height",
                "1000",
            )
        self.launch(["wtype", "-s", "600000"], "keyboard")
        self.record(
            f"Started private {'nested stock' if nested else 'headless'} niri with named Notes and Scratch workspace rules"
        )

    def niri(self, *args):
        return self.run([self.args.niri, "msg", "--json", *args]).stdout.decode()

    def windows(self):
        if self.args.backend == "umbriel":
            return super().windows()
        workspaces = {
            w["id"]: w.get("name", str(w["id"]))
            for w in json.loads(self.niri("workspaces"))
        }
        windows = json.loads(self.niri("windows"))
        for window in windows:
            window["active"] = window.get("is_focused", False)
            window["workspace"] = workspaces.get(window.get("workspace_id"), "")
        return windows

    def focus(self, app_id):
        if self.args.backend == "umbriel":
            return super().focus(app_id)
        window = wait_for(app_id + " window", lambda: self.window(app_id))
        self.niri("action", "focus-window", "--id", window["id"])
        wait_for(
            "niri keyboard focus", lambda: (self.window(app_id) or {}).get("active")
        )
        return window

    def close(self, app_id):
        window = self.window(app_id)
        if self.args.backend == "umbriel":
            self.ipc("msg", "window-close", window["id"])
        else:
            self.niri("action", "close-window", "--id", window["id"])
        wait_for(app_id + " closed", lambda: self.window(app_id) is None)

    def screenshot(self, name):
        if self.args.backend == "umbriel":
            return super().screenshot(name)
        path = self.root / f"{name}.png"
        self.niri(
            "action", "screenshot-screen", "--path", path, "--show-pointer", "false"
        )
        wait_for(
            "niri screenshot", lambda: path.exists() and path.stat().st_size > 1000
        )
        return path

    def drag_file(self):
        original = self.root / "dragged file.txt"
        payload = b"Independent wl_data_device file drag, preserved byte-for-byte.\n"
        original.write_bytes(payload)
        offer = self.root / "drag-offer.txt"
        offer.write_text(original.as_uri() + "\r\n")
        source = self.launch(
            [self.args.drag_source, "text/uri-list", offer], "drag-source"
        )
        window = wait_for(
            "drag producer window", lambda: self.window("notaker-transfer-source")
        )
        target = self.window("notaker")
        # The pointer helper's absolute extent is in logical output coordinates.
        extent_x, extent_y = round(1280 / self.args.scale), round(720 / self.args.scale)
        x, y = (
            round(window["x"] + window["w"] / 2),
            round(window["y"] + window["h"] / 2),
        )
        tx, ty = (
            round(target["x"] + target["w"] * 0.75),
            round(target["y"] + target["h"] * 0.6),
        )
        self.run(
            [
                self.args.pointer_client,
                extent_x,
                extent_y,
                "move",
                x,
                y,
                "pause",
                "150",
                "press",
                "272",
                "pause",
                "150",
                "move",
                tx,
                ty,
                "pause",
                "250",
                "release",
                "272",
            ]
        )
        require(
            source.wait(timeout=10) == 0,
            "Independent drag source did not receive dnd_finished",
        )
        log = (self.root / "drag-source.log").read_text()
        require(
            "drop-performed" in log
            and "finished" in log
            and "accepted=text/uri-list" in log,
            "Missing negotiated drag lifecycle",
        )
        wait_for(
            "dropped attachment link saved",
            lambda: self.notes_containing("dragged file.txt"),
        )
        require(
            any(
                p.read_bytes() == payload
                for p in (self.library / "attachments").rglob("*.txt")
            ),
            "Dropped attachment bytes changed",
        )
        self.record(
            "Independent wl_data_device drag negotiated COPY, delivered a file URI, finished and saved original bytes"
        )
        self.focus("notaker")
        self.screenshot("03-file-drop")

    def terminal_clipboard(self):
        payload = "Foot clipboard café 日本語 — plain UTF-8.\n"
        encoded = base64.b64encode(payload.encode()).decode()
        ready, result = self.root / "foot-ready", self.root / "foot-pasted.txt"
        program = self.root / "terminal-peer.py"
        program.write_text(
            "import pathlib,sys,time\ninput()\n"
            + f"sys.stdout.write('\\x1b]52;c;{encoded}\\x07');sys.stdout.flush()\npathlib.Path({str(ready)!r}).write_text('ready')\n"
            + f"pathlib.Path({str(result)!r}).write_text(input()+'\\n')\ntime.sleep(30)\n"
        )
        peer = self.launch(
            [
                self.args.foot,
                "--app-id=notaker-clipboard-peer",
                "--",
                "python3",
                "-u",
                program,
            ],
            "foot",
        )
        self.focus("notaker-clipboard-peer")
        self.type_text("copy\n")
        wait_for("Foot OSC52 clipboard offer", ready.exists)
        self.focus("notaker")
        self.key("End", ctrl=True)
        self.key("v", ctrl=True)
        self.key("s", ctrl=True)
        wait_for(
            "Foot to NoTaker clipboard", lambda: self.notes_containing(payload.strip())
        )
        self.key("n", ctrl=True)
        self.type_text(payload.strip())
        self.key("a", ctrl=True)
        self.key("c", ctrl=True)
        self.focus("notaker-clipboard-peer")
        self.key("v", ctrl=True, shift=True)
        self.key("Return")
        wait_for("NoTaker to Foot clipboard", result.exists)
        require(
            result.read_text() == payload,
            "Terminal clipboard roundtrip changed Unicode text",
        )
        peer.terminate()
        peer.wait(timeout=5)
        self.focus("notaker")
        self.record(
            "Unicode clipboard exchange passed both directions with the independent Foot terminal"
        )

    def exercise(self):
        self.start()
        binary = self.args.binary.resolve()
        env = dict(self.env, WAYLAND_DEBUG="client")
        app = self.launch([binary, "--library", self.library], "app", env=env)
        main = self.focus("notaker")
        require(
            main["workspace"]
            == ("Notes" if self.args.backend == "niri" else "HEADLESS-1:1"),
            "Main workspace rule failed",
        )
        self.type_text("Desktop integration at fractional scale.\n")
        self.key("s", ctrl=True)
        wait_for(
            "native note save", lambda: self.notes_containing("Desktop integration")
        )
        self.screenshot("01-main-fractional")
        trace = (self.root / "app.log").read_text()
        require(
            re.search(
                r"preferred_scale\(" + str(round(self.args.scale * 120)) + r"\)", trace
            ),
            "Compositor did not send requested fractional scale",
        )
        destinations = re.findall(r"\.set_destination\((\d+), (\d+)\)", trace)
        require(destinations, "No fractional viewport destination was applied")
        logical = tuple(map(int, destinations[-1]))
        physical = tuple(math.ceil(value * self.args.scale) for value in logical)
        buffers = {
            tuple(map(int, pair))
            for pair in re.findall(
                r"\.create_buffer\(new id wl_buffer[#@]\d+, \d+, (\d+), (\d+),", trace
            )
        }
        require(
            physical in buffers,
            f"Expected a real {physical} pixel buffer for {logical} logical viewport",
        )
        (self.root / "fractional.json").write_text(
            json.dumps(
                {
                    "scale": self.args.scale,
                    "logical_size": logical,
                    "physical_buffer_size": physical,
                },
                indent=2,
            )
            + "\n"
        )
        self.record(
            f"Native window received fractional preferred_scale={round(self.args.scale * 120)} and saved typed content"
        )
        if self.args.backend == "umbriel" and self.args.drag_source:
            self.drag_file()
        if self.args.backend == "umbriel" and self.args.foot:
            self.terminal_clipboard()
        self.run([binary, "--library", self.library, "--scratch"])
        scratch = self.focus("notaker-scratch")
        require(
            scratch["workspace"]
            == ("Scratch" if self.args.backend == "niri" else "HEADLESS-1:2"),
            "Scratch workspace rule failed",
        )
        require(
            main.get("pid") == scratch.get("pid") == app.pid,
            "Hot scratch is not the same writer process",
        )
        self.type_text("Independent scratch workspace and saved content.")
        self.key("s", ctrl=True)
        wait_for(
            "scratch save",
            lambda: self.notes_containing("Independent scratch workspace"),
        )
        self.screenshot("02-scratch-fractional")
        (self.root / "windows.json").write_text(json.dumps(self.windows(), indent=2))
        self.close("notaker-scratch")
        self.close("notaker")
        require(app.wait(timeout=10) == 0, "First application exit failed")
        cold = self.launch(
            [binary, "--library", self.library, "--scratch"], "app-cold", env=env
        )
        window = self.focus("notaker-scratch")
        require(
            window["workspace"] == scratch["workspace"],
            "Cold scratch workspace rule changed",
        )
        self.copied_text(b"Independent scratch workspace and saved content.")
        self.close("notaker-scratch")
        require(cold.wait(timeout=10) == 0, "Cold scratch exit failed")
        self.record(
            "Hot/cold scratch app ID, named workspace routing and preserved content passed"
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build/notaker"))
    parser.add_argument("--backend", choices=["umbriel", "niri"], default="umbriel")
    parser.add_argument(
        "--umbriel",
        default=shutil.which("umbriel") or "/run/current-system/sw/bin/umbriel",
    )
    parser.add_argument("--niri", default=shutil.which("niri"))
    parser.add_argument("--scale", type=float, choices=[1.0, 1.25, 1.5], default=1.25)
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--drag-source", type=Path)
    parser.add_argument("--pointer-client", type=Path)
    parser.add_argument("--foot", type=Path)
    args = parser.parse_args()
    args.notes = 0
    require(
        args.backend != "niri" or args.niri, "Pass a headless-capable --niri executable"
    )
    require(
        not args.drag_source or args.pointer_client,
        "Drag testing requires --pointer-client",
    )
    with tempfile.TemporaryDirectory(prefix="ntdesktop-") as runtime:
        os.chmod(runtime, 0o700)
        scenario = DesktopScenario(args, runtime)
        try:
            scenario.exercise()
        except Exception:
            (scenario.root / "failure.txt").write_text(traceback.format_exc())
            try:
                scenario.screenshot("99-failure")
            except (OSError, RuntimeError) as error:
                print("Failure screenshot:", error)
            raise
        finally:
            scenario.cleanup()
    print("Desktop artifacts:", args.artifacts)


if __name__ == "__main__":
    main()
