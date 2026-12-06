# Getting started

[Documentation](README.md) · [Project README](../README.md)

NoTaker stores notes in a local folder called a **library**. Notebook tabs group notes, and **Journal** is the default place for quick captures. Notes are ordinary Markdown or source files.

## Launch NoTaker

If you have an installed copy, run `notaker` or use its desktop entry. From a local build, run:

```sh
./build/notaker
```

See [Building and development](building.md) if you have not built the application yet. NoTaker currently requires Linux/Wayland and OpenGL ES 3.0.

The initial library is `~/Documents/NoTaker`. To open a particular folder:

```sh
./build/notaker --library ~/Notes
```

`--library` chooses a folder for this launch. To change the default for future launches, use **Settings → Library → Open another library…**, then **Save settings**. You can open existing notes or start an empty library. [Library settings](settings.md#library) also let you move a complete library.

## Create your first note

1. Select **Journal**, or create a notebook with the notebook-plus button on the left of the tabs (**Ctrl+Shift+N**).
2. Click the page-plus button on the right, or press **Ctrl+N**, to create a note in the selected notebook.
3. Type your note. NoTaker suggests a title from its first line. Click **Edit title** or press **F2** to rename it; Enter accepts and Escape cancels.
4. Press **Ctrl+P** to switch between source and Markdown preview. Use **Ctrl+Shift+P** to edit formatted Markdown.
5. Check the status bar for **Saved**. Notes autosave; **Ctrl+S** also requests a revision checkpoint.

![NoTaker showing notebook tabs, the entry list and a journal checklist in preview](screenshots/main-window.png)

*The main window with a custom transparent theme. Colours and opacity are configurable; desktop blur is controlled by the compositor.*

Drag notebook tabs to reorder them. If they overflow, scroll over the tab strip or use **Ctrl+Tab** and **Ctrl+Shift+Tab**. Use **Ctrl+F** to search all notes, or **Ctrl+Shift+F** to find text in the current note.

## Try the other views

- Open **Scratch** (**Ctrl+J**) for a small capture window. It saves into the same library. See [Scratch captures](scratch.md).
- Create an embedded task with **Ctrl+Alt+T**. The **Tasks** and **Calendar** views collect these tasks across your notes. See [Tasks and calendar](tasks.md).
- Open the settings gear (**Ctrl+,**) to adjust appearance, shortcuts and other preferences. See [Settings and themes](settings.md).

Hover over toolbar icons to see their labels. The [shortcut reference](shortcuts.md) lists the default bindings.

## Save and back up your library

Autosave updates the note on disk; revision checkpoints let you return to earlier content. Open **Revision history** with **Ctrl+H**. See [Revision history](editing.md#revision-history) for restoration.

For a complete backup, copy the **whole library**, including the hidden `.notaker` directory and attachments. A copy of just the Markdown files does not include native history or all metadata. If a save fails, check the status message before closing the application.

Git is optional and user-managed. Read the [Git compatibility notes](storage.md#git-repositories) before using branch checkouts, merges or resets in a library. [Storage and recovery](storage.md) explains how to recover conflicting edits.
