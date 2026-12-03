#!/usr/bin/env python3
"""Run the two-surface native smoke test under an isolated Weston compositor."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import time

parser = argparse.ArgumentParser()
parser.add_argument("binary", type=Path)
parser.add_argument("--artifacts", type=Path, default=Path("/tmp/notaker-platform-smoke"))
args = parser.parse_args()
args.artifacts.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix="notaker-wayland-") as runtime:
    os.chmod(runtime, 0o700)
    env = dict(os.environ, XDG_RUNTIME_DIR=runtime, WAYLAND_DISPLAY="notaker-test", LIBGL_ALWAYS_SOFTWARE="1")
    with (args.artifacts / "weston.log").open("w") as log:
        server = subprocess.Popen([
            "weston", "--backend=headless", "--renderer=gl", "--socket=notaker-test",
            "--width=1280", "--height=800", "--idle-time=0", "--no-config"
        ], env=env, stdout=log, stderr=log)
        try:
            for _ in range(100):
                if Path(runtime, "notaker-test").exists():
                    break
                if server.poll() is not None:
                    raise RuntimeError("Weston failed; see " + str(args.artifacts / "weston.log"))
                time.sleep(.05)
            else:
                raise RuntimeError("Weston did not create its socket")
            with (args.artifacts / "protocol.log").open("w") as trace:
                result = subprocess.run([str(args.binary.resolve()), "--wayland"],
                    env=dict(env, WAYLAND_DEBUG="client"), stdout=trace, stderr=trace, timeout=10)
            trace = (args.artifacts / "protocol.log").read_text()
            for line in trace.splitlines():
                if "set_app_id" in line:
                    print(line)
            if '.set_app_id("notaker")' not in trace or '.set_app_id("notaker-scratch")' not in trace:
                raise RuntimeError("Distinct main/scratch identities were not observed")
            if result.returncode != 0:
                raise RuntimeError("Both windows did not present successfully; see protocol.log")
            print("Both native surfaces presented; distinct app IDs confirmed")
        finally:
            server.terminate()
            try:
                server.wait(timeout=3)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
