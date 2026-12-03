#!/usr/bin/env python3
"""Measure a fully discovered library and input delivery -> wp_presentation feedback.

Uses a private Umbriel compositor, never the current desktop. Compositor presentation
on a virtual output is not physical display/keyboard latency. All raw samples retained.
"""

import argparse
import json
import math
import os
import shutil
import statistics
import tempfile
import time
from pathlib import Path

from gui_smoke import Scenario, require, wait_for


def events(path):
    if not path.exists():
        return []
    result = []
    for line in path.read_text().splitlines():
        try:
            result.append(json.loads(line))
        except json.JSONDecodeError:
            pass  # A concurrent writer may not have flushed its final line yet.
    return result


def process_stats(process):
    fields = Path(f"/proc/{process.pid}/stat").read_text().rsplit(")", 1)[1].split()
    status = Path(f"/proc/{process.pid}/status").read_text().splitlines()
    rss = next(int(line.split()[1]) for line in status if line.startswith("VmRSS:"))
    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK"), rss


def run(args):
    with tempfile.TemporaryDirectory(prefix="ntperf-") as runtime:
        os.chmod(runtime, 0o700)
        scenario = Scenario(args, runtime)
        try:
            notebook = scenario.library / "Notebooks" / "Benchmark"
            notebook.mkdir(parents=True)
            for index in range(args.notes):
                (notebook / f"note-{index:05d}.md").write_text(
                    f"# Note {index}\n\nSearchable benchmark phrase.\n"
                    + "Ordinary note body.\n" * 16
                )
            journal = scenario.library / "Journal" / "benchmark.md"
            journal.parent.mkdir(parents=True)
            line = "An ordinary journal paragraph with Unicode café, code `value`, and enough words to wrap.\n"
            source = (line * (1048576 // len(line.encode()) + 1)).encode()[:1048576]
            # Do not split a UTF-8 scalar at the fixture boundary.
            source = source.decode("utf-8", errors="ignore")
            journal.write_text(source)
            scenario.start()
            trace = scenario.root / "presentation.jsonl"
            scenario.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            begin = time.monotonic()
            initial = scenario.launch(
                [args.binary.resolve(), "--library", scenario.library],
                "initial-adoption",
            )
            scenario.focus("notaker")
            wait_for(
                "complete durable library adoption",
                lambda: any(
                    e.get("event") == "library_ready"
                    and e.get("notes") == args.notes + 1
                    for e in events(trace)
                ),
                timeout=180,
            )
            adoption_ms = (time.monotonic() - begin) * 1000
            scenario.key("q", ctrl=True)
            initial.wait(timeout=10)
            trace.write_text("")
            begin = time.monotonic()
            app = scenario.launch(
                [args.binary.resolve(), "--library", scenario.library], "warm-app"
            )
            scenario.focus("notaker")
            wait_for(
                "complete reopened library",
                lambda: any(
                    e.get("event") == "library_ready"
                    and e.get("notes") == args.notes + 1
                    for e in events(trace)
                ),
                timeout=30,
            )
            warm_ms = (time.monotonic() - begin) * 1000
            wait_for(
                "1 MiB journal loaded",
                lambda: any(
                    e.get("event") == "document_loaded" and e.get("bytes") >= 1048570
                    for e in events(trace)
                ),
                timeout=10,
            )
            time.sleep(3)
            before, rss = process_stats(app)
            idle_start = time.monotonic()
            time.sleep(5)
            after, rss_after = process_stats(app)
            idle_seconds = time.monotonic() - idle_start
            idle_cpu = after - before
            scenario.key("End", ctrl=True)
            # One key per frame; each produces actual document changes and compositor feedback.
            for _ in range(args.samples):
                prior = sum(e.get("event") == "presentation" for e in events(trace))
                scenario.run(["wtype", "x"])
                wait_for(
                    "presentation feedback",
                    lambda prior=prior: (
                        sum(e.get("event") == "presentation" for e in events(trace))
                        > prior
                    ),
                    timeout=5,
                )
                time.sleep(0.02)
            samples = [e for e in events(trace) if e.get("event") == "presentation"][
                -args.samples :
            ]
            presented = [e for e in samples if not e["discarded"]]
            require(
                len(presented) >= args.samples * 0.9,
                "Too many unpresented input samples",
            )
            latencies = sorted(
                (e["presented_ns"] - e["input_ns"]) / 1e6 for e in presented
            )
            require(
                all(value >= 0 for value in latencies),
                "Presentation and input clocks disagree",
            )
            scenario.key("s", ctrl=True)
            wait_for(
                "all measured edits saved",
                lambda: journal.read_text().endswith("x" * args.samples),
                timeout=15,
            )
            scenario.key("f", ctrl=True)
            scenario.type_text("Searchable benchmark phrase")
            scenario.key("Return")
            search = wait_for(
                "complete library search",
                lambda: next(
                    (
                        e
                        for e in reversed(events(trace))
                        if e.get("event") == "search_complete"
                        and e.get("matches") == args.notes
                    ),
                    None,
                ),
                timeout=15,
            )
            scenario.screenshot("fully-loaded-search")
            result = {
                "scope": "Private headless Umbriel, llvmpipe; input delivery to compositor presentation, not physical display latency",
                "notes": args.notes + 1,
                "editor_bytes_before": len(source.encode()),
                "adoption_ms": adoption_ms,
                "warm_library_ready_ms": warm_ms,
                "loaded_RSS_KiB": max(rss, rss_after),
                "idle_seconds": idle_seconds,
                "idle_CPU_seconds": idle_cpu,
                "idle_CPU_percent_one_core": idle_cpu / idle_seconds * 100,
                "input_samples": len(samples),
                "discarded": len(samples) - len(presented),
                "input_to_present_ms_median": statistics.median(latencies),
                "input_to_present_ms_p95": latencies[
                    math.ceil(len(latencies) * 0.95) - 1
                ],
                "input_to_present_ms_max": max(latencies),
                "presentation_flags": sorted({e["flags"] for e in presented}),
                "search_ms": search["elapsed_ms"],
                "search_matches": search["matches"],
                "targets": {
                    "p95_below_33ms": latencies[math.ceil(len(latencies) * 0.95) - 1]
                    < 33,
                    "idle_CPU_below_1_percent": idle_cpu / idle_seconds < 0.01,
                },
            }
            (scenario.root / "performance.json").write_text(
                json.dumps(result, indent=2) + "\n"
            )
            print(json.dumps(result, indent=2), flush=True)
            scenario.key("q", ctrl=True)
            app.wait(timeout=10)
        finally:
            scenario.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build-release/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--notes", type=int, default=10000)
    parser.add_argument("--samples", type=int, default=100)
    parser.add_argument("--umbriel", default=shutil.which("umbriel"))
    args = parser.parse_args()
    require(
        args.notes >= 1 and args.samples >= 20,
        "Use positive note count and at least 20 samples",
    )
    run(args)
