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

The initial library is `~/Documents/NoTaker`. Settings remembers a different location for future launches; `--library` overrides that default for one launch. Launches for the same library share one process, while main and scratch windows remain independent. `notaker --help` lists command-line options. The application needs a Wayland compositor and OpenGL ES 3.0; core tests can build without a display using `-DNOTAKER_GUI=OFF`.

`nix build` builds the native application; `./result/bin/notaker` starts it. Markdown parsing, preview and syntax highlighting are built in. Code formatters and language servers are supplied by the system and invoked from `PATH` or explicit tool configuration; none are bundled, downloaded or installed by NoTaker. `.#minimal` is a compatibility alias for the same package. CMake installation also installs separate main and scratch desktop entries and an icon:

```sh
cmake --install build --prefix ~/.local
```

For a non-Nix build, install CMake, Ninja, pkg-config, a C++20 compiler, Rust/Cargo (for the built-in Syntect highlighter), Wayland development libraries/protocols/scanner, EGL/GLES, xkbcommon, FreeType, HarfBuzz, Fontconfig, FriBidi, utf8proc, MD4C (including its md4c-html development library), nlohmann-json, libpng, libjpeg and sdbus-c++ 2.x. Cargo downloads pinned highlighting dependencies on the first non-Nix build. For code formatting, install the relevant tools from the [formatter table](src/tools/README.md). Language servers are optional external tools.

## Using the application

Drag the overlapping notebook tabs to reorder them; the library remembers their order. The notebook-plus button to the left creates a notebook. The page-plus button at the right creates a note in the current notebook. When tabs overflow, scroll over the strip or use Ctrl+Tab / Ctrl+Shift+Tab to select and reveal a notebook.

Controls use an accent-tinted glass finish, with soft reflections, fine borders and distinct hover and selected states in both light and dark themes. The note toolbar uses icons with hover labels and accessible names. The settings gear in either window opens a full dialog; Ctrl+, also opens it.

Settings has four sections:

- **Library** opens an existing or new notes folder, or moves the current library to a new or empty folder. Moves include notes, attachments, settings and history; the original folder is kept as a backup. Pending edits save before switching. The destination becomes the default only after it opens successfully.
- **Style** offers **Outline**, **Bold**, and **Duotone** icon samples, automatic formatting, and the colour/transparency editor.
- **History** limits revisions per note by count, age in days, or both. Zero means unlimited. Old revisions are deleted when that note next checkpoints; its newest revision is always retained. Notes, attachments and recovery copies are unaffected.
- **Keys** lets you select an action and press its new shortcut. Duplicate bindings and reserved editing shortcuts are rejected. Escape cancels capture, Backspace disables the action's binding, and Restore default shortcuts resets the list. Toolbar hints update to match. Text-editing and dialog keys retain their standard meanings.

**Save settings** applies changes to both windows and remembers them per library; **Cancel** discards the draft. The colour editor has its own Save/Cancel controls. Dialog content scrolls in compact windows; Tab and Enter activate controls, arrows/Page Up/Page Down scroll, Ctrl+S saves, and Escape cancels. F1 opens the Keys section. The following table lists the default shortcuts.

New notes get a suggested title from their first line. Click the title or **Edit title** beside it in either the main or scratch window to change it (F2 also works). Press Enter to save or Escape to cancel. Title changes save with any pending text edits and remain independent of the note body.

| Action | Shortcut |
| --- | --- |
| New entry in the selected notebook | Ctrl+N |
| New notebook | Ctrl+Shift+N |
| New standalone source file | Ctrl+Alt+N |
| Next/previous notebook | Ctrl+Tab / Ctrl+Shift+Tab |
| Save a revision checkpoint | Ctrl+S |
| Open scratch | Ctrl+J |
| New embedded task | Ctrl+Alt+T, or `::task` then Space |
| Task list / calendar | Ctrl+Shift+T / Ctrl+Shift+D |
| Source/Markdown preview | Ctrl+P |
| Edit formatted / read-only preview | Ctrl+Shift+P |
| Bold / italic selected formatted text | Ctrl+B / Ctrl+I |
| Add, edit or remove a selected text link | Ctrl+K |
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
| Keyboard shortcuts / settings | F1 / Ctrl+, |

The editor supports selection, drag autoscroll, copy/cut/paste, grouped undo/redo, indentation, wrapping, Unicode grapheme and word navigation, bidirectional text and input-method composition. Source text is authoritative; preview does not reserialize the document. Image and file clipboard payloads become attachments with relative Markdown links. PNG and JPEG are displayed in preview. Dropping local files imports them without modifying the originals. Imports show progress and can be cancelled with Escape or Cancel import; completed files remain linked and partial copies are removed.

Preview follows heading fragments within a note and across local notes, including percent-encoded Unicode headings. Repeated headings receive numeric suffixes. Home/End, Page Up/Down and arrow keys scroll preview.

Markdown checklists use `- [ ]` for pending items and `- [x]` for completed items. Click their boxes in preview or formatted editing to toggle them; undo restores the previous state. Nested items and wrapped text retain their indentation.

Press **Ctrl+Shift+P**, or choose **Edit formatted** beside the preview toggle, to type directly into formatted Markdown. This works in main and scratch windows. Prose, headings, lists, inline formatting, link labels and code text edit the original Markdown through the same autosave and undo history as source mode. Enter starts a paragraph or continues a list; Enter on an empty list item exits it. Select text and use **B**, **I**, or **Link** (Ctrl+B, Ctrl+I, Ctrl+K) to format it; an empty link destination removes the link. Formatting commands apply within one paragraph. Images and tables provide an **Edit in Source** control; the read-only preview still displays them normally. Ctrl+P returns to the source with the corresponding selection.

Valid embedded `task` blocks appear as task buttons in both preview and formatted editing, showing their title, completion state, date and blocked state. Click a button to open the existing task modal; Save updates that block and Cancel leaves it untouched. Tab selects embedded controls in formatted editing and Enter activates them. Malformed task blocks remain visible as code so their source can be repaired. The editable files and task format are unchanged.

F6 formats every labelled code fence on the page, using each block’s language, and opens a change preview. It also formats standalone source files. Apply accepts all changes as one undoable edit. The first-run scan offer and Settings → Code → Scan for formatters add installed tools to an initially empty list. You can also add a stdin/stdout formatter command for any language; scans preserve your existing choices. Built-in formatter adapters cover JavaScript/TypeScript (including JSX/TSX), Rust, C/C++, Zig, Nix, Bash, Lua and Python. Unlabelled or unsupported blocks, and blocks whose formatter fails, remain unchanged with an explanation; other blocks can still format. Checks and formatting also work inside fenced blocks nested in lists and quotes, preserving the surrounding Markdown. Diagnostics jump to their source positions and show details on hover. Code tools never execute the pasted program. See [tool configuration](src/tools/README.md) for adapters, servers and project context.

Enable **Settings → Style → Format as you type** to apply formatting automatically after a one-second typing pause. It is off by default and remembered per library. The main and scratch windows share one formatting job for a shared note. Newer edits discard stale results, caret and selection positions are remapped, and undo/redo does not immediately trigger formatting again. Input-method composition and mouse selection defer formatting. Ctrl+F6 remains the explicit language-server action for the block at the cursor.

Scratch entries autosave like other notes. Closing flushes pending edits, and reopening resumes the last scratch entry. The Save to selector changes the current capture's notebook, saving and moving an existing entry while preserving its identity and relative links. New starts another entry in the selected notebook. Journal remains the default destination. Scratch preferences use a library-relative path, so moving the complete library preserves the last entry; older absolute-path preferences migrate automatically. Save errors keep the window open and visible; conflicts preserve local content in recovery files. Back up the whole library, including `.notaker`, to retain revision history. Libraries can also be tracked with Git; commit notes, attachments, identities and native history together. See the [Git compatibility notes](docs/storage.md#git-repositories) before using branch checkouts. See [storage and recovery](docs/storage.md).

## Embedded tasks

Type `::task` (or `::Task::`) and press Space in a Markdown note to open task creation. Enter also works. The command is ignored inside code. Ctrl+Alt+T creates a task at the end of the current note. Give it a title, write Markdown in the multiline Description field, optionally set a target date, then choose Create task (Ctrl+Enter). Check Has prerequisites to reveal the task picker. T and D edit title and date when the description is not focused; Tab focuses the description and Ctrl+Tab leaves it. Escape cancels without removing a typed command. Compact dialogs scroll when needed, with icon-only controls.

The **Tasks** and **Calendar** buttons open library-wide views. Each task occupies one line with its checkbox, title, date and pencil action. Click the row to open its source note at the task; the checkbox toggles completion without navigating. Drag the grip to reorder priority, or use the pencil to edit the task and its optional prerequisites. Filters show active, completed, blocked or undated tasks. Incomplete prerequisites block completion; dependency cycles and missing or duplicate IDs are reported. Deleting a source note removes its tasks from the list and can leave visible missing dependencies.

Priority and dates are independent. A high-priority task can be due weeks away. Selecting a calendar day shows that day's tasks in the same priority order as the main list. Dragging a task onto a day changes only its target date. Edit the date or clear it to remove the target; targets are date-only planning markers, with overdue highlighting. There are no notifications, recurring schedules or calendar service connections.

Tasks live in readable fenced `task` blocks inside their source notes. List edits use the same autosave, conflict protection and native history as note edits. Undo/redo in the task view reverses task actions, including a reorder spanning multiple notes, after checking that the affected notes still match. Source editing retains ordinary per-note undo. Restoring a note revision also restores its tasks. The index is rebuilt from notes and open drafts, with no separate task database. See the [task format](docs/storage.md#embedded-task-format).

## Compositor rules

The stable Wayland app IDs are:

- `notaker` for main windows.
- `notaker-scratch` for scratch windows.

They are set before mapping and never depend on the note title. Both windows may belong to the same process. Match the app ID, not a PID or title. See [Umbriel and niri examples](docs/compositor-rules.md).

## Themes

Open **Settings → Style → Colours and transparency** to choose **Dark**, **Light**, or a saved colour set. Click a colour row to edit its `#RRGGBB` value. Colour and opacity edits are previews until you press **Save** (or Ctrl+S). Saving an edited builtin asks for a name; saving an existing custom set updates it. **Save as…** saves a separate named copy. **Cancel** or Escape discards unsaved edits; choosing another set also discards the current preview. **Delete colour set** removes the selected custom set immediately and falls back to its builtin base. Dark and Light cannot be deleted. Ctrl+T switches between the builtin light/dark palettes.

Use **Background opacity** to enter a percentage, adjust the slider, or use the minus/plus controls. 100% is opaque; lower values reveal the desktop through the note, header and sidebar backgrounds. Text, buttons and dialogs stay opaque for readability. Main and scratch share the selected colour set and opacity. Compositor blur is separate from this setting.

Colour sets are saved in the library's `.notaker/theme.json` and can also be edited as ordinary JSON:

```json
{
  "version": 1,
  "active": "Evening",
  "sets": {
    "Evening": {
      "base": "dark",
      "opacity": 0.85,
      "colors": {
        "background": "#151A23",
        "panel": "#1C2330",
        "raised": "#293447",
        "text": "#EEEAE2",
        "muted": "#9AA8BB",
        "accent": "#80D9BD",
        "selection": "#355368",
        "error": "#FFA29B",
        "keyword": "#9EBFFF",
        "string": "#A8D9A2",
        "number": "#E5BD84",
        "type": "#C7ADEB"
      }
    }
  }
}
```

Omitted colour roles retain the set's dark/light base values. Existing flat colour files load as a Custom set; the named format is written when you save a theme setting. Files reload after external edits; invalid files leave the previous appearance active. Removing the file restores the baseline. Settings save atomically, and failures are shown in the status bar.

## Development

[PLAN.md](PLAN.md) records the architecture, milestones and acceptance criteria. The modules isolate storage, documents and tools from the native platform. [THIRD_PARTY.md](THIRD_PARTY.md) records Rummage provenance and dependencies; vendored source retains its original license.

The tests cover document operations, Unicode editing, storage/recovery/conflicts, Git history round trips and live checkouts, Markdown source mapping, subprocess limits and cancellation, and language-server framing/coordinates. Native render checks and isolated compositor tests live in `src/platform/tests` and `tests`. See [validation results and screenshots](docs/validation.md) for reproducible desktop, upgrade, fault and performance checks. The default development shell adds no code formatters. `nix develop .#formatter-validation` provides them explicitly for integration tests. The optional `nix develop .#desktop-validation` shell adds those tools plus independent clipboard, compositor, input-method and accessibility clients for testing; they are not application dependencies.

```sh
cmake -S . -B build-asan -G Ninja -DNOTAKER_SANITIZERS=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build-asan -j 4
ctest --test-dir build-asan --output-on-failure
```

This is an initial implementation. Linux/Wayland is the implemented backend; Windows, macOS and X11 require additional platform work. Source mode, preview and formatted text editing share ordinary Markdown files. No cloud service or proprietary note database is required.
