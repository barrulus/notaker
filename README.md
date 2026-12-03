# NoTaker

A native local-first notebook and journal for Linux/Wayland. C++20, a custom Rummage-derived interface, and ordinary Markdown/source files. No Electron, TypeScript, Qt or GTK.

Notebook tabs group notes. Journal entries have creation/modification timestamps and revision history. The small scratch window defaults to the journal, offers a notebook selector, and uses its own app ID for compositor workspace rules.

## Build and run

```sh
nix develop
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
./build/notaker
```

Run a specific library or open scratch:

```sh
./build/notaker --library ~/Notes
./build/notaker --library ~/Notes --scratch
```

The default library is `~/Documents/NoTaker`. Launches for the same library share one process, while main and scratch windows remain independent. `notaker --help` lists command-line options. The application needs a Wayland compositor and OpenGL ES 3.0; core tests can build without a display using `-DNOTAKER_GUI=OFF`.

`nix build` builds the native application; `./result/bin/notaker` starts it. Markdown parsing, preview and syntax highlighting are built in. Code formatters and language servers are supplied by the system and invoked from `PATH` or explicit tool configuration; none are bundled, downloaded or installed by NoTaker. `.#minimal` is a compatibility alias for the same package. CMake installation also installs separate main and scratch desktop entries and an icon:

```sh
cmake --install build --prefix ~/.local
```

For a non-Nix build, install CMake, Ninja, pkg-config, a C++20 compiler, Wayland development libraries/protocols/scanner, EGL/GLES, xkbcommon, FreeType, HarfBuzz, Fontconfig, FriBidi, utf8proc, MD4C (including its md4c-html development library), nlohmann-json, libpng, libjpeg and sdbus-c++ 2.x. For code formatting, install the relevant tools from the [formatter table](src/tools/README.md). Language servers are optional external tools.

## Using the application

Drag the overlapping notebook tabs to reorder them; the library remembers their order. The notebook-plus button to the left creates a notebook. The page-plus button at the right creates a note in the current notebook. When tabs overflow, scroll over the strip or use Ctrl+Tab / Ctrl+Shift+Tab to select and reveal a notebook.

The note toolbar uses icons with hover labels and accessible names. The settings gear contains Theme, Keyboard shortcuts and Format as you type; Ctrl+T and F1 still work directly.

| Action | Shortcut |
| --- | --- |
| New entry in the selected notebook | Ctrl+N |
| New notebook | Ctrl+Shift+N |
| New standalone source file | Ctrl+Alt+N |
| Next/previous notebook | Ctrl+Tab / Ctrl+Shift+Tab |
| Save a revision checkpoint | Ctrl+S |
| Open scratch | Ctrl+J |
| Source/Markdown preview | Ctrl+P |
| Search all notes / find in current note | Ctrl+F / Ctrl+Shift+F |
| Replace all in current note | Ctrl+Shift+H |
| Close window / quit application | Ctrl+W / Ctrl+Q |
| Rename title | F2 |
| Check current block / format all code blocks | F5 / F6 |
| Apply the displayed formatting or restore preview | Ctrl+Enter |
| Copy current code block without fences | Ctrl+Alt+C |
| Language-server check / format | Ctrl+F5 / Ctrl+F6 |
| Toggle automatic language-server diagnostics | Ctrl+F7 |
| Revision history | Ctrl+H |
| Reload from disk | Ctrl+R |
| Paste as a labelled code block | Ctrl+Shift+V |
| Cancel an attachment import | Escape |
| Light/dark theme | Ctrl+T |
| Text size | Ctrl+plus / Ctrl+minus |
| Help | F1 |

The editor supports selection, drag autoscroll, copy/cut/paste, grouped undo/redo, indentation, wrapping, Unicode grapheme and word navigation, bidirectional text and input-method composition. Source text is authoritative; preview does not reserialize the document. Image and file clipboard payloads become attachments with relative Markdown links. PNG and JPEG are displayed in preview. Dropping local files imports them without modifying the originals. Imports show progress and can be cancelled with Escape or Cancel import; completed files remain linked and partial copies are removed.

Preview follows heading fragments within a note and across local notes, including percent-encoded Unicode headings. Repeated headings receive numeric suffixes. Home/End, Page Up/Down and arrow keys scroll preview.

F6 formats every labelled code fence on the page, using each block’s language, and opens a change preview. It also formats standalone source files. Apply accepts all changes as one undoable edit. Supported languages are JavaScript/TypeScript (including JSX/TSX), Rust, C/C++, Zig, Nix, Bash, Lua and Python. Unlabelled or unsupported blocks, and blocks whose formatter fails, remain unchanged with an explanation; other blocks can still format. Checks and formatting also work inside fenced blocks nested in lists and quotes, preserving the surrounding Markdown. Diagnostics jump to their source positions and show details on hover. Code tools never execute the pasted program. See [tool configuration](src/tools/README.md) for adapters, servers and project context.

Enable **Settings → Format as you type** to apply formatting automatically after a one-second typing pause. It is off by default and remembered per library. The main and scratch windows share one formatting job for a shared note. Newer edits discard stale results, caret and selection positions are remapped, and undo/redo does not immediately trigger formatting again. Input-method composition and mouse selection defer formatting. Ctrl+F6 remains the explicit language-server action for the block at the cursor.

Scratch entries autosave like other notes. Closing flushes pending edits, and reopening resumes the last scratch entry. The Save to selector changes the current capture's notebook, saving and moving an existing entry while preserving its identity and relative links. New starts another entry in the selected notebook. Journal remains the default destination. Scratch preferences use a library-relative path, so moving the complete library preserves the last entry; older absolute-path preferences migrate automatically. Save errors keep the window open and visible; conflicts preserve local content in recovery files. Back up the whole library, including `.notaker`, to retain revision history. Libraries can also be tracked with Git; commit notes, attachments, identities and native history together. See the [Git compatibility notes](docs/storage.md#git-repositories) before using branch checkouts. See [storage and recovery](docs/storage.md).

## Compositor rules

The stable Wayland app IDs are:

- `notaker` for main windows.
- `notaker-scratch` for scratch windows.

They are set before mapping and never depend on the note title. Both windows may belong to the same process. Match the app ID, not a PID or title. See [Umbriel and niri examples](docs/compositor-rules.md).

## Themes

Ctrl+T switches the baseline light/dark palette. Override individual semantic colours in the library's `.notaker/theme.json`:

```json
{
  "background": "#151a23",
  "panel": "#1c2330",
  "raised": "#293447",
  "text": "#eeeae2",
  "muted": "#9aa8bb",
  "accent": "#80d9bd",
  "selection": "#355368",
  "error": "#ffa29b",
  "keyword": "#9ebfff",
  "string": "#a8d9a2",
  "number": "#e5bd84",
  "type": "#c7adeb"
}
```

Omitted roles retain their baseline values. The file reloads when changed; invalid updates retain the previous palette. Removing it restores the baseline. Theme files, UI preferences and tool settings are readable JSON.

## Development

[PLAN.md](PLAN.md) records the architecture, milestones and acceptance criteria. The modules isolate storage, documents and tools from the native platform. [THIRD_PARTY.md](THIRD_PARTY.md) records Rummage provenance and dependencies; vendored source retains its original license.

The tests cover document operations, Unicode editing, storage/recovery/conflicts, Git history round trips and live checkouts, Markdown source mapping, subprocess limits and cancellation, and language-server framing/coordinates. Native render checks and isolated compositor tests live in `src/platform/tests` and `tests`. See [validation results and screenshots](docs/validation.md) for reproducible desktop, upgrade, fault and performance checks. The default development shell adds no code formatters. `nix develop .#formatter-validation` provides them explicitly for integration tests. The optional `nix develop .#desktop-validation` shell adds those tools plus independent clipboard, compositor, input-method and accessibility clients for testing; they are not application dependencies.

```sh
cmake -S . -B build-asan -G Ninja -DNOTAKER_SANITIZERS=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build-asan -j 4
ctest --test-dir build-asan --output-on-failure
```

This is an initial implementation. Linux/Wayland is the implemented backend; Windows, macOS and X11 require additional platform work. Source editing plus preview is the initial editing model. No cloud service or proprietary note database is required.
