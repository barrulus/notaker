#!/usr/bin/env python3
"""Exercise NoTaker in its own headless Umbriel session; never uses the user's display.

Run from the Nix development shell:
    python3 tests/gui_smoke.py --binary build/notaker --artifacts /tmp/notaker-gui
Requires umbriel, wtype, grim, wl-copy, wl-paste and clang-format in PATH. All compositor,
application and clipboard subprocesses are isolated and cleaned up on failure.
"""

import argparse
import json
import os
import shutil
import signal
import struct
import subprocess
import tempfile
import time
import traceback
import zlib
from pathlib import Path


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def wait_for(description, check, timeout=10):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            value = check()
            if value:
                return value
        except (OSError, subprocess.SubprocessError, json.JSONDecodeError) as error:
            last = error
        time.sleep(0.05)
    raise RuntimeError(
        f"Timed out waiting for {description}" + (f": {last}" if last else "")
    )


def png_fixture():
    width, height = 96, 64
    pixels = b"".join(
        b"\0" + b"".join(bytes((35 + x * 2, 80 + y * 2, 155)) for x in range(width))
        for y in range(height)
    )

    def chunk(kind, data):
        return (
            struct.pack(">I", len(data))
            + kind
            + data
            + struct.pack(">I", zlib.crc32(kind + data))
        )

    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(pixels))
        + chunk(b"IEND", b"")
    )


class Scenario:
    # Legacy workflows exercise Markdown source explicitly. Scenarios that test
    # the product's live-edit default override this with None.
    initial_editor_mode = "source"

    def __init__(self, args, runtime):
        self.args = args
        self.root = args.artifacts.resolve()
        self.root.mkdir(parents=True, exist_ok=True)
        self.library = self.root / "library"
        require(
            not self.library.exists(),
            "Use a fresh artifacts directory: test library already exists",
        )
        self.env = dict(os.environ)
        for key in (
            "WAYLAND_DISPLAY",
            "DISPLAY",
            "UMBRIEL_SOCKET",
            "DBUS_SESSION_BUS_ADDRESS",
            "DBUS_STARTER_ADDRESS",
            "DBUS_STARTER_BUS_TYPE",
            "XDG_ACTIVATION_TOKEN",
            "SWAYSOCK",
            "NIRI_SOCKET",
            "HYPRLAND_INSTANCE_SIGNATURE",
        ):
            self.env.pop(key, None)
        self.env.update(
            XDG_RUNTIME_DIR=runtime,
            WLR_BACKENDS="headless",
            WLR_RENDERER="pixman",
            WLR_RENDERER_FORCE_SOFTWARE="1",
            WLR_RENDERER_ALLOW_SOFTWARE="1",
            WLR_HEADLESS_OUTPUTS="1",
            WLR_LIBINPUT_NO_DEVICES="1",
            LIBGL_ALWAYS_SOFTWARE="1",
            UMBRIEL_CONFIG_WATCH="0",
            DBUS_SYSTEM_BUS_ADDRESS=f"unix:path={runtime}/no-system-bus",
            DBUS_SESSION_BUS_ADDRESS=f"unix:path={runtime}/no-session-bus",
        )
        for variable, directory in (
            ("XDG_CONFIG_HOME", "config"),
            ("XDG_CACHE_HOME", "cache"),
            ("XDG_DATA_HOME", "data"),
            ("XDG_STATE_HOME", "state"),
        ):
            path = self.root / directory
            path.mkdir(exist_ok=True)
            self.env[variable] = str(path)
        self.processes = []
        self.logs = []
        self.steps = []
        self.metrics = {}
        self.runtime = Path(runtime)
        self.compositor = None
        self.initialized_windows = set()

    def record(self, message):
        print(message, flush=True)
        self.steps.append(message)
        (self.root / "steps.json").write_text(json.dumps(self.steps, indent=2) + "\n")

    def launch(self, argv, name, env=None, stdin=None):
        log = (self.root / f"{name}.log").open("w")
        self.logs.append(log)
        process = subprocess.Popen(
            [str(x) for x in argv],
            env=env or self.env,
            stdout=log,
            stderr=log,
            stdin=stdin,
            start_new_session=True,
        )
        self.processes.append(process)
        return process

    def run(self, argv, **kwargs):
        return subprocess.run(
            [str(x) for x in argv],
            env=self.env,
            check=True,
            capture_output=True,
            timeout=10,
            **kwargs,
        )

    def ipc(self, *args):
        return self.run([self.args.umbriel, *args]).stdout.decode()

    def windows(self):
        return json.loads(self.ipc("windows", "--json"))

    def window(self, app_id):
        found = [w for w in self.windows() if w.get("app_id") == app_id]
        return found[0] if len(found) == 1 else None

    def focus(self, app_id):
        window = wait_for(app_id + " window", lambda: self.window(app_id))
        self.ipc("msg", "window-focus", window["id"])
        wait_for(
            app_id + " keyboard focus",
            lambda: (self.window(app_id) or {}).get("active"),
        )
        identity = (window.get("pid"), window["id"])
        if identity not in self.initialized_windows:
            self.initialized_windows.add(identity)
            if self.initial_editor_mode == "source" and app_id in ("notaker", "notaker-scratch"):
                self.key("p", ctrl=True)
        return window

    def type_text(self, text):
        self.run(["wtype", "-s", "100", text])

    def copied_text(self, expected):
        self.clipboard(
            "text/plain", b"NoTaker clipboard readiness probe", "clipboard-probe"
        )

        def read():
            self.key("a", ctrl=True)
            self.key("c", ctrl=True)
            content = self.run(["wl-paste", "--no-newline"]).stdout
            return content if expected in content else None

        return wait_for(
            "editor clipboard containing " + repr(expected),
            read,
            timeout=60 if self.args.notes else 10,
        )

    def key(self, name, ctrl=False, shift=False, alt=False):
        args = ["wtype", "-s", "100"]
        if ctrl:
            args += ["-M", "ctrl"]
        if shift:
            args += ["-M", "shift"]
        if alt:
            args += ["-M", "alt"]
        args += ["-k", name]
        if alt:
            args += ["-m", "alt"]
        if shift:
            args += ["-m", "shift"]
        if ctrl:
            args += ["-m", "ctrl"]
        self.run(args)

    def notes_containing(self, text):
        return [
            p for p in self.library.glob("Journal/**/*.md") if text in p.read_text()
        ]

    def screenshot(self, name):
        # settle is compositor-specific and available in Umbriel's installed harness build.
        self.ipc("settle")
        path = self.root / f"{name}.png"
        self.run(["grim", path])
        require(path.stat().st_size > 1000, "Empty screenshot: " + str(path))
        return path

    def measure_idle(self, process, name):
        def sample():
            stat = (
                Path(f"/proc/{process.pid}/stat").read_text().rsplit(") ", 1)[1].split()
            )
            status = {}
            for line in Path(f"/proc/{process.pid}/status").read_text().splitlines():
                key, _, value = line.partition(":")
                if key in ("VmRSS", "VmHWM"):
                    status[key + "_KiB"] = int(value.split()[0])
            return int(stat[11]) + int(stat[12]), status

        time.sleep(3)
        ticks, _ = sample()
        started = time.monotonic()
        time.sleep(2)
        after, status = sample()
        elapsed = time.monotonic() - started
        status.update(
            settle_seconds=3,
            idle_seconds=elapsed,
            idle_cpu_seconds=(after - ticks) / os.sysconf("SC_CLK_TCK"),
        )
        self.metrics[name] = status
        self.metrics["environment"] = (
            f"Headless Umbriel; llvmpipe software rendering; {self.args.notes} preexisting fixture notes; process-only RSS/CPU"
        )
        (self.root / "metrics.json").write_text(
            json.dumps(self.metrics, indent=2) + "\n"
        )

    def click_apply(self):
        window = self.window("notaker")
        require(window is not None, "Main window disappeared before Apply")
        png = (self.root / "07-formatter-preview.png").read_bytes()
        output_width, output_height = struct.unpack(">II", png[16:24])
        panel_height = min(230, window["h"] * 0.35)
        x = round(window["x"] + window["w"] - 103)
        y = round(window["y"] + window["h"] - 32 - panel_height + 19)
        self.run(
            [
                self.args.pointer_client,
                output_width,
                output_height,
                "move",
                x,
                y,
                "click",
                272,
            ]
        )

    def clipboard(self, mime, data, name):
        process = self.launch(
            ["wl-copy", "--foreground", "--type", mime], name, stdin=subprocess.PIPE
        )
        process.stdin.write(data)
        process.stdin.close()
        wait_for(
            mime + " clipboard ownership",
            lambda: mime in self.run(["wl-paste", "--list-types"]).stdout.decode(),
        )
        return process

    def start(self):
        config = self.root / "umbriel.toml"
        config.write_text("""[general]
xwayland = false
show_cheatsheet = false
autostart = []

[animation]
enabled = false

[output."HEADLESS-1"]
workspaces = 3

[[window_rule]]
match.app_id = "^notaker$"
default_workspace = 1

[[window_rule]]
match.app_id = "^notaker-scratch$"
default_workspace = 2
default_floating = true
""")
        self.run([self.args.umbriel, "config", "validate", "-c", config])
        self.compositor = self.launch([self.args.umbriel, "-c", config], "compositor")

        def ready():
            if self.compositor.poll() is not None:
                raise RuntimeError("Isolated compositor exited; see compositor.log")
            paths = list(self.runtime.glob("umbriel-wayland-*.sock"))
            return paths[0] if paths else None

        socket = wait_for("isolated compositor IPC", ready)
        self.env["UMBRIEL_SOCKET"] = str(socket)
        self.env["WAYLAND_DISPLAY"] = socket.name.removeprefix("umbriel-").removesuffix(
            ".sock"
        )
        # Keep keyboard capability alive between wtype invocations.
        self.launch(["wtype", "-s", "600000"], "keyboard")
        self.record(
            "Started isolated headless Umbriel with main workspace 1 and scratch workspace 2 rules"
        )

    def exercise(self):
        if self.args.notes:
            notebook = self.library / "Notebooks/Fixture Library"
            notebook.mkdir(parents=True)
            byte_count = 0
            for index in range(self.args.notes):
                body = (
                    f"# Fixture note {index:05d}\n\n"
                    "An ordinary Markdown document for background discovery and search.\n\n"
                    "This note contains a project decision, a journal reference, and a searchable phrase.\n"
                    "The source remains readable in any text editor, without a special database.\n\n"
                    "```cpp\nint square(int value) { return value * value; }\n```\n\n"
                    "- Review the implementation\n- Record the result\n- Keep the original files portable\n"
                )
                (notebook / f"note-{index:05d}.md").write_text(body)
                byte_count += len(body.encode())
            self.metrics["fixture_notes"] = self.args.notes
            self.metrics["fixture_source_bytes"] = byte_count
            self.record(
                f"Created {self.args.notes} ordinary Markdown fixture notes ({byte_count} bytes)"
            )
        self.start()
        binary = self.args.binary.resolve()
        launched = time.monotonic()
        main = self.launch([binary, "--library", self.library], "app-main")
        main_window = self.focus("notaker")
        self.metrics["first_window_observed_ms"] = (time.monotonic() - launched) * 1000
        require(
            main_window["workspace"].endswith(":1"),
            "Main window did not follow workspace 1 rule",
        )
        require(
            main_window.get("pid") == main.pid,
            "Main compositor PID does not match launched process",
        )
        self.type_text("Main journal from the GUI smoke test.")
        self.key("s", ctrl=True)
        save_started = time.monotonic()
        self.screenshot("00-main-save-pending")
        copy_started = time.monotonic()
        self.copied_text(b"Main journal from the GUI smoke test.")
        self.metrics["early_editor_copy_roundtrip_ms"] = (
            time.monotonic() - copy_started
        ) * 1000
        self.key("End", ctrl=True)
        (self.root / "metrics.json").write_text(
            json.dumps(self.metrics, indent=2) + "\n"
        )
        main_note = wait_for(
            "main journal save",
            lambda: self.notes_containing("Main journal from the GUI smoke test."),
            timeout=60 if self.args.notes else 10,
        )[0]
        self.metrics["first_save_observed_ms"] = (
            time.monotonic() - save_started
        ) * 1000
        self.screenshot("01-main-journal")
        self.measure_idle(main, "main_after_first_save")
        self.record(
            "Main window uses notaker, follows workspace 1, and saves typed journal text"
        )

        hot_started = time.monotonic()
        self.run([binary, "--library", self.library, "--scratch"])
        scratch = self.focus("notaker-scratch")
        self.metrics["hot_scratch_window_observed_ms"] = (
            time.monotonic() - hot_started
        ) * 1000
        require(
            scratch["workspace"].endswith(":2"),
            "Scratch did not follow workspace 2 rule",
        )
        require(
            scratch.get("pid") == main.pid,
            "Hot scratch launch spawned a second writer process",
        )
        require(
            self.window("notaker")["workspace"] == main_window["workspace"],
            "Scratch launch moved the main window",
        )
        self.type_text(
            "Scratch entry retained after restart.\n\n# Capture\nText, code and images.\n"
        )
        self.key("s", ctrl=True)
        scratch_note = wait_for(
            "scratch journal save",
            lambda: self.notes_containing("Scratch entry retained after restart."),
        )[0]
        require(scratch_note != main_note, "Scratch overwrote the main journal entry")
        self.key("a", ctrl=True)
        self.key("c", ctrl=True)
        copied = self.copied_text(b"Scratch entry retained after restart.")
        require(
            b"Scratch entry retained after restart." in copied,
            "Copy did not expose selected text",
        )
        self.key("End", ctrl=True)
        self.clipboard("text/plain", b"\nPasted text is portable.\n", "clipboard-text")
        self.key("v", ctrl=True)
        self.key("s", ctrl=True)
        wait_for(
            "text paste save",
            lambda: "Pasted text is portable." in scratch_note.read_text(),
        )
        self.record(
            "Hot scratch shares the main PID, follows workspace 2, and supports text copy/paste"
        )

        png = png_fixture()
        (self.root / "clipboard-fixture.png").write_bytes(png)
        self.clipboard("image/png", png, "clipboard-image")
        self.key("v", ctrl=True)
        wait_for(
            "image paste Markdown link",
            lambda: "![Pasted image]" in scratch_note.read_text(),
        )
        self.key("s", ctrl=True)
        attachments = list((self.library / "attachments").rglob("*.png"))
        require(
            any(p.read_bytes() == png for p in attachments),
            "Pasted PNG bytes were not preserved",
        )
        self.screenshot("02-scratch-source")
        self.key("p", ctrl=True)
        # Wait for asynchronous image loading to replace its loading label.
        time.sleep(0.5)
        self.screenshot("03-scratch-preview")
        self.record(
            "PNG paste writes an ordinary attachment and Markdown image link; preview screenshot captured"
        )

        self.key("p", ctrl=True)
        self.key("End", ctrl=True)
        fixture = self.root / "portable-example.txt"
        file_bytes = b"A regular file pasted through text/uri-list.\n"
        fixture.write_bytes(file_bytes)
        self.clipboard(
            "text/uri-list", (fixture.as_uri() + "\r\n").encode(), "clipboard-file"
        )
        self.key("v", ctrl=True)
        wait_for(
            "file paste Markdown link",
            lambda: "[portable-example.txt]" in scratch_note.read_text(),
        )
        require(
            any(
                p.read_bytes() == file_bytes
                for p in (self.library / "attachments").rglob("*.txt")
            ),
            "Pasted local file bytes were not preserved",
        )
        self.key("t", ctrl=True)
        wait_for(
            "light theme setting",
            lambda: json.loads((self.library / ".notaker/ui.json").read_text()).get(
                "light"
            ),
        )
        self.screenshot("03b-scratch-light")
        self.key("t", ctrl=True)
        self.record(
            "File URI paste preserves the source bytes and theme switching persists its setting"
        )

        self.ipc("msg", "window-close", scratch["id"])
        wait_for("scratch close", lambda: self.window("notaker-scratch") is None)
        self.run([binary, "--library", self.library, "--scratch"])
        reopened = self.focus("notaker-scratch")
        require(
            reopened.get("pid") == main.pid, "Reopening scratch changed the writer PID"
        )
        self.key("a", ctrl=True)
        self.key("c", ctrl=True)
        reopened_text = self.copied_text(b"Scratch entry retained after restart.")
        require(
            b"Scratch entry retained after restart." in reopened_text
            and b"Pasted text is portable." in reopened_text,
            "Scratch close/reopen did not restore saved content",
        )
        self.record(
            "Closing and reopening scratch preserves its journal entry and stable app ID"
        )

        self.ipc("msg", "window-close", reopened["id"])
        self.ipc("msg", "window-close", self.window("notaker")["id"])
        require(
            main.wait(timeout=10) == 0, "Main process did not exit cleanly after saves"
        )
        wait_for("all original windows closed", lambda: not self.windows())
        cold_started = time.monotonic()
        cold = self.launch(
            [binary, "--library", self.library, "--scratch"], "app-cold-scratch"
        )
        cold_window = self.focus("notaker-scratch")
        self.metrics["cold_scratch_window_observed_ms"] = (
            time.monotonic() - cold_started
        ) * 1000
        require(
            cold_window.get("pid") == cold.pid
            and cold_window["workspace"].endswith(":2"),
            "Cold scratch identity/workspace incorrect",
        )
        self.key("a", ctrl=True)
        self.key("c", ctrl=True)
        require(
            b"Scratch entry retained after restart."
            in self.copied_text(b"Scratch entry retained after restart."),
            "Cold scratch did not resume the saved journal entry",
        )
        self.metrics["cold_scratch_content_observed_ms"] = (
            time.monotonic() - cold_started
        ) * 1000
        self.screenshot("04-cold-scratch")
        self.run([binary, "--library", self.library])
        final_main = self.focus("notaker")
        require(
            final_main.get("pid") == cold.pid,
            "Main launch did not join the scratch process",
        )
        require(
            final_main["workspace"].endswith(":1"), "Main reopened on wrong workspace"
        )
        self.screenshot("05-main-with-scratch")
        (self.root / "windows.json").write_text(
            json.dumps(self.windows(), indent=2) + "\n"
        )
        self.record(
            "Cold scratch resumes content; opening main joins its process with a distinct workspace rule"
        )

        self.key("n", ctrl=True, shift=True)
        self.type_text("Smoke Notebook")
        self.key("Return")
        notebook = self.library / "Notebooks/Smoke Notebook"
        wait_for("new notebook directory", notebook.is_dir)
        self.type_text("# A tabbed notebook\n\nA portable Markdown entry.\n")
        self.key("s", ctrl=True)
        wait_for(
            "notebook Markdown save",
            lambda: any(
                "A portable Markdown entry." in p.read_text()
                for p in notebook.glob("*.md")
            ),
        )
        notebook_count = 1 + sum(
            p.is_dir() for p in (self.library / "Notebooks").iterdir()
        )
        for _ in range(notebook_count):
            self.key("Tab", ctrl=True)
        self.key("a", ctrl=True)
        self.key("c", ctrl=True)
        self.copied_text(b"A portable Markdown entry.")
        self.key("n", ctrl=True, alt=True)
        self.type_text("smoke.cpp")
        self.key("Return")
        source_file = notebook / "smoke.cpp"
        wait_for("ordinary source file", source_file.is_file)
        self.type_text("int main(){return 0;}\n")
        self.key("s", ctrl=True)
        wait_for(
            "source code save",
            lambda: source_file.read_text() == "int main(){return 0;}\n",
        )
        self.screenshot("06-notebook-source")
        tools_path = self.library / ".notaker/tools.json"
        tools_config = json.loads(tools_path.read_text()) if tools_path.exists() else {}
        tools_config.setdefault("adapters", {})["cpp"] = shutil.which("clang-format")
        tools_path.write_text(json.dumps(tools_config))
        self.key("F6")
        time.sleep(1)
        self.screenshot("07-formatter-preview")
        if self.args.pointer_client:
            self.click_apply()
        else:
            self.key("Return", ctrl=True)
        wait_for(
            "reviewed formatter changes saved",
            lambda: source_file.read_text() == "int main() { return 0; }\n",
        )
        self.screenshot("08-formatter-applied")
        self.key("z", ctrl=True)
        self.key("s", ctrl=True)
        wait_for(
            "formatter undo saved",
            lambda: source_file.read_text() == "int main(){return 0;}\n",
        )
        self.key("z", ctrl=True, shift=True)
        self.key("s", ctrl=True)
        wait_for(
            "formatter redo saved",
            lambda: source_file.read_text() == "int main() { return 0; }\n",
        )
        self.record(
            "Reviewed formatter result applies, saves, and supports one-step undo and redo"
        )
        self.measure_idle(cold, "main_and_scratch_after_edits")
        if self.args.lsp_preview:
            self.clipboard(
                "text/plain",
                b"int main() { return missing_symbol; }\n",
                "clipboard-diagnostic",
            )
            self.key("a", ctrl=True)
            self.key("v", ctrl=True)
            self.key("s", ctrl=True)
            wait_for(
                "diagnostic fixture save",
                lambda: "missing_symbol" in source_file.read_text(),
            )
            self.key("F5", ctrl=True)
            time.sleep(2)
            self.screenshot("09-language-server-diagnostics")
            self.key("Escape")
            self.key("z", ctrl=True)
            self.key("s", ctrl=True)
            wait_for(
                "diagnostic fixture undo",
                lambda: source_file.read_text() == "int main() { return 0; }\n",
            )
            self.record(
                "Captured language-server diagnostic panel for visual inspection and restored valid source"
            )
        self.record(
            "Notebook creation and tab switching preserve Markdown; C++ source saves as an ordinary .cpp file"
        )
        self.ipc("msg", "window-close", cold_window["id"])
        self.ipc("msg", "window-close", final_main["id"])
        require(cold.wait(timeout=10) == 0, "Cold scratch process did not exit cleanly")
        require(
            main_note.exists() and scratch_note.exists(),
            "Journal files disappeared after exit",
        )
        revisions = [
            json.loads(p.read_text())
            for p in (self.library / ".notaker/history").rglob("*.revision.json")
        ]
        scratch_revisions = [
            r
            for r in revisions
            if r.get("source_path") == scratch_note.relative_to(self.library).as_posix()
        ]
        require(
            len(scratch_revisions) >= 3
            and all(
                r.get("timestamp") and r.get("content_hash") for r in scratch_revisions
            ),
            "Scratch edits lack timestamped revision history",
        )
        self.record(
            f"Scratch has {len(scratch_revisions)} timestamped, content-hashed revisions"
        )
        self.record(
            "GUI smoke passed: distinct IDs, workspace rules, shared process, journal persistence, clipboard and restart"
        )

    def cleanup(self):
        for process in reversed(self.processes):
            if process.poll() is None:
                try:
                    os.killpg(process.pid, signal.SIGTERM)
                    process.wait(timeout=2)
                except (ProcessLookupError, subprocess.TimeoutExpired):
                    try:
                        os.killpg(process.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    process.wait(timeout=2)
        for log in self.logs:
            log.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build/notaker"))
    parser.add_argument(
        "--notes",
        type=int,
        default=0,
        help="Seed this many ordinary Markdown notes before launch (for example, 10000)",
    )
    parser.add_argument(
        "--umbriel",
        default=shutil.which("umbriel") or "/run/current-system/sw/bin/umbriel",
    )
    parser.add_argument(
        "--artifacts", type=Path, default=Path(tempfile.mkdtemp(prefix="notaker-gui-"))
    )
    parser.add_argument(
        "--pointer-client",
        type=Path,
        help="Optional Umbriel harness pointer-client executable; enables Apply click verification",
    )
    parser.add_argument(
        "--lsp-preview",
        action="store_true",
        help="Capture visible clangd diagnostics for an invalid C++ fixture",
    )
    args = parser.parse_args()
    require(args.binary.is_file(), "Build the NoTaker executable first")
    require(0 <= args.notes <= 100000, "--notes must be between 0 and 100000")
    if args.pointer_client:
        require(args.pointer_client.is_file(), "Pointer client does not exist")
    if args.lsp_preview:
        require(shutil.which("clangd"), "--lsp-preview requires clangd")
    for program in (
        args.umbriel,
        "wtype",
        "grim",
        "wl-copy",
        "wl-paste",
        "clang-format",
    ):
        require(shutil.which(program), "Required test program missing: " + program)
    with tempfile.TemporaryDirectory(prefix="ntgui-") as runtime:
        os.chmod(runtime, 0o700)
        scenario = Scenario(args, runtime)
        try:
            scenario.exercise()
        except Exception:
            (scenario.root / "failure.txt").write_text(traceback.format_exc())
            try:
                scenario.screenshot("99-failure")
                (scenario.root / "failure-windows.json").write_text(
                    json.dumps(scenario.windows(), indent=2) + "\n"
                )
            except (
                OSError,
                subprocess.SubprocessError,
                RuntimeError,
                ValueError,
            ) as error:
                print("Failure screenshot unavailable:", error, flush=True)
            print("Failure artifacts:", scenario.root, flush=True)
            raise
        finally:
            scenario.cleanup()
    print("Artifacts:", args.artifacts.resolve())


if __name__ == "__main__":
    main()
