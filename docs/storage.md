# NoTaker storage and recovery

A library is an ordinary directory. Back up the entire directory, including `.notaker`, to retain revision history and recovery copies. NoTaker needs no server or Git repository to read or save notes.

New libraries include a root `README.md` containing a self-contained [format and recovery guide](library-readme.md), embedded in the application at build time. It explains note metadata, tasks, sidecars, history, attachments, settings, recovery and Git backup boundaries without requiring NoTaker. Initialization preserves any existing `README.md`; reopening an existing library does not add, recreate or update it.

## Files and identity

```text
Notes/
  README.md
  Journal/YYYY/MM/<timestamp>-<id-prefix>.md
  Notebooks/<notebook>/<title>.md
  Notebooks/<notebook>/<section>/<title>.md
  attachments/<uuid>/<original-name>
  .notaker/library.json
  .notaker/notebooks.json
  .notaker/metadata/<document-id>.json
  .notaker/history/<document-id>/
  .notaker/recovery/
  .notaker/trash/
  .notaker/ui.json
  .notaker/theme.json
  .notaker/lock
```

Journal is a reserved notebook name. Other notebooks are non-hidden folders immediately below `Notebooks`; notes can also be discovered in their subdirectories. New journal entries use UTC-based paths. The interface displays timestamps in the local timezone; changing a title does not change its file path or identity.

Notebook subdirectories are sections. The notebook root appears as **Unfiled pages**; nested folder names are shown relative to the notebook. Explicit creation writes a hidden `.notaker-section.json` marker so an empty section survives Git. Explicit notebook creation similarly writes `.notaker-notebook.json`. Discovery of existing folders does not add markers.

Page hierarchy is separate from folder hierarchy: optional `parent_id` and `order` fields in each document's metadata sidecar define its parent and sibling order. The default is no parent and order 0. Parents must belong to the same notebook and section; application changes reject cycles. Missing or invalid relationships from external edits remain visible as roots in the page list. Journal keeps chronological ordering. Nesting and reordering change metadata, not note bodies or file paths. Moving a parent between sections or notebooks moves its descendants and updates links in the same recoverable move transaction. A parent with subpages must have them promoted before it can move into Journal.

`.notaker/notebooks.json` stores `{"version": 1, "order": ["Journal", "Projects"]}` after explicit tab reordering. Existing `ui.json` notebook order is read as a fallback until the portable file exists; simply opening a library does not migrate or rewrite it.

New Markdown notes contain YAML front matter with string fields `id`, `title`, `kind`, `created`, and `modified`. `kind` is `journal` or `note`. IDs are UUIDs; timestamps use UTC ISO 8601 with millisecond precision. Values written by NoTaker are JSON-quoted strings, which are valid YAML scalars. Unknown front matter fields are preserved. Existing notes without NoTaker metadata are adopted using sidecars; their content is not rewritten merely by opening them. Front matter is not added to source code.

Metadata sidecars are JSON objects containing `id`, `title`, `kind`, `created`, `modified`, `path`, and `managed_front_matter`. `path` is relative to the library root. The final flag records whether NoTaker maintains its own front matter fields. Notes and attachments remain readable without sidecars; sidecars are needed to preserve identity for files that cannot carry front matter. Duplicate document identities are reported instead of being merged silently.

The first discovery of imported files durably writes identity sidecars. Importing thousands of existing notes can therefore take time on storage with slow flushes; discovery releases the storage lock between notes so saves can interleave. Later unchanged scans only read files and metadata. The optional `notaker_storage_benchmark` build target measures 10,000-file adoption separately from warm and reopened read-only scans; it uses a temporary fixture and checks that the warm scan does not rewrite metadata.

`.notaker/library.json` contains `format_version` (currently 1), a library UUID, and a creation timestamp. The `lock` file is an advisory operating-system lock used to prevent two NoTaker writer processes from opening the same library. Its presence alone does not indicate an active process.

## Saves and revisions

The app autosaves after 750 ms of idle typing, with a five-second maximum dirty interval during sustained typing. Explicit save, leaving a note, closing, formatting, attachment insertion, and the idle checkpoint request produce historical checkpoints. An untouched blank draft creates no file. The interface reports saving, saved, or a failure; it does not treat a queued write as a completed save.

A save writes a temporary sibling, flushes its bytes, atomically replaces the note, and flushes the containing directory. Existing file permissions are retained. Creation of new attachment/history directories also flushes their parents. Before overwriting, NoTaker compares the current disk bytes with the version that was loaded or last saved.

Autosave keeps the previous durable version at `.notaker/recovery/<id>-previous<extension>`. Permanent history stores snapshots in the original file format alongside `<revision-id>.revision.json` manifests. A manifest records:

- `id`, `document_id`, and `timestamp`.
- `reason` and the monotonic per-document `sequence`.
- `path`, the snapshot filename within that history directory.
- `source_path`, relative to the library root at the time.
- `content_hash`, an FNV-1a 64-bit checksum with an `fnv1a64:` prefix.
- `previous_revision`, the prior manifest's revision ID, or an empty string.

Checksums detect accidental changes; they are not authentication. A checkpoint identical to the latest snapshot is omitted. The history panel compares the selected revision's body with current source, strips Markdown front matter for that comparison, and retains an Apply action to restore the selected body. Restore writes a new revision. When a note has moved between notebooks, the displayed/restored body resolves relative links from the revision's recorded `source_path` to the current location; the historical snapshot bytes remain unchanged. History is unlimited by default. Settings → History can set a maximum revision count and/or age in days per note (0 disables that limit). A checkpoint, including one identical to the newest revision, enforces both limits while always keeping the newest revision. Pruning removes the revision manifest before its snapshot bytes, so an interrupted cleanup cannot leave a listed revision pointing at deleted bytes. Retained snapshots and their checksums remain unchanged; predecessor references can name pruned revisions.

A process terminated during a temporary-file write can leave an unreferenced hidden temporary sibling (or an attachment `.importing` file). It does not replace the last durable note or publish a partial attachment. These leftovers are ignored on reopening and can be removed manually after confirming no import/save is running.

Data typed after the last completed save may be lost if the process or machine terminates. The autosave interval is a bounded recovery window, not a promise to persist every keystroke.

## External edits and conflicts

Recursive inotify watches cover Journal and Notebooks. Changes are debounced, discovery runs on the worker thread, and newly created directories are added to the watch set. Clean open documents reload from disk. Dirty documents retain their local text and display a conflict rather than overwriting external changes.

A conflicting save writes a separate recovery file containing the local version and leaves the external file unchanged. Further typing remains in the current editor. **Ctrl+R preserves the latest local body again before loading the disk version**, so edits made after the first conflict are not discarded without a copy. Recovery filenames include an ID and random suffix; open them directly in a text editor or copy them into a notebook.

If a file is removed externally, its open buffer is retained. Ctrl+S saves a new local copy. Ctrl+R preserves a recovery copy and closes that removed entry. Unsaved or conflicting sessions prevent silent application shutdown, including drafts no longer visible in the active tab.

## Attachments and relative links

Clipboard images are stored as image files; pasted files retain their original bytes. Each import receives a UUID directory, preventing filename collisions. File imports copy in 64 KiB chunks rather than loading the entire file into application memory. Clipboard byte imports use the same publication path. Both accept cancellation before and between chunks and immediately before publication; cancellation removes the temporary file and its empty import directory. The source file is never modified. After atomic publication has begun, a simultaneous cancellation may complete successfully. Completed attachments from an earlier file in a multi-file paste remain available if a later file is cancelled. Copying holds no library identity lock, so unrelated discovery and saves can continue. The note receives a percent-encoded relative Markdown link only after the attachment is durable. Imported files are retained if a subsequent note save fails.

Moving a note updates incoming and outgoing Markdown link destinations using MD4C source ranges. Inline links, image links, and referenced link definitions are supported; text in code fences and remote URLs are not rewritten. Escaped or multiline destinations that MD4C cannot map back to exact source ranges, and entity-encoded local destinations, are rejected before modification. Rewrite such destinations as percent-encoded URLs before moving the note.

Moves stage old/new file contents plus a `transaction.json` manifest under `.notaker/recovery/move-<uuid>/`. The manifest describes source/destination paths, before/after staging files, and updated metadata. On library opening, an interrupted commit-ready move is completed only if affected paths still contain the expected before/after data. Unexpected external edits stop recovery and retain the staged originals for manual reconciliation. Staging directories without a manifest never reached the commit-ready boundary.

Trash moves a note into `.notaker/trash/<document-id>-<uuid>/` with a JSON manifest recording its original path and deletion timestamp. The note and its attachments are not destroyed. Restore a trashed file manually to its recorded path; a dedicated trash browser is not implemented yet.

## Settings and backup boundaries

`ui.json` records light/dark preference, window sizes, and the last scratch entry path, relative to the library root. The app accepts older absolute scratch preferences and resolves their Journal- or Notebooks-relative suffix after a library move; the next settings write stores the relative form. Moving the complete library preserves scratch identity, note links, attachment bytes and revision history. Cancelling an import into a new draft can leave an empty journal entry, but never inserts links to incomplete files. `theme.json` contains named user colour sets, the selected set, and per-set background opacity. The app accepts older flat colour overrides and imports them as a Custom set; the next explicit theme save writes the named format. Colour and opacity previews do not modify saved settings; Save commits them, while Cancel discards them. Custom sets can be explicitly deleted. These are readable application settings; neither stores note bodies. The app IDs `notaker` and `notaker-scratch` are independent of document storage and remain stable for compositor rules.

Do not back up only visible `.md` files if history, source-file identity, attachments, or recovery matter. A normal complete folder backup is sufficient. Built-in cloud synchronization, encryption, and multi-writer merging are outside the current implementation.

## Git repositories

A library can be committed, cloned, and checked out with ordinary Git commands. Native history remains the snapshot files described above; NoTaker does not create Git commits, run checkout/merge commands, or modify `.git`. Git is optional at runtime. Commit the notes, attachments, `.notaker/library.json`, `.notaker/metadata`, and `.notaker/history` together to retain identities and native history after cloning. Commit `.notaker/notebooks.json` and the hidden notebook/section markers too; these preserve tab order and explicitly created empty folders.

On first opening a library with this version, NoTaker creates these support files **only if absent**:

- `.notaker/.gitignore` excludes the process lock, window preferences (`ui.json`), recovery files and temporary sibling writes under `.notaker`.
- `.notaker/history/.gitattributes` and `attachments/.gitattributes` use `* -text -filter -ident -working-tree-encoding` so checkout line-ending conversion, content filters, keyword expansion and encoding conversion do not change snapshots or original attachment bytes.

These three files should themselves be committed. Opening an older library can therefore introduce three new untracked files once. Existing support files, and any repository-root `.gitignore` or `.gitattributes`, are never overwritten; review existing rules yourself when adopting Git. More specific attributes or `.git/info/attributes` can override these defaults. Ignore rules do not remove files already tracked: stop NoTaker and remove an accidentally tracked `.notaker/lock` from the Git index before using branch checkouts. Recovery remains part of complete filesystem backups even though it is excluded from Git by default.

The identity index refreshes after metadata files are replaced by a completed checkout. This matters for source files and imported Markdown whose identity is stored only in sidecars. A stale buffer cannot save, checkpoint, move or trash a different identity at the same path, even if the file bytes happen to be identical. A conflicting save retains the pending text in local recovery. Equivalent sidecars with different JSON whitespace or line endings are not rewritten just by opening them.

Close NoTaker before checkout, reset, merge or rebase for a consistent transition across all tracked files; Git changes several files independently and does not participate in NoTaker's writer lock. If the lock file is replaced or removed externally, subsequent storage mutations fail and require closing/reopening the app; it never silently acquires a replacement lock. An attachment import also verifies the lock before publishing its completed file.

Histories from divergent branches use distinct revision IDs, so both sets of snapshot files can survive a Git merge. Resolve conflicts in current notes and metadata with Git before reopening. Native `sequence` values can coincide across branches; ordering then uses timestamp and revision ID, and the next snapshot advances past the largest sequence. `previous_revision` describes the native checkpoint order, not Git commit ancestry. Restoring a native revision creates another native snapshot; it does not reset a Git branch.

## Fault and format verification

The `storage_faults` test exercises deterministic mid-copy cancellation, partial attachment writes using a file-size resource limit, permission-denied note replacement, preservation of file permissions, and a writer terminated inside a temporary-file write. The resource-limit case is a short-write/EFBIG surrogate, not a claim to simulate every full-disk or hardware failure. It also relocates an entire library and verifies note identities, ordinary file content, relative attachments, revision checksums, subsequent writes, and reopening. Unsupported/malformed manifests are checked for rejection without filesystem changes; version 1 extension fields remain untouched. The `document_storage` test covers concurrent discovery/saves and interrupted move recovery. When Git is available at build time, `git_history` uses temporary real repositories to exercise clone/checkout, exact bytes with `core.autocrlf` and `ident`, identity-only branch replacement, divergent-history merging/restoration, unchanged Git internals, preserved user rules, and lock replacement before/during writes. It never uses the application's source repository or a user's note library.

## Embedded task format

A task is a top-level fenced Markdown block with the exact info string `task`:

````text
```task
id: "a2f75429-8940-4ca8-9a36-87b6826c2f9a"
title: "Prepare release notes"
description: "Context for the release.\n\n- [ ] Check the changelog"
done: false
target: "2026-12-20"
depends_on: ["01807058-5e39-4c9a-b8ad-8c75d43cbde1"]
order: 2048
```
````

The application generates IDs and ordering values. IDs stay stable when a note or task is renamed or moved. `id` and `title` are required; omitted `done`, `depends_on` and `order` default to false, an empty list and zero. Omit `target` for an undated task. Optional `description` contains Markdown text; it defaults to an empty string. The app stores it as a JSON-quoted string with escaped newlines, tabs and quotes, preserving arbitrary Markdown without breaking the task fence. `order` is a signed 64-bit integer; lower values have higher priority, with ID as a deterministic tie-breaker. Dates do not participate in priority ordering. Dragging usually changes one ordering value; exhausted or tied gaps are renumbered across affected notes. Those separate note saves are not a multi-file transaction; an external conflict can interrupt a renumbering and is surfaced through normal save recovery.

This is a deliberately small field format, not a general YAML parser. String values may be plain single-line text or JSON-quoted strings. Only the decoded `description` value may contain newlines and tabs; titles and identifiers remain single-line. `done` accepts true/false, `target` a valid YYYY-MM-DD date, and `depends_on` an inline list of IDs. Use JSON quotes for punctuation-sensitive strings. IDs contain letters, digits, dots, underscores or hyphens, start with a letter/digit and are at most 128 characters. The application writes quoted strings. Single-line unknown fields and comment lines survive edits; unsupported structures and malformed tasks are reported without rewriting their contents. Task blocks inside ordinary code examples, lists or blockquotes are not indexed as tasks.

The note is the authoritative record. Checkbox, target and priority changes preserve unrelated prose, other blocks and unknown fields. Source spans are checked before each edit, and an open task form refuses to save if its note changed. Library saves retain the existing external-edit guards and recovery behavior. Duplicate IDs, missing prerequisites and cycles are visible task issues; they are not repaired by guessing. A task may depend on tasks in other notes. Checking off a blocked task is refused; reopening a prerequisite does not silently reopen already completed dependants.

No calendar or task database is required for backup or folder-based Git operations. Commit the same note, identity and history files described above. NoTaker does not create repositories or commits, perform Git synchronization or resolve Git merges in the UI.

## Application preferences and library switching

`.notaker/preferences.json` stores application shortcut bindings, icon style and automatic formatting. `.notaker/history.json` stores `max_revisions` and `max_age_days`; both default to 0 (unlimited). Settings writes use temporary files and atomic replacement. History limits take effect when a note next checkpoints, rather than deleting existing history while the settings dialog is open.

The default library path is stored separately in `$XDG_CONFIG_HOME/notaker/settings.json` (or `~/.config/notaker/settings.json`). An explicit `--library` argument overrides it. Opening another library flushes current sessions first and sets the default only after the destination opens. On failure the previous library reopens with an error.

Move library transfers the complete folder into a temporary sibling of the destination before publishing it. The destination must be new or empty and outside the current library. Transfers work across filesystems and retain the original folder as a backup. The writer lock is held during transfer; its lock file is not copied. Symbolic links and special files are rejected with an error instead of following external paths or producing a partial library. Close other tools editing library files before transferring them. Notes, relative attachments, identities, settings and native history are copied together.
