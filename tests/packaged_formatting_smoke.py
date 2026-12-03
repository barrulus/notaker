#!/usr/bin/env python3
"""Run the complete GUI formatting workflow with an empty caller PATH for the app.

The packaged wrapper must provide every bundled formatter. Desktop/test helper
processes retain the development shell PATH; only the application is isolated.
"""

import argparse
import json
import shutil
import subprocess
from pathlib import Path

import formatting_smoke
from gui_smoke import Scenario, require, wait_for

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--binary", type=Path, required=True)
parser.add_argument("--artifacts", type=Path, required=True)
parser.add_argument("--pointer-client", type=Path, required=True)
parser.add_argument("--formatter-test", type=Path, required=True)
parser.add_argument("--umbriel", default=shutil.which("umbriel"))
args = parser.parse_args()
binary = args.binary.resolve()
formatter_test = args.formatter_test.resolve()
require(formatter_test.is_file(), "Formatter test executable is missing")
original_launch = Scenario.launch
observations = []
formatters = (
    "biome",
    "rustfmt",
    "zig",
    "nixfmt",
    "shfmt",
    "stylua",
    "ruff",
    "clang-format",
)


def isolated_launch(self, argv, name, env=None, stdin=None):
    packaged_app = Path(argv[0]).resolve() == binary
    if packaged_app:
        empty = self.root / "empty-caller-path"
        empty.mkdir(exist_ok=True)
        caller = str(empty)
        require(
            all(shutil.which(tool, path=caller) is None for tool in formatters),
            "Caller PATH unexpectedly contains a formatter",
        )
        env = dict(env or self.env, PATH=caller)
    process = original_launch(self, argv, name, env=env, stdin=stdin)
    if packaged_app:

        def wrapper_environment():
            require(process.poll() is None, "Packaged application exited during launch")
            entries = Path(f"/proc/{process.pid}/environ").read_bytes().split(b"\0")
            effective = next(
                (entry[5:].decode() for entry in entries if entry.startswith(b"PATH=")),
                "",
            )
            resolved = {tool: shutil.which(tool, path=effective) for tool in formatters}
            return (effective, resolved) if all(resolved.values()) else None

        effective, resolved = wait_for(
            "packaged wrapper supplied all formatter executables", wrapper_environment
        )
        if not observations:
            test_env = dict(env, PATH=effective, NOTAKER_TEST_REAL_FORMATTERS="1")
            completed = subprocess.run(
                [str(formatter_test)],
                env=test_env,
                cwd=self.root,
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=120,
                check=False,
            )
            (self.root / "packaged-formatters.log").write_text(completed.stdout)
            require(
                completed.returncode == 0,
                "Real formatter audit failed under packaged PATH; see packaged-formatters.log",
            )
            require(
                completed.stdout.count("PASS real formatter:") == 12,
                "Real formatter audit did not exercise all 12 language labels",
            )
        observations.append(
            {
                "launch": name,
                "binary": str(binary),
                "caller_path": caller,
                "effective_path": effective,
                "formatters": resolved,
                "real_formatter_test": str(formatter_test),
                "real_formatter_languages_passed": 12,
            }
        )
        (self.root / "wrapper-environment.json").write_text(
            json.dumps(observations, indent=2) + "\n"
        )
        print(
            "Verified packaged formatter PATH with an empty caller PATH:",
            name,
            flush=True,
        )
    return process


Scenario.launch = isolated_launch
try:
    formatting_smoke.run(args)
    require(
        len(observations) >= 2,
        "Initial and reopened packaged launches were not both audited",
    )
    print("Packaged GUI formatting and wrapper PATH audit passed:", args.artifacts)
finally:
    Scenario.launch = original_launch
