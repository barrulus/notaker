# Validation

Recorded on 2026-12-03, x86_64 Linux, Intel Core Ultra 9 275HX and the pinned Nix environment. Desktop tests use private compositors, buses, configuration directories and temporary libraries; they do not modify the user's running desktop or notes. Rendering uses Mesa llvmpipe.

## UI and desktop palette checks

The December 2026 UI refresh passes all 26 configured CTest tests, including theme parsing, custom-theme save/reset, legacy Noctalia colour mapping, invalid palette handling, and non-destructive bridge installation. Private Wayland smoke tests cover icon-mode controls, Markdown toolbar selection, compact Scratch, settings navigation, and live Noctalia dark/light updates in both windows. The palette smoke test isolates shell IPC with a command recorder; the generated JSON template was also rendered with the installed Noctalia CLI and all eight exported roles matched.

`tests/noctalia_smoke.py` exercises preview without installing files, explicit Save/connection, atomic palette updates, recovery from partial JSON writes, and opting out. `tests/markup_toolbar_smoke.py`, `tests/live_edit_smoke.py`, and `tests/settings_smoke.py` cover the corresponding editor and settings workflows.

## Embedded tasks — 2026-12-04

Release and AddressSanitizer/UndefinedBehaviorSanitizer builds pass all **11 CTest suites**, including the offscreen task-view and task-form tests (`ASAN_OPTIONS=detect_leaks=0` for the sanitizer run). C++ formatting, Python syntax and whitespace checks pass.

The task prototype adds core tests for lossless fenced-block edits, unknown fields and CRLF preservation, malformed and duplicate IDs, stale spans, actual calendar dates, overlapping dependency cycles, missing prerequisites, and priority ordering independent of target dates. Nested code examples remain examples. Page-format tests verify that reserved task metadata bypasses configured formatters while ordinary code blocks still format.

The task storage integration exercises checkbox, date and rank edits through Document undo/redo and Library save/checkpoint/restore. It verifies preserved prose/extensions, timestamped immutable history, recovery on external-file conflicts without overwrite, and no Git repository creation. These checks use temporary libraries.

`notaker-task-view-test` uses the real renderer and pointer controller with surfaceless Mesa llvmpipe. It passes checks for future-dated high-priority tasks appearing first, selected-day priority order, completion controls and checkbox accessibility, filters, source/prerequisite navigation, priority dragging, dragging onto a calendar day, month navigation and scrolling a 64-pixel-high task pane in a minimum-size scratch window. The list, calendar and tiny-pane images were inspected. This target is enabled by `NOTAKER_PLATFORM_SMOKE` and included in CTest when enabled.

The task dialog now includes a real multiline Markdown description editor and an optional prerequisites checkbox/dropdown. Description tests cover Unicode, Markdown fences, escaped newlines, preservation during unrelated changes, older notes without the field, and native save/history round-trips. Offscreen dialog tests cover editing/focus, prerequisite visibility and selection, icon-only overflow controls, small-window reachability, and composition cleanup on blur. One-line task-row tests verify that row clicks navigate while checkbox/pencil actions remain independent. Updated dialog, list and calendar screenshots were inspected.

### Colour sets, transparency and prerequisite checkboxes — 2026-12-04

Release and AddressSanitizer/UndefinedBehaviorSanitizer builds pass all **14 CTest suites** (`ASAN_OPTIONS=detect_leaks=0`). Theme tests cover named colour sets, builtin preservation, legacy flat-file migration, JSON round-trips, unknown extensions and invalid values. Draft regressions verify that previews never add or mutate saved sets, cancellation discards edits, explicit Save updates an existing set without duplication, named Save creates a copy, and deletion can remove every custom set while retaining builtin fallbacks. Offscreen settings tests exercise the colour-set picker, colour-edit actions, opacity slider and percentage actions, accessible controls, error display, explicit Save/Cancel/Delete controls, and reachability at 320×200. Prerequisite controls now render outlined squares and vector ticks; tests check their semantic checkbox roles, checked state and activation without bracket-text labels. Updated screenshots were inspected.

Framebuffer tests verify background alpha and premultiplied RGB at 0%, 40% and 100% opacity, clipped and repeated background fills, fenced-code backgrounds, and opaque foreground text and controls. These checks establish the rendered alpha values; compositor display and blur remain desktop checks. The settings smoke script includes named-set creation, colour editing and opacity persistence, but the full Wayland scenario remains blocked by the compositor issue described below.

The full native application smoke scenario is present in `tests/tasks_smoke.py`. Its run was blocked **before app launch**: the isolated Umbriel compositor could not allocate buffers because `/dev/udmabuf` was absent. It is not recorded as a GUI pass. Offscreen rendering does not validate compositor routing, real keyboard/clipboard dispatch, or the complete creation modal. Those remain desktop checks for this extension; earlier desktop acceptance records below describe the earlier application version.

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DNOTAKER_PLATFORM_SMOKE=ON
cmake --build build-release -j 4
ctest --test-dir build-release --output-on-failure
LIBGL_ALWAYS_SOFTWARE=1 EGL_PLATFORM=surfaceless \
  ./build-release/notaker-task-view-test /tmp/notaker-task-view
python3 tests/tasks_smoke.py --binary build-release/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-tasks-desktop
```

## Mixed-language formatting

The [format-as-you-type setting](screenshots/format-as-you-type.png) is off by default and persists per library. F6 previews changes to every labelled fence; automatic formatting applies them after a one-second pause. A [mixed page with a malformed Python block](screenshots/mixed-page-formatting.png) demonstrates valid Python/C++ blocks formatting while prose, the failing block, and the selected prose range remain intact.

Release and AddressSanitizer/UndefinedBehaviorSanitizer builds pass all eight CTest suites. The new formatter suite exercises C, C++, Python, JavaScript, TypeScript, JSX, TSX, Rust, Zig, Nix, Bash and Lua against the actual executables. Fixtures verify idempotence, isolation from ambient configuration, malformed-input rejection by parser-based formatters, and unchanged source/sibling files. Tested versions: Biome 2.6.5, rustfmt 1.10.0, clang-format 21.1.8, Zig 0.17.1, nixfmt 1.5.0, shfmt 3.14.1, StyLua 2.6.0 and Ruff 0.17.4. Earlier headless validation passed five core suites before the Git suite was added. Real Ruff/clang-format/clangd integration checks also pass.

`tests/page_format_test.cpp` covers repeated mixed-language blocks, unknown/unlabelled blocks, failures, mid-page cancellation, empty/invalid output, fence-closing output, nested containers, CRLF preservation, Unicode selection mapping and bounded alignment. Storage tests verify that files with every supported extension remain discoverable after creation.

`tests/formatting_smoke.py` passes with both release and sanitizer binaries on a private Umbriel compositor; the sanitizer GUI log reports no sanitizer errors. [Recorded observations](measurements/formatting.json) cover F6 from prose, all three mixed-language blocks changing together, one-step undo, automatic partial success, selection preservation (including selection changes while a formatter is running), stale-job rejection, no undo/reformat loop, preference persistence after restart, and main/scratch sharing one formatted document.

```sh
NOTAKER_TEST_REAL_FORMATTERS=1 ctest --test-dir build-release --output-on-failure
python3 tests/formatting_smoke.py --binary build-release/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-formatting
```

The default Nix package includes no code formatter or Git runtime dependency and does not wrap or modify `PATH`. Markdown parsing, preview and highlighting remain built in. It builds successfully with `nix build --cores 4 --max-jobs 1`; all eight suites pass inside the package build. Git is a test-only input for the real-repository integration suite. `result` points to the verified installed build; launch it with `./result/bin/notaker`.

`tests/packaged_formatting_smoke.py` first launches the package with an empty caller `PATH`. Built-in Markdown preview, editing and native history work; [missing formatters](screenshots/system-formatters-unavailable.png) produce explicit errors and leave source unchanged. It then supplies externally installed formatters through the caller's `PATH`, verifies the app preserves that path, runs all 12 real formatter fixtures, and passes the full GUI formatting workflow. [System-only observations](measurements/system-formatters.json) retain the results.

```sh
nix develop .#formatter-validation --command python3 tests/packaged_formatting_smoke.py \
  --binary result/bin/notaker --formatter-test build-release/notaker_formatter_test \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-system-formatters
```

The verified package occupies 2,713,328 bytes in NAR form (2.59 MiB); its complete runtime dependency closure is 115,058,960 bytes (109.73 MiB). Nix shares already-installed dependencies. These are package-size measurements, not memory measurements. The earlier 4.32 GiB formatter-bundling experiment is retained only as [historical measurements](measurements/packaged-formatting.json); it is no longer the packaging policy. `.#minimal` is now an alias for the default package.

## Git-compatible native history

The `git_history` CTest uses real temporary repositories to verify commit/clone/checkout, unchanged Git internals, clean clone reopening, identity-only source replacement, conflicting stale saves, merged snapshot histories, byte preservation under Git text/encoding conversions, preserved user Git rules, and replaced writer locks. It runs in release, sanitizer and Nix package checks. [Storage documentation](storage.md#git-repositories) explains tracked files and the completed-checkout boundary; NoTaker does not run Git or create Git commits.

`tests/git_history_smoke.py` passes with both release and sanitizer binaries. With the app open, it checks out a commit replacing only the sidecar ID, leaving note bytes, path and title identical. The metadata watcher reloads the new identity and discards old undo/redo. Subsequent saves write only the replacement identity's metadata/history and leave the previous history intact. [Recorded observations](measurements/git-history.json) and [the history panel](screenshots/git-identity-history.png) retain this check.

```sh
python3 tests/git_history_smoke.py --binary build-release/notaker \
  --artifacts /tmp/notaker-git-history
```

## Notebook controls and scratch destinations

`tests/notebook_hierarchy_smoke.py` also covers right-click subpage creation, actions on an unselected page, per-row overflow buttons, keyboard menus, search-result context menus, and menu placement at the minimum window size. `tests/scratch_destination_smoke.py` checks distinct capture identities, preservation of dirty saved notes and new drafts, shared main-window isolation, selecting the same notebook, switching back, and restart recovery:

```sh
python3 tests/scratch_destination_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-scratch-destination
```

The updated [notebook toolbar](screenshots/notebook-toolbar.png) uses native icons with hover labels and accessible names. Notebook tabs overlap, drag to reorder, and retain their order after restart. New notebook sits to the left; New note sits at the right. The obsolete tab arrows are removed; wheel/trackpad scrolling and Ctrl+Tab reveal overflow. Theme and Keyboard shortcuts are available through the settings gear.

The [scratch notebook selector](screenshots/scratch-notebook-selector.png) changes the capture destination. Changing notebooks saves a dirty capture in its original notebook and starts a separate, empty capture in the selected notebook; a shared main-window view keeps the original note and notebook. New and cold reopen retain the selected notebook. Historical attachment links are rebased when restoring a pre-move revision, without modifying snapshot bytes.

`tests/chrome_smoke.py` exercises these actions through the real UI, including tab order after restart, prompt isolation from tab dragging, the 760-pixel minimum window width, overflowing tabs, preservation of dirty scratch notes when starting a capture in another notebook, and the distinct scratch workspace identity. [Recorded observations](measurements/chrome.json) and screenshots retain the results. The accessibility client also verifies icon labels and Settings → Theme before returning to the editor.

```sh
python3 tests/chrome_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-chrome
```

## Feature and durability checks

Release and AddressSanitizer/UndefinedBehaviorSanitizer runs pass all eight CTest suites. Earlier `NOTAKER_GUI=OFF` validation passed five core suites before the Git suite was added. Real Ruff, clang-format and clangd checks pass. The native GUI feature scenario also passes under both builds with leak detection disabled. The following workflows are exercised through the application:

| Check | Observed result |
| --- | --- |
| Journal, notebooks and scratch | Create, edit, save, switch, close/reopen and restart preserve content; scratch shares one process and uses its own stable window identity |
| Source and tools | Visible diagnostics, formatting preview, single-step apply/undo, source highlighting, nested list/quote fences, and literal fences inside standalone source/plain-text files |
| Heading navigation | Same-note and cross-note percent-encoded Unicode fragments scroll preview without changing source |
| Attachments | PNG and file clipboard import; independent native Wayland drag source negotiates COPY, finishes, and preserves original file bytes |
| Import cancellation | Escape cancels a live large-file copy, removes partial attachments, and preserves the note and source file |
| Clipboard | Unicode text round-trips in both directions with an independent Foot terminal |
| Scaling and workspace rules | Protocol scale and actual buffer dimensions verified at 1.25 and 1.5; hot/cold scratch routing verified in Umbriel and stock niri 26.04 |
| Upgrade and relocation | Initial packaged build creates history and an image; current build opens the relocated library with identical existing bytes and IDs, resumes scratch, saves and reopens |
| Editor details | Unicode word movement, diagnostic hover ranges and bounded tooltip text, zero-width markers, and timed selection autoscroll |

[The niri screenshot](screenshots/niri-fractional.png) shows the complete toolbar at the minimum window width. The niri test nests stock niri inside a private Weston compositor; it does not require a patched niri binary or the user's active session. At scale 1.5, a 760 × 501 logical window receives a 1140 × 752 buffer. At scale 1.25, the tested Umbriel window uses 1004 × 556 logical pixels and a 1255 × 695 buffer.

The eight CTest suites cover:

- Document/storage: randomized edits, grapheme boundaries, undo, UTF-8 validation, source preservation, revision recovery, external conflicts, duplicate identities, attachment bytes, move recovery and short writes.
- Git history: real commits, clones, completed checkouts, merged revisions, preserved bytes and stale-identity/lock guards.
- Storage faults: permission failure, retained file permissions, cancellation between copy chunks, partial attachment writes, a killed writer during a temporary-file write, relocation, and malformed/unsupported format manifests rejected before filesystem changes. File-size limits provide a deterministic EFBIG/short-write surrogate, not a hardware or full-disk simulation.
- Tools/Markdown: nested fence source mapping, line endings and indentation, coordinate conversions, subprocess limits/cancellation, formatter failures, LSP framing, encoding negotiation, persistent sessions, restart and stale results. Real-tool mode exercises Ruff, clang-format and clangd.
- Formatters: language aliases, custom commands, malformed configuration, cancellation, isolated configuration and real formatter fixtures.
- Page formatting: mixed-language fences, per-block failures, cancellation, exact prose/line-ending preservation and caret mapping.
- Platform text: shaping and bidirectional text.
- Editor: cursor/selection, input-method edit handling, word movement, diagnostic hit testing, wrapping navigation and shared documents. A separate offscreen render check exercises hover and drag autoscroll with laid-out text.

[Feature results](measurements/features.json), [upgrade results](measurements/upgrade.json), [Umbriel scaling](measurements/umbriel-fractional.json) and [niri scaling](measurements/niri-fractional.json) retain the observations. [Nested formatting](screenshots/nested-formatting.png), [code diagnostics](screenshots/code-diagnostics.png) and [scratch preview](screenshots/scratch-preview.png) show the native interface.

## Performance

The fully loaded stress run waits for durable adoption of all 10,000 imported notes, closes the application, then reopens the library with an additional 1 MiB journal entry before measuring idle behavior and 100 saved edits.

| Observation | Result |
| --- | --- |
| First durable adoption of 10,000 notes | 40.91 seconds |
| Reopened library fully discovered | 388 ms |
| Fully loaded application RSS, including the 1 MiB editor | 160.7 MiB |
| CPU during five settled seconds | 0 measured CPU ticks |
| Input delivery to compositor presentation, median / p95 / maximum | 16.35 / 17.52 / 24.50 ms |
| Presented input samples / discarded samples | 100 / 0 |
| Search of the loaded library, returning 10,000 matches | 6.44 ms |

[Complete-library measurements](measurements/fully-loaded-10000-notes.json) retain the raw summary. [Input/presentation samples](measurements/presentation.jsonl) preserve every recorded timestamp. It uses the compositor's `wp_presentation` clock, rather than interpreting a frame callback or draw submission as presentation. Virtual-output presentation flags are zero: these numbers measure application input delivery to compositor presentation, not physical keyboard-to-display latency or hardware-vsync guarantees.

Earlier small-library measurements remain useful for comparison: first main window observed at 655 ms; hot scratch at 113 ms; application RSS 112–116 MiB; zero measured CPU ticks over two settled two-second samples. [Small-library observations](measurements/small-library.json) and [editing during initial adoption](measurements/importing-10000-notes.json) preserve those runs. The latter exits during discovery; it is not the fully loaded memory test above. The ordinary-session 150 MiB target is met by the small library; the larger stress case is reported separately.

## Input methods and accessibility

The independent accessibility harness uses a real private AT-SPI bus and registry. libatspi discovers the application and editor, reads and edits Unicode text, moves the caret, and invokes the Theme action. With Orca 51.1 and at-spi2-core 2.62.1, forwarded press/release events produce character-navigation and typing speech, editor text, and updated braille output in Orca's debug stream. Unicode edit notifications report the changed scalar range rather than replacing the entire accessible document. A new-note shortcut followed immediately by queued typing reaches the new journal without changing the previous note. Pointer and accessible UI actions share the key dispatch queue. A stopped Orca process triggers the bridge's 100 ms fallback; typing and saving continue, without duplicate insertion after Orca resumes. [Recorded accessibility observations](measurements/accessibility.json) retain these results. Audible output and human screen-reader acceptance remain separate.

One upstream legacy-keyboard limitation remains reproducible: Insert+h activates Orca's learn mode, but the initiating `h` also enters the note. Subsequent keys are correctly consumed while learn mode holds its keyboard grab. Orca's keysym-only grab definitions do not match the legacy libatspi backend's hardware-keycode matching, so the registry returns “not consumed” for the initiating shortcut. Both ordinary physical US keycodes and remapped virtual keys reproduce this. NoTaker honors the registry response and does not guess or suppress arbitrary screen-reader shortcuts. The accessibility harness fails this initiating-shortcut check by default; `--allow-legacy-shortcut-leak` records it explicitly while exercising the remaining workflows. This is an outstanding desktop interoperability limitation, not full screen-reader acceptance.

Real IBus 1.5.34 with libpinyin 1.16.6 runs through its Wayland input-method-v2 bridge into NoTaker's text-input-v3 integration. Chinese composition stays outside saved document content; selecting the candidate commits and saves `你好`. The same check follows focus into scratch, and switching back to the US engine restores ordinary typing. [IME observations](measurements/ime.json) record both windows and a one-second preedit hold spanning the autosave interval; [the screenshot](screenshots/pinyin-preedit.png) shows composition before commit. The harness uses a stable standard US keymap before starting IBus: this bridge caches its first keymap, so continually remapped virtual test keys are unsuitable for this check.

## Repeatable checks

```sh
nix develop
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
NOTAKER_TEST_REAL_TOOLS=1 ./build/notaker_tools_test
python3 tests/gui_smoke.py --binary build/notaker --artifacts /tmp/notaker-gui

cmake -S tests/desktop_helpers -B /tmp/notaker-desktop-helpers -G Ninja
cmake --build /tmp/notaker-desktop-helpers
python3 tests/feature_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-features
python3 tests/performance_smoke.py --binary build/notaker \
  --artifacts /tmp/notaker-performance
python3 tests/upgrade_smoke.py --binary build/notaker --baseline /path/to/previous/notaker \
  --artifacts /tmp/notaker-upgrade
```

Use a fresh artifacts directory for every run. The GUI harnesses require Umbriel in PATH (or `--umbriel /path/to/umbriel`); the development shell supplies Weston, wtype, grim and wl-clipboard. The independent pointer and drag-source helpers build from this repository, without requiring the sibling Umbriel source tree. Each harness cleans up its child processes and records screenshots, logs and a plain-file test library. `src/platform/tests/wayland_smoke.py` provides a smaller Weston check of both window identities.

The optional validation shell supplies independent desktop clients. GTK-based test clients such as Orca and IBus are not linked into or required by NoTaker:

```sh
nix develop .#desktop-validation
python3 tests/desktop_smoke.py --binary build/notaker --scale 1.25 \
  --drag-source /tmp/notaker-desktop-helpers/notaker-transfer-source \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --foot "$(command -v foot)" --artifacts /tmp/notaker-desktop
python3 tests/desktop_smoke.py --binary build/notaker --backend niri --scale 1.5 \
  --artifacts /tmp/notaker-niri
python3 tests/accessibility_smoke.py --binary build/notaker \
  --atspi "$NOTAKER_TEST_ATSPI" --orca "$(command -v orca)" \
  --artifacts /tmp/notaker-accessibility
python3 tests/ime_smoke.py --binary build/notaker --ibus "$NOTAKER_TEST_IBUS" \
  --artifacts /tmp/notaker-ime
```

An AddressSanitizer/UndefinedBehaviorSanitizer build uses `-DNOTAKER_SANITIZERS=ON`. In restricted environments LeakSanitizer may be unavailable; `ASAN_OPTIONS=detect_leaks=0` does not establish absence of leaks. Build the installable package with `nix build`; its derivation runs CTest and installs both desktop launchers.

## Scope of the evidence

Headless software rendering is not representative of hardware GPU latency, physical output behavior or every desktop configuration. Window discovery includes compositor IPC polling. Human IME usability, audible screen-reader behavior and physical mixed-DPI monitor movement still merit daily-use acceptance. These checks establish specific tested workflows, not universal accessibility or input-method certification. Linux/Wayland is the implemented backend; Windows, macOS and X11 remain outside this version's scope.

## Formatted editing and embedded tasks

The follow-up task-control checks cover separate completion checkboxes in preview and formatted editing, including scratch, prerequisite blocking, undo/redo and shared-window undo. The task form tests exercise the calendar date picker, year boundaries, leap days, cancellation, clearing dates and day reachability at 320×200. The isolated tasks scenario checks calendar selection and the default of today for newly created tasks.

The December 6, 2026 formatted-editing validation passed all 18 CTest suites and the offscreen editor render test. The new `formatted_editor` suite checks source-preserving edits, Unicode and escaped characters, inline formatting and links, paragraph/list continuation, multiline paste, undo/redo, composition, external changes and protected task metadata. The offscreen check also exercises wrapped checklist indentation and pointer activation of task buttons and checkboxes.

The isolated desktop scenario opens and cancels a task modal from preview, saves a changed task title while retaining an unknown metadata field, toggles and undoes a checkbox, edits bold text and a link in formatted mode, opens a task with the keyboard, and returns to source. It also edits the same note in formatted scratch and undoes that edit from the main window:

```sh
python3 tests/formatted_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-formatted
```

Source remains authoritative. Images and tables use an Edit in Source control in formatted mode; read-only preview still renders them. Formatting commands currently operate within a single paragraph. The new embedded controls expose accessibility actions, but this run does not establish human screen-reader acceptance of formatted editing.

## Settings dialog

`preferences` tests shortcut rebinding, collision/reserved-key rejection, disabling, modifier aliases, IME isolation and saved-binding round trips. `library_settings` tests per-note count and age retention, preservation of the newest revision, policy persistence, complete library transfers, attachment links, checksums, directory permissions and rejection of unsafe destinations. `settings_view` renders every section at 800×720, 480×400 and 320×200, including errors, and verifies that scrolling can reach every control without invisible hit targets.

The isolated desktop scenario exercises Save/Cancel, modal input isolation, history limits, conflicting/custom shortcuts and restart, a transfer with pending edits, recovery after an unsupported destination, opening another library, and default-location persistence:

```sh
python3 tests/settings_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-settings
```

The chrome and formatting scenarios use the Settings dialog for icon/theme selection and automatic formatting. All test libraries and default-path configuration live in their temporary artifact directories.

## Sections, subpages and formatted tables — 2026-12-06

The Release build passes all **20 CTest suites** and the offscreen editor render check. This extension adds storage hierarchy and page-tree tests, plus coverage in the existing Git and formatted-editor suites. Storage checks exercise cycles, missing/cross-section parents, stale sidecar guards, unknown metadata preservation, source-file pages, complete subtree moves with incoming/outgoing links, and unchanged files after reopening. Git clone checks retain empty sections, stable parent IDs, page order and notebook order. Tree tests keep orphaned/cyclic imports visible and traverse 10,000 nested pages without recursion.

The isolated hierarchy desktop scenario creates sections and subpages, promotes pages, drags to reorder and nest, rejects a parent-to-descendant cycle, searches collapsed children, moves a subtree, resizes to 760 pixels and reopens the library with portable ordering intact. See the [section and subpage screenshot](screenshots/notebook-hierarchy.png).

The table desktop scenario edits cells from a source-mapped selection, escapes literal pipes in ordinary cell text, creates a row with Tab, checks undo/redo and mode switching, and verifies the wrapped toolbar at 760 pixels. The [narrow formatted editor](screenshots/formatted-tables.png) shows this layout. Unit/render tests additionally cover empty cells, column alignment, padding hit testing, CRLF, header-only tables, table insertion, protected separators and unsupported table fallbacks. The existing chrome and formatted-task desktop scenarios also pass after the extension.

```sh
python3 tests/notebook_hierarchy_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-hierarchy
python3 tests/formatted_tables_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-tables
```

These are private software-rendered desktop checks, not physical-device or human accessibility acceptance. Journal remains chronological. Complex tables and unsafe inline-code delimiter edits retain source editing; freeform canvases, image manipulation and PDF annotation are outside this milestone.

## Live-edit defaults and table controls — 2026-12-06

The follow-up interface build passes all 20 CTest suites and the offscreen rendering checks. Tables now use measured cell geometry, a visible grid, shaded headers, active-cell borders and horizontal scrolling. Tests cover dimension bounds (including 1×1 and 100 body rows × 20 columns), insertion undo, narrow four-column layouts, wide-table keyboard reveal, long cell text and scrolling. Existing prose, right-to-left rendering and task controls retain their regression checks.

`tests/live_edit_smoke.py` exercises the product's actual Live edit default in both main and Scratch windows. It checks invalid dimensions, cancellation, a chosen four-column/two-body-row table, cell editing, undo/redo, text-button and icon tooltips, mode switches, the 760-pixel layout, explicit Source-mode persistence, source-code files, and `::task` in Live edit. The chrome and formatted-note desktop scenarios also pass. Older source-oriented scripts now explicitly select Source through the UI when each window first opens; the new live-edit scenario bypasses that test-harness setup.

```sh
python3 tests/live_edit_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-live-edit
```

Screenshots show the [live editor](screenshots/live-edit.png), [dimension picker](screenshots/insert-table.png), and [narrow table layout](screenshots/formatted-tables.png). Tooltips explain controls and disappear while typing. The title-edit button and F2 remain; the duplicate toolbar Rename action is removed.

## Dependable writing — 2026-12-06

The integrated build passes all **25 CTest suites**, the offscreen editor render check, and `tests/dependable_writing_smoke.py` on an isolated software-rendered Umbriel desktop. The new suites cover ordinary writing sessions, paragraph paste, line-ending preservation, heading-adjacent blank lines, list continuation, source/live selection affinity, image source ranges and actions, and table operations with source undo/redo. Table workflow tests include new-cell typing, moved/deleted cell selection, stale source, read-only notes and input-method composition guards.

The rendering checks verify that text typed after repeated Enter or a click in blank space appears at the caret's screen position. Live image checks cover narrow layouts, text below images, pointer removal, source undo and copying the image's Markdown instead of its control labels. The desktop scenario exercises paragraph paste, table menus, adding/moving/deleting columns, local image display, image removal without deleting the file, undo, and source/live round trips. Its screenshots were inspected.

```sh
python3 tests/dependable_writing_smoke.py --binary build/notaker \
  --pointer-client /tmp/notaker-desktop-helpers/notaker-pointer-client \
  --artifacts /tmp/notaker-dependable-writing
```

Images use a bounded preview area to keep asynchronous loading from shifting the caret. Unverified image syntax and complex tables retain Source-mode fallback. Image copy/cut uses a Markdown reference; rich image clipboard round trips and image resizing are not implemented. These checks do not replace physical-desktop or human accessibility acceptance.
