# Validation

The initial build is tested on x86_64 Linux with the pinned Nix environment. The GUI tests use isolated headless compositors and temporary libraries, never the user's running compositor or notes.

## Recorded results — 2026-12-03

Release and AddressSanitizer/UndefinedBehaviorSanitizer CTest runs pass all four suites. Real Ruff, clang-format and clangd tests pass. The small-library GUI workflow also passes under AddressSanitizer/UndefinedBehaviorSanitizer with leak detection disabled. The installable Nix derivation builds and runs its checks. Both the small-library GUI workflow and the workflow during a 10,000-note import pass; the small run also visibly verifies a clangd diagnostic and restores the valid source. [Code diagnostics](screenshots/code-diagnostics.png) and [scratch preview](screenshots/scratch-preview.png) show the native interface.

On an Intel Core Ultra 9 275HX using llvmpipe software rendering:

| Observation | Result |
| --- | --- |
| Small-library first main window observed | 655 ms |
| Small-library hot scratch window observed | 113 ms |
| Small-library application RSS | 112–116 MiB |
| Small-library CPU usage over two settled 2-second samples | 0 measured CPU ticks |
| First save observed during 10,000-note adoption | 436 ms |
| Cold scratch window / content observed during adoption | 87 ms / 527 ms |
| 1 MiB editor edit/draw CPU submission, median / p95 | 9.0 ms / 10.6 ms |
| Separate 10,000-file storage benchmark: durable adoption | 43.7 seconds |
| Separate storage benchmark: warm / reopened read-only scan | 0.70 / 0.88 seconds |

[Small-library measurements](measurements/small-library.json) and [import-in-progress measurements](measurements/importing-10000-notes.json) retain the raw observations. The 10,000-note GUI run exercises editing and saves while metadata adoption continues, then cancels discovery on exit; it does not measure a fully loaded library's idle memory/CPU. First adoption still performs durable sidecar writes, but it no longer holds up the save queue. The full storage benchmark separately completes adoption and verifies subsequent scans do not rewrite metadata.

## Repeatable checks

```sh
nix develop
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
NOTAKER_TEST_REAL_TOOLS=1 ./build/notaker_tools_test
python3 tests/gui_smoke.py --binary build/notaker --artifacts /tmp/notaker-gui
```

Use a fresh artifacts directory for each GUI run. This harness additionally requires Umbriel in PATH; the Nix shell supplies wtype, grim and wl-clipboard. It launches a private headless compositor, creates its own configuration/runtime directories, and cleans up its child processes. It records screenshots, logs, metrics and a plain-file test library. `src/platform/tests/wayland_smoke.py` provides a smaller Weston test of both native window identities.

The four CTest suites cover:

- Document/storage: randomized edits, grapheme boundaries, grouped undo, UTF-8 validation, source preservation, revision recovery, external conflicts, duplicate identities, attachment byte preservation, move recovery and short-write faults.
- Tools/Markdown: source-aware fences, coordinate conversions, bounded subprocess output, cancellation/timeouts, fake formatter failures, LSP framing/negotiation, persistent incremental sessions, cancellation/restart and stale results. The optional real-tool run exercises Ruff, clang-format and clangd.
- Platform text: shaping and bidirectional text.
- Editor: cursor/selection, input-method edit handling, wrapping-related navigation and shared-document behavior.

The GUI scenario verifies ordinary journal saves, notebook/source creation, notebook switching, hot/cold scratch identity and workspace rules, shared process ownership, copy/paste, PNG/file-URI import, preview, theme persistence, save/close/reopen/restart and timestamped scratch revisions. Formatting is applied through the visible preview, then undone and redone as one edit.

## Scope of the evidence

Headless rendering uses software graphics and is not representative of hardware GPU latency or RSS. Window-discovery timing includes compositor IPC polling; it is not input-to-present timing. Offscreen 1 MiB editor measurements are CPU submission times, not end-to-end latency. Performance targets in PLAN.md remain targets until measured on a recorded reference desktop.

An AddressSanitizer/UndefinedBehaviorSanitizer build is supported with `-DNOTAKER_SANITIZERS=ON`. In restricted environments LeakSanitizer may be unavailable; runs with `ASAN_OPTIONS=detect_leaks=0` do not establish absence of leaks.

Real screen-reader navigation, live CJK input-method interoperability, fractional-scale displays, clipboard exchange with a wider range of desktop apps, niri routing and other operating-system backends remain separate validation work. The AT-SPI bridge and text-input-v3 integration are present; synthetic tests alone do not certify accessibility or every input method. File drag/drop is implemented but the automated GUI scenario currently exercises file-URI clipboard paste instead.
