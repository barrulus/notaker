# NoTaker implementation plan

NoTaker is a local-first desktop notebook and journal with a small scratch window, Markdown and code editing, visible code checks, and readable files on disk. Build it in C++20 with a custom UI derived from selected Rummage components. Deliver Linux/Wayland first, with explicit boundaries for later platform backends.

The implementation and gap-completion work are present. The design and acceptance criteria below record the agreed scope; [validation notes](docs/validation.md) distinguish measured results from checks requiring a physical desktop or human acceptance.

## Implementation status — 2026-12-03

- Foundation: C++20/CMake/Nix build, attributed Rummage platform subset, Wayland/EGL/GLES rendering, MD4C, utf8proc and FriBidi. No Qt/GTK runtime dependency.
- Documents and storage: piece-table editing, grouped undo, Unicode selection, ordinary Markdown/source files, atomic saves, conflict recovery, immutable timestamped revisions, Git-compatible history files and identity reloads, attachment import and recoverable trash.
- Application: journal date groups, notebook tabs, background discovery/search, source editing and Markdown preview with local heading navigation, rename/move, revision diff/restore, light/dark/custom themes and remembered window sizes. Imports show progress and support cancellation; the editor supports drag autoscroll and diagnostic hover details.
- Scratch: shared document sessions, autosave/close/reopen, launch forwarding and separate pre-map `notaker-scratch` identity. An isolated Umbriel test verifies separate workspaces on cold and hot launches.
- Code tools: formatter adapters for JavaScript/TypeScript/JSX/TSX, Rust, C/C++, Zig, Nix, Bash, Lua and Python; whole-page mixed-language fence formatting, opt-in formatting after a typing pause, visible diagnostics and previews, persistent stdio language servers, cancellation/restart and Unicode coordinates. The application package includes no code formatter executables; adapters invoke system tools. Markdown parsing/preview/highlighting remain built in. Zsh and Lisp are outside the default formatter set.
- Validation: release/sanitizer suites, native compositor workflows, real IBus composition and Orca navigation/typing pass the recorded checks. One upstream Orca/libatspi initiating-shortcut leak remains an explicit release limitation; physical-desktop and human accessibility acceptance remain separate. See [validation notes](docs/validation.md) for evidence and reproducible commands.

Completed gap work covers Markdown heading navigation, nested-fence tool editing, attachment-import cancellation, editor hover/autoscroll and portable scratch preferences. Release checks include fault injection, upgrade and relocation from the initial package, real clipboard and drag/drop producers, fractional-scale protocol/buffer checks, stock niri routing, and a fully discovered 10,000-note library with compositor presentation feedback. See the validation record for input-method and screen-reader interoperability and the limits of isolated desktop testing. The formatted editing extension below adds an editable projection; other OS backends remain future work.

## Dependable writing priority — 2026-12-06

The active direction is a dependable native notebook for ordinary files: capture, write, and retrieve notes without surprises. Broad OneNote feature parity is no longer the target. Freeform canvases, handwriting, OCR, PDF annotation and additional task-system features are outside the active writing milestone.

The first writing pass preserves blank-line/caret positions, multiline paste and formatting across pasted paragraphs, and source/live link affinity. Regular tables expose row/column insertion, deletion and movement with source undo and stable cell selection. Verified image syntax renders local images in Live edit with open/remove/source actions, while surrounding prose stays editable. The new writing, table and image workflows supplement the existing unit tests with pointer/render checks and an isolated desktop scenario; see the validation record.

## Formatted editing extension — 2026-12-06

Source mode remains authoritative. An opt-in formatted text editor maps rendered prose, headings, lists, inline styles, Markdown links and code text back to source ranges and uses the source document's undo/save history. Task fences render as buttons in both preview and formatted editing, opening the existing guarded task modal. Ordinary checklist controls update only their source marker. Regular Markdown tables support cell editing, keyboard navigation and row insertion; images and unsupported table structures retain explicit source-edit controls and normal rendering in preview.

Acceptance includes exact preservation of unrelated Markdown and unknown task fields; source/format mode round trips; task modal save/cancel and stale-source protection; checkbox undo; grapheme-boundary edits, escaped text, input-method composition, list continuation and aligned wrapping. Formatting commands initially operate within one paragraph. See `formatted_editor`, the offscreen editor test, and `tests/formatted_smoke.py` for automated coverage.

## Notebook organisation extension — 2026-12-06

Notebook folders now expose sections, manually ordered pages and collapsible subpages. Parent relationships use stable note IDs in existing metadata sidecars; section membership follows the file's folder. Explicit notebook/section creation writes small hidden markers so empty folders survive Git. Notebook tab order is portable content metadata, with legacy window-state order read as a fallback.

The interface supports creating sections and subpages, promoting/nesting pages, moving siblings, and moving whole page subtrees between sections/notebooks. Missing parents and externally introduced cycles remain visible in the tree. Reorganisation preserves note text; subtree moves retain relative links through the existing recoverable move transaction. No cloud service or built-in Git transport is introduced. Freeform canvases, image manipulation and PDF annotation remain outside the active roadmap.

## Task prototype extension — 2026-12-04

Embedded tasks are implemented as readable fenced blocks in Markdown notes, indexed across the library and open drafts. Inline `::task` / `::Task::` followed by Space (or Enter) opens creation; forms edit titles, date targets and prerequisites. The task list supports completion, manual priority ordering, source-note navigation, dependency details and filters. A month/day calendar groups by target date while retaining priority order within each day. Dates and priority are independent.

Task changes share document undo, atomic note saves, native revision history and external-edit recovery. The app rejects dependency cycles and completion with unfinished prerequisites. No notification service, recurring scheduler or calendar protocol is added. Git remains an external folder workflow; there is no repository setup, auto-commit or Git status UI. See README and storage documentation for use and data format, and validation notes for tested scope.

## Agreed direction and proposed defaults

The agreed constraints are no TypeScript, Electron, Qt, or GTK; ordinary portable data files; Linux first while keeping portability; and a custom interface following Rummage's approach. Use focused libraries for graphics, fonts, parsing, and Unicode rather than an external widget toolkit.

Proposed defaults for the first version:

- C++20, CMake, Ninja, and a reproducible Nix development environment.
- Markdown source editing, rendered preview and opt-in formatted text editing; the document source stays authoritative.
- One library directory, containing a journal, notebook folders, attachments, and readable revision history.
- One Markdown file per journal entry, grouped by day in the interface. Notebook notes are separate documents. An aggregate timeline can show both without duplicating files.
- A single process owns a library's write operations. Main and scratch windows share document state.
- Local formatters and linters run on demand first; continuous language-server diagnostics follow.
- No account, server, network access, or Git installation required for normal use.

## Everyday workflow

The main window has notebook tabs across the top, a note list on the left, and the active document in the remaining space. Journal is a persistent tab with entries grouped by date. Each notebook tab remembers selection and scroll position. Search covers note names and contents across the library. A collapsible lower panel displays code diagnostics; preview can appear alongside the editor or replace it.

New journal entry creates a dated entry; new notebook note creates a file in the selected notebook. Blank, untouched documents do not create clutter. Titles can change without changing document identity. Rename and move operations update affected internal relative links.

Scratch mode opens a compact, resizable window with minimal controls. The first edit creates an entry in the selected notebook (Journal by default) and subsequent edits save to that entry. A notebook selector saves/moves the current capture without changing its identity. New entry finishes the current entry and starts another in the selected notebook; closing flushes pending edits. Reopening resumes the last scratch entry unless a new one is requested. A main-window view of the same entry shares changes immediately. Initial scope is one scratch window, with simultaneous main-window editing sharing the same undo history.

The scratch window must have a different, stable Wayland app ID from the main window so that window rules in Umbriel, niri and other compositors can place it in a scratch workspace independently. Use `notaker` for main windows and `notaker-scratch` for scratch windows. Set the appropriate app ID before the window is first mapped, and preserve it throughout that window's lifetime. Window titles, note names, notebook names and document changes must not affect it. This is a per-window identity requirement; main and scratch windows may share one process.

Provide `notaker --scratch` for a compositor shortcut and a separate scratch desktop launcher. Keep desktop entry basenames aligned with the app IDs (`notaker.desktop` and `notaker-scratch.desktop`). Launching scratch mode while the main application is running must create or activate the scratch window with the scratch identity. Document both stable IDs for compositor rule authors. Remember size; workspace assignment, placement and always-on-top behaviour belong to compositor rules. Do not make a globally available hotkey or arbitrary window positioning a prerequisite for capture.

## Rummage reuse boundary

Reference checkout: `../rummage`, inspected at commit `a3879b75adba706d48fb377ec5f41773e73c9aaf`. Implementation must record the actual source revision and any local differences when copying components.

| Component | Reuse approach | Work needed for NoTaker |
| --- | --- | --- |
| Wayland display, windows, EGL and GLES renderer | Adapt selected `src/ui` code | Separate platform handles from application interfaces; give main and scratch windows independent lifetimes |
| FreeType, HarfBuzz and font fallback | Reuse font and glyph rendering concepts/code | Add document line layout, grapheme boundaries, bidirectional layout and caret mapping |
| Clipboard and drag and drop | Reuse asynchronous MIME transport | Add paste policy for text, URLs, image bytes and file URI lists; attachment storage is new |
| Input methods | Adapt text-input-v3 integration | Support surrounding-text windows and selections in large multiline documents |
| Palette and syntax colours | Adapt semantic roles and reload behaviour | Remove file-manager-specific settings; add note, code and diagnostic roles |
| Event loop and workers | Reuse Linux implementation selectively | Isolate Linux eventfd, timerfd and file-watching dependencies |
| Accessibility | Adapt existing tree and AT-SPI integration | Expose document text, selection, caret and edit actions accurately |
| Markdown view and selection | Reuse rendering/selection ideas | Current presentation data drops URLs and image resources; replace it with a source-aware representation |
| Existing tests | Bring across relevant tests with reused code | Add coverage for changed contracts and editor behaviour |

Rummage's single-line TextField is not the document editor. Its code-point cursor movement and full-string undo snapshots must not define document-scale behaviour. The current Markdown parser/view is a bounded preview implementation, not a Markdown conformance specification.

Keep a small, attributed copy of the required components inside NoTaker initially. Preserve original notices and document local changes. Do not copy the entire file manager or link its full UI target unchanged: that target pulls in SVG and image modules with additional dependencies. Audit the resulting dependency graph, including optional file dialogs, for Qt/GTK. Extract a shared library later only if both applications benefit from a stable common interface.

## Application structure

| Module | Responsibility |
| --- | --- |
| `core` | Jobs, cancellation, settings, commands and shared types |
| `platform` | Windows, input, clipboard, process launch, file watches and desktop integration; Wayland implementation first |
| `render` | Drawing, font shaping, glyph caching, image textures and palette application |
| `document` | UTF-8 source buffer, edits, undo/redo, document versions and source coordinates |
| `editor` | Wrapping, viewport layout, caret/selection, search, syntax styling and diagnostics |
| `markdown` | Parsed source ranges, blocks, links, image references and preview layout data |
| `storage` | Library discovery, atomic writes, attachment import, revision history and recovery |
| `tools` | Formatter/linter adapters and later LSP transport and lifecycle |
| `app` | Notebook tabs, journal, scratch window, search, preferences and command routing |

Document, storage, and tool logic must be testable without a display. UI mutations occur on the UI thread; disk operations, parsing and tools run off that thread with versioned results. Stale parse or tool results cannot overwrite newer edits. Do not expose Wayland objects in document or storage APIs.

## Portable storage and save semantics

Proposed library layout:

```text
Notes/
  Journal/2026/12/2026-12-03_121500-a7f2.md
  Notebooks/Work/meeting-notes.md
  Notebooks/Programming/parsing.md
  Notebooks/Programming/example.cpp
  attachments/a81c/screenshot.png
  .notaker/library.json
  .notaker/metadata/
  .notaker/history/<document-id>/
  .notaker/recovery/
  .notaker/trash/
```

Notes and journal entries are ordinary UTF-8 Markdown. Original attachment bytes and normal programming-language extensions remain intact. Use relative Markdown links, with proper path escaping. Notebook membership comes from folders, so opening the library in a file manager remains useful. The `.notaker` directory is part of the library backup; its history is user data, not a disposable cache.

New Markdown notes carry a small YAML front matter block with `id`, `title`, `created`, `modified`, and `kind`. Use UTC timestamps with explicit timezone information; show them in local time. Generated journal file names include a collision-resistant suffix, while document identity uses a full stable ID. Existing Markdown without metadata remains valid. Preserve unknown front matter, line endings, and unrelated source formatting. Never inject metadata into source code; use documented JSON sidecars keyed by stable identity. Detect duplicated IDs rather than silently combining documents.

History contains immutable snapshots in the original file format plus JSON revision metadata recording document ID, revision ID, timestamp, previous revision, source path, content hash, and reason. Restoring a version creates a new revision. Timestamps describe observed save checkpoints, not every keystroke and not a tamper-proof audit trail.

Autosave and history checkpoints are separate. Proposed timing: autosave after 750 ms of inactivity, with a five-second maximum dirty interval during continuous typing. Create history checkpoints on explicit save, document departure, formatting/fix application, and after 30 seconds of editing inactivity when content changed. Keep the previous durable version in a recovery slot during autosave replacement; permanent history snapshots follow the checkpoint policy above. Closing flushes pending writes; a failed save leaves the document dirty and visibly reports the failure. Do not prune history automatically in version one.

Writes use a temporary sibling file, flush, atomic replacement and parent-directory durability where supported. Maintain a recoverable record for incomplete multi-file operations. Attachment import must become durable before the note begins referring to it. A process killed before the next completed save may lose that pending interval; the interface must distinguish saved from saving and failed states.

Detect changes made by external editors using watcher events and content/version checks. Reload clean documents; preserve both versions for dirty-document conflicts. Treat external renames and deletions explicitly. A per-library application lock prevents two NoTaker writers; it does not replace external-change detection. Move deleted notes into recoverable trash and retain referenced attachments.

Search starts with background scanning and in-memory indexing. Add a rebuildable SQLite cache only if measurements justify it. Store disposable indexes in the application cache directory. Notes, attachments, metadata and revisions must remain usable without that index or NoTaker itself.

## Editing and content behaviour

[Ropey](https://github.com/cessen/ropey) was reviewed as an editor-buffer reference: it offers Unicode-safe rope editing and cheap shared snapshots. These are useful future implementation ideas for large documents and background reads. Ropey does not supply Git history; the current C++ piece table remains while disk revisions and Git interoperability are handled by storage.

Use a piece-table document buffer with a line index and operation-based undo history. Track source positions in UTF-8 bytes, user movement at grapheme boundaries, and explicit conversions to language-tool coordinates. Layout only visible paragraphs plus a small margin; keep wrapping/layout caches invalidatable by document version and style.

The editor must support multiline selection, shift navigation, word movement, Home/End and page navigation, mouse drag autoscroll, copy/cut/paste, search/replace, indent/unindent, and undo/redo with sensible typing groups. Composition text remains separate until committed. Validate combining characters, emoji sequences, CJK composition and mixed right-to-left text, rather than assuming HarfBuzz alone supplies all text behaviour. Select focused Unicode segmentation and bidirectional libraries in milestone 0 and integrate them during the editor milestone.

Choose a maintained CommonMark parser with the required GitHub-style extensions during the parser spike. The required subset is headings, emphasis, lists, task lists, quotes, fenced code, tables, links and images. Keep source unchanged when unsupported markup is encountered. Native preview must retain link destinations and resolve local attachment resources without executing embedded HTML or fetching remote images automatically.

Paste policy is deterministic and offers explicit alternatives: file lists import attachments; image data saves an image; text inserts text; paste-as-code creates an appropriately fenced block with a selected language. URLs can be inserted as Markdown links. Browser HTML may be offered as converted Markdown once conversion is available, with plain text always available. Copy code excludes fence markers through a dedicated block action. Attachment import is cancellable and reports missing files or storage failures.

## Visible code checks

The formatter set uses Biome for JS/TS/JSX/TSX, rustfmt for Rust, clang-format for C/C++, zig fmt for Zig, nixfmt for Nix, shfmt for Bash, StyLua for Lua and Ruff for Python. Executables are installed independently by the user or system package manager and run on demand. The application never bundles or downloads code formatters; only the Markdown engine is built in. Custom stdin/stdout command adapters extend language support. Python checking uses Ruff, with language-server diagnostics available separately. Missing tools produce a useful setup message; checks never imply that code has been executed or proved correct.

Adapters support standalone source files as well as fenced blocks. Each fenced block has a language, source range and document-version association. Show Check and Format actions, inline diagnostic indicators, hover details and a problems list with click-to-jump navigation. Formatting provides a change preview and applies as one undoable edit. Show tool name, status and errors distinctly from an empty successful diagnostic result.

Run configured executables with argument arrays, bounded output, cancellation and timeouts. Do not interpret pasted text as shell commands. Temporary files preserve language extensions; optional project context is selected explicitly. Partial snippets may be formattable but lack enough context for semantic checking, which the result view should explain.

Reject results for changed documents or blocks. Map block-local ranges back through indentation, fences and Unicode conversions. F6 formats all labelled fences independently, preserves prose and applies accepted changes as one undoable document edit. Unknown blocks and formatter failures remain unchanged while other blocks can succeed. Optional formatting after a one-second typing pause shares this path and preserves caret/selection positions; undo/redo does not retrigger it. Arbitrary multi-file edits are outside the adapter contract.

After adapters work, add LSP over stdio for standalone code files, then virtual documents for fenced snippets. Negotiate position encoding, handle incremental changes and server restarts, and load servers only when required. Full project-aware C++ diagnostics belong here, with explicit compilation context.

## Implementation milestones

| Milestone | Deliverable | Exit criteria |
| --- | --- | --- |
| 0 — Foundation audit | Minimal C++ build, attributed Rummage source selection, platform interfaces, dependency inventory and storage schema draft | Clean build; a custom window draws text and responds to input; no Qt/GTK dependency; chosen Markdown/Unicode library APIs validated |
| 1 — Durable text editing | Multiline source editor plus storage, autosave, recovery and revision backend | Save/reopen preserves source; undo survives complex edit sequences within a session; fault tests preserve last durable data; Unicode navigation and composition work |
| 2 — Journal and notebooks | Notebook tabs, chronological journal, create/rename/move/trash, background search and revision diff/restore UI | A library created entirely in the UI remains understandable externally; external-edit conflicts preserve both versions; restored versions produce new history |
| 3 — Scratch capture | Small independent window sharing the journal document and save service, with app ID `notaker-scratch` distinct from `notaker` | Launch, type, close, reopen and restart retain completed saves; opening the same entry in both windows cannot cause divergent buffers; keyboard-only capture works; compositor rules route scratch to a scratch workspace without moving the main window, both on cold launch and with the main app already running |
| 4 — Markdown and attachments | Native preview, fenced-code highlighting, image/file paste and drag/drop | Screenshots, file lists, links and code paste correctly; files round-trip unchanged; relative links survive moves; preview never rewrites source |
| 5 — Visible tooling | Initial formatter/linter adapters, diagnostics, change preview and undo | Diagnostics point to the correct block positions; tool failures are visible; stale results are discarded; Unicode range mapping and cancellation pass |
| 6 — Daily-use release | Full theme controls, accessibility validation, packaging and performance tuning | All ten requirements exercised end to end; idle work stays bounded; keyboard and screen-reader workflows tested; clean installation and upgrade preserve data |
| 7 — Language servers | Standalone-file LSP followed by fenced-block virtual documents | Restart/error handling, encoding negotiation, stale edits and project context work without blocking typing |

Basic colours and accessibility hooks are built from milestone 0; milestone 6 completes their user-facing controls and verification. Milestone 5 satisfies visible code checking without requiring milestone 7. The first usable private build is milestone 3, while the first release covering all ten requirements is milestone 6.

## Validation and performance

Prioritise behaviour with data-loss or editor-correctness consequences. Use deterministic document/edit tests, storage fault injection, parser fixtures and fake tool processes. Carry relevant Rummage tests with reused components. Use a headless Wayland compositor for window integration checks and real desktop sessions for clipboard interoperability, input methods, fractional scaling, focus and accessibility.

Storage failure cases include process termination during writes, full disk, permissions failures, external edits during save, attachment import interrupted before note update, duplicate identities, restore, trash and library relocation. Test both save acknowledgement and subsequent restart, rather than merely observing a successful write call.

Proposed performance targets, to be calibrated against a recorded reference machine in milestone 0:

- Warm main-window startup below one second; warm scratch activation below 300 ms when the process is running.
- No continuous redraw or busy polling while idle; idle CPU below 1% of one core in a settled session.
- Below 150 MiB resident memory for an ordinary text-only session, excluding external language tools; report image-cache and tool memory separately.
- 95th-percentile input-to-frame latency below 33 ms with a 1 MiB document.
- A 10,000-note library remains interactive while discovery and search indexing run in the background.

These remain reference targets, with current observations in [validation notes](docs/validation.md). Small-library RSS is below 150 MiB; the fully loaded 10,001-note/1 MiB stress case uses more memory and is reported separately. Compositor presentation feedback measures input delivery to a virtual output, not physical keyboard-to-display latency. Larger documents may use a simplified preview/highlighting mode, but must never be silently truncated on save.

## Scope boundaries and remaining choices

Version one excludes built-in cloud sync, collaboration, mobile clients, plugins, code execution, PDF editing and encryption management. Ordinary folders remain compatible with the user's backup and sync tools, with conflicts handled as external edits. Windows/macOS implementations and an X11 backend are later work; keeping interfaces portable does not make the first build cross-platform.

The formatted editing extension uses source-to-display mapping and syntax hiding on the same document model. Tables, image manipulation and arbitrary multi-paragraph style changes remain source-mode operations; they are not silently reserialized through a separate rich-text format.

Other implementation choices have explicit decision points: Markdown and Unicode libraries in milestone 0, checkpoint timing after normal usage in milestone 3, and SQLite indexing only after search measurements. Do not introduce a general-purpose GUI framework or plugin system while building the first application.

Further work should start with daily-use feedback and the physical-desktop/human acceptance checks identified in the validation record. The Rummage reference checkout remains unchanged.
