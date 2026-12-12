# Settings and themes

[Documentation](README.md) · [Project README](../README.md)

Open the settings gear in either window, or press **Ctrl+,**. Choose a page from the left navigation tree: **Library**, **Style**, **History**, **Keys** and **Code**.

**Save settings** applies changes to both windows and remembers them per library. **Cancel** discards the draft. The colour editor has its own Save/Cancel controls. Dialog content scrolls in compact windows; Tab and Enter activate controls, Up/Down select pages when the navigation tree has focus; Right enters the page controls and Left returns to the tree. Page Up/Page Down scroll, Ctrl+S saves, and Escape cancels.

## Library

![Library settings showing the notes folder and controls to open or move a library](screenshots/settings-library.png)

Use **Open another library…** to open existing notes or start an empty library. Use **Move this library…** to move the current library to a new or empty folder. Moves include notes, attachments, settings and history; the original folder is kept as a backup.

Choose **Save settings** to apply the selected folder. Pending edits save before switching. The destination becomes the default for future launches only after it opens successfully. The command-line `--library` option overrides that default for one launch.

## Style

Choose **Outline**, **Bold** or **Duotone** icons using the samples. Controls provide hover labels and accessible names. Use **Colours and transparency…** to customise the theme, or **Ctrl+T** to switch between built-in light and dark palettes.

**Format as you type** is off by default; enabling it applies code formatting after a typing pause. See [Automatic formatting](editing.md#format-as-you-type).

## History

Set **Maximum revisions**, **Maximum age (days)**, or both, to limit history per note. Zero means unlimited. **Keep unlimited history** clears both limits.

Old revisions are deleted when that note next checkpoints; its newest revision is always retained. Notes, attachments and recovery copies are unaffected. For how to restore a revision, see [Revision history](editing.md#revision-history).

## Keys

Select an action and press its new shortcut. Duplicate bindings and reserved editing shortcuts are rejected. Escape cancels capture, Backspace disables the binding, and **Restore default shortcuts** resets the list. Toolbar hints update to match saved bindings. **F1** opens this page directly.

See [Keyboard shortcuts](shortcuts.md) for the complete default list.

## Code

Use **Scan for formatters** to find installed tools, or **Add language…** to configure a formatter command. Scans preserve your existing choices. Select a language to edit its command; clearing the command removes it. Choose **Save settings** to keep changes.

Formatters read code from standard input and write formatted code to standard output. NoTaker does not bundle, download or install them. Markdown parsing, preview and syntax highlighting are already built in and work without external code tools.

See [Code blocks and source files](editing.md#code-blocks-and-source-files) for a walkthrough and [Code tool configuration](../src/tools/README.md) for formatter and language-server details.

## Themes

![Colours and transparency dialog showing a custom colour set and 50 percent background opacity](screenshots/settings-theme.png)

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
