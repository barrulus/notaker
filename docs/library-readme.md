# Reading this NoTaker library

This folder contains ordinary UTF-8 Markdown and source files, original attachment
files, and readable JSON metadata. You can read and recover its contents without
NoTaker, a server, or Git. Start with `Journal/` and `Notebooks/` in any text editor
or Markdown viewer. Enable hidden files to see `.notaker/`.

This guide describes library format version **1**. It was included when the library
was initialized; NoTaker does not update or replace it on subsequent opens. You can
edit it. The library's format version is recorded in `.notaker/library.json`.

## Folder map

| Path | Contents |
| --- | --- |
| `Journal/YYYY/MM/<timestamp>-<id-prefix>.md` | Journal entries, filed by UTC creation year and month. |
| `Notebooks/<notebook>/` | Notes and source files, possibly in subfolders. |
| `Notebooks/<notebook>/<section>/` | Section pages; `.notaker-section.json` preserves an explicitly created empty section in Git. |
| `attachments/<uuid>/<filename>` | Imported files in their original formats; each import has its own directory. |
| `.notaker/library.json` | Library identity, creation date and format version. |
| `.notaker/notebooks.json` | Portable notebook tab order, written when tabs are reordered. |
| `.notaker/metadata/<document-id>.json` | Document identities and descriptive metadata. |
| `.notaker/history/<document-id>/` | Historical file snapshots and revision manifests. |
| `.notaker/recovery/` | Previous saved versions, unsaved/conflicting local copies and interrupted moves. |
| `.notaker/trash/<document-id>-<uuid>/` | Deleted notes with their original-location metadata. |
| `.notaker/history.json` | Optional history retention limits. |
| `.notaker/ui.json`, `preferences.json`, `theme.json`, `tools.json` | Optional application settings, all under `.notaker/`. |
| `.notaker/lock` | Local process lock; its presence alone does not mean the library is in use. |

Some files appear only after the relevant feature is used. The root README is
documentation, not an indexed note. `Journal` is a reserved notebook name; other
notebook names come from folders immediately under `Notebooks/`.

Explicitly created notebooks contain `.notaker-notebook.json`; explicitly created
sections contain `.notaker-section.json`. These hidden version-1 marker files
preserve empty folders in Git. Commit them along with `.notaker/notebooks.json`,
whose `version: 1` and `order` array record portable notebook tab order. Older
`ui.json` notebook order remains a read-only fallback until tabs are reordered.

## Note metadata and identity

New Markdown notes begin with YAML front matter, followed by the note body:

```yaml
---
id: "a2f75429-8940-4ca8-9a36-87b6826c2f9a"
title: "Example note"
kind: "note"
created: "2026-12-06T14:30:00.000Z"
modified: "2026-12-06T15:45:12.123Z"
---
```

| Field | Meaning |
| --- | --- |
| `id` | Stable document identity, normally a UUID. Joins the note to metadata, history and recovery files. Preserve it when moving or renaming the same document; use a new identity for an independent copy. |
| `title` | Display title. Renaming it does not rename the file. |
| `kind` | `journal` for a journal entry, `note` for other notes and source files. The current folder determines notebook membership. |
| `created` | Creation timestamp known to NoTaker. For adopted files with no recorded date, this can be the adoption time. |
| `modified` | Last modification timestamp recorded by NoTaker; an external editor may leave it unchanged. |

NoTaker writes timestamps as UTC ISO 8601 strings with milliseconds; `Z` means UTC.
Its quoted strings use JSON escaping, which is also valid YAML. Unknown front
matter fields are preserved. Markdown front matter is bounded by an opening `---`
line and a closing `---` (or `...`) line. Source files have no added front matter.

Every discovered document also has a JSON sidecar at
`.notaker/metadata/<document-id>.json`. It contains the five fields above plus:

- `path`: document path relative to the library root, using `/` separators.
- `managed_front_matter`: boolean indicating whether NoTaker maintains its own
  fields in the Markdown header. False means metadata is maintained in the sidecar
  while existing front matter, if any, is preserved.
- `parent_id`: optional parent page ID within the same notebook and section; an
  empty string denotes a top-level page.
- `order`: optional signed integer controlling sibling page order.

The containing folder determines a page's section. Existing subfolders are
available as sections without rewriting their files. Page nesting is independent
of folder nesting: a subpage remains a normal file beside its parent, related by
stable ID. Missing parent references are displayed as top-level pages so their
content remains accessible. Journal entries retain chronological organisation.

Existing Markdown and source files can have their identity only in the sidecar.
Opening an imported file does not add a header to it. When interpreting Markdown,
NoTaker reads a valid front-matter ID first and otherwise looks up the sidecar by
path; nonempty title and date fields in the header take precedence over sidecar
fallbacks. Preserve both files together. Do not assign one document ID to two live
files. Note bodies and attachments remain readable even if sidecars are lost.

`.notaker/library.json` contains `format_version` (integer, currently 1), `id`
(the library UUID, distinct from document IDs), and `created` (UTC timestamp).

## Attachments and links

Markdown links and images use paths relative to the containing note, for example
`../../attachments/<uuid>/photo.png`. Spaces and other characters may be
percent-encoded (`%20` means a space). Keep the directory layout when copying the
library. Moving files manually may require updating incoming and outgoing links.
NoTaker adjusts these links when it moves notes. Deleting a note does not delete
its attachments, and an unreferenced attachment may still be used by old revisions.

## Revision history

Each `.notaker/history/<document-id>/` folder holds complete snapshots in the
original file format and matching `<revision-id>.revision.json` manifests:

| Manifest field | Meaning |
| --- | --- |
| `id` | Revision ID, generated from a timestamp and UUID; matches the manifest filename. |
| `document_id` | Document identity shared with the note and its sidecar. |
| `timestamp` | UTC time of the checkpoint. |
| `reason` | Human-readable checkpoint reason, such as `created`, `save`, or `before move`. |
| `sequence` | Increasing per-document checkpoint number. |
| `path` | Snapshot filename relative to this document's history directory. |
| `source_path` | Note path relative to the library root when captured. Interpret the snapshot's relative links from here, not from its history directory. |
| `content_hash` | `fnv1a64:` followed by 16 hexadecimal digits, checking the complete snapshot bytes, including any front matter. |
| `previous_revision` | Prior checkpoint's revision ID, or an empty string for the first checkpoint. |

To inspect history without NoTaker, find the document ID, read its manifests, and
open the file named by `path` in each manifest. Newest-first ordering is descending
`sequence`, then `timestamp`, then `id`. Older manifests may omit `sequence`
(treated as 0) or `source_path` (NoTaker falls back to the current note location).
Sequences can coincide after Git branch merges; predecessor references describe
native checkpoints, not Git ancestry.

The checksum is FNV-1a 64-bit: start at 14695981039346656037; for each unsigned byte,
XOR it into the value, then multiply by 1099511628211 modulo 2^64. It detects
accidental byte changes, not malicious tampering. Do not normalize snapshot line
endings or rewrite historical files. For manual restoration, keep a backup of the
current note, copy the selected snapshot to the intended note location, reconcile
its sidecar metadata and adjust links if the location differs from `source_path`.
NoTaker's own restore restores the body into the current note and creates history.

Autosaves are not all permanent revisions. Identical checkpoints are omitted.
Optional `.notaker/history.json` fields `max_revisions` and `max_age_days` limit
history per document; each is an integer from 0 to 100000, with 0 meaning unlimited.
Limits are enforced on checkpoints, always keeping the newest revision. A retained
`previous_revision` may refer to a revision already pruned. Git or backups may
contain versions no longer present in the working folder.

## Recovery and deleted notes

Work on a copy of the library when reconciling recovery data manually, with NoTaker
closed. These files are ordinary complete note/source contents:

- `.notaker/recovery/<id>-previous<extension>`: the durable version before the
  latest save, replaced on subsequent saves.
- `.notaker/recovery/<id>-conflict-<uuid><extension>`: local edits preserved when
  disk content or identity conflicted with a save; the external file was retained.
- `.notaker/recovery/<id>-local-<uuid><extension>`: local edits explicitly preserved
  before reloading or otherwise recovering a document.

Compare these copies to the live note and merge the desired text. Do not import
multiple copies with the same document ID as separate live notes. Unsaved typing
after the last completed save may not be present in any recovery file.

An interrupted move can leave `.notaker/recovery/move-<uuid>/`. Its
`transaction.json` has `version: 1` and a `changes` array. Each change records
`source` and `destination` (library-relative paths), `before_file` and `after_file`
(staged filenames within that recovery directory), and `metadata` (the complete
replacement sidecar object). Compare the staged before/after bytes against the
affected notes before choosing a consistent version; multiple notes may be involved
because links were updated. A directory without `transaction.json` never reached
the commit-ready boundary. NoTaker completes prepared moves on reopening only when
the affected files match expected data; external conflicts retain the staged files.

A trash directory contains the deleted file under its original filename and
`metadata.json` with `id` (document ID), `source_path` (original library-relative
path) and `timestamp` (UTC deletion time). To restore manually, copy the file back
to that path after checking for an existing file or duplicate identity. History and
attachments remain separately in their usual folders.

Hidden `.<filename>.tmp-<uuid>` siblings and attachment `.importing` files are
unfinished writes, not published notes or attachments. Keep them until you have
confirmed no save/import is running and recovered any useful contents.

## Embedded tasks

Tasks are stored in the note body as top-level fenced blocks whose exact language
label is `task`. There is no separate task or calendar database:

````markdown
```task
id: "release-notes"
title: "Prepare release notes"
description: "Context for the release.\n\n- [ ] Check the changelog"
done: false
target: "2026-12-20"
depends_on: ["review-changelog"]
order: 2048
```
````

- `id` and `title` are required. Task IDs are independent of document IDs and must
  be unique across the library. IDs contain letters, digits, dots, underscores or
  hyphens, start with a letter/digit, and are at most 128 characters.
- `description` is optional Markdown text, defaulting to empty. JSON string escapes
  represent newlines, tabs and quotes without breaking the fence.
- `done` is a boolean, default false.
- `target` is an optional `YYYY-MM-DD` planning date, without a time or timezone.
  Omit it for an undated task; it is not a reminder or recurring schedule.
- `depends_on` is an inline list of prerequisite task IDs, including tasks in other
  notes. It defaults to empty. Incomplete prerequisites block completion; missing
  IDs, duplicates and cycles indicate unresolved task issues.
- `order` is a signed 64-bit integer, default 0. Lower numbers have higher priority,
  with task ID as a tie-breaker; dates do not determine priority.

This is a small field format, not general YAML. Strings may be plain single-line
text or JSON-quoted; only the decoded description may contain newlines and tabs.
Unknown single-line fields and comments survive edits. Task examples nested in
other code fences, lists or blockquotes are not indexed. Restoring a note revision
also restores the tasks recorded in that version.

## Application settings

These optional JSON files under `.notaker/` are not needed to read the notes:

- `ui.json`: `main_width`, `main_height`, `scratch_width` and `scratch_height`
  record window dimensions; `light` selects light mode; `notebook_order` lists
  notebook tabs in display order; `scratch` is the last scratch entry's
  library-relative path (older copies may use an absolute path).
  `formatter_offer_dismissed` records dismissal of the first-run formatter scan
  offer. `icon_style` and `format_as_you_type` are also stored here as fallbacks
  for `preferences.json`.
- `preferences.json`: `icon_style`, the `format_as_you_type` boolean, and
  `shortcuts` mapping action names to key combinations (empty strings disable
  bindings). Icon styles are `outline`, `bold` and `duotone`.
- `theme.json`: named colour sets, with `version: 1`, `active` selecting a set,
  and `sets` mapping names to `base` (`dark`/`light`), `opacity` (0 to 1) and
  `colors` (role names to `#RRGGBB` strings). Colour roles are `background`, `panel`,
  `raised`, `text`, `muted`, `accent`, `selection`, `error`, `keyword`, `string`,
  `number` and `type`; omitted roles inherit the base palette. Older files may use
  flat overrides. `Dark` and `Light` are built-in active set choices.
- `tools.json`: external code-tool configuration. `adapters` maps languages to
  known formatter executables; `formatters` maps languages to executable/argument
  arrays; `servers` maps languages to `command` arrays and optional
  `working_directory` values. Top-level executable overrides, `working_directory`
  and `timeout_ms` configure tool lookup and execution. Relative working directories
  resolve from the library root; command arrays are literal arguments, not shell
  scripts. These settings are unnecessary for reading or recovering source files.

## Git and complete backups

NoTaker does not initialize repositories, create commits, synchronize Git, or resolve
merges. Git is optional and user-controlled. Commit this README, notes, attachments,
`.notaker/library.json`, `.notaker/metadata/` and `.notaker/history/` together. Keep
settings and trash too if you want to retain them. Git does not preserve empty
notebook directories.

The library creates these support files if absent, preserving existing user rules:

- `.notaker/.gitignore`: excludes `lock`, `ui.json`, `recovery/` and temporary sibling
  writes under `.notaker/`.
- `.notaker/history/.gitattributes` and `attachments/.gitattributes`: use
  `* -text -filter -ident -working-tree-encoding` to preserve exact snapshot and
  attachment bytes through checkout.

Commit the support files as well. Existing or more specific Git rules can change
their effect; ignore rules do not untrack files already committed. Close NoTaker
before checkout, reset, merge or rebase. Resolve conflicts in current notes and
sidecars before reopening, retaining distinct revision files from both branches.
The process lock does not coordinate Git operations; never replace it while NoTaker
is running.

For a complete backup, copy the entire library including hidden `.notaker/` files.
A Git clone alone normally omits local recovery and UI state. Preserve original
attachments and history even when they are no longer referenced by a current note.
