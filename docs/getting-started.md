# Getting started

[Documentation](README.md) · [Project README](../README.md)

NoTaker stores notes in a local folder called a **library**. Notebook tabs group notes, and **Journal** is the default place for quick captures. Notes are ordinary Markdown or source files.

## Launch NoTaker

If you do not have NoTaker yet, [download and install a prebuilt package](installing.md). NoTaker currently requires Linux/Wayland and OpenGL ES 3.0.

If you have an installed copy, run `notaker` or use its desktop entry. From a local build, run:

```sh
./build/notaker
```

See [Building and development](building.md) if you prefer to build from source.

The initial library is `~/Documents/NoTaker`. To open a particular folder:

```sh
notaker --library ~/Notes
```

`--library` chooses a folder for this launch. To change the default for future launches, use **Settings → Library → Open another library…**, then **Save settings**. You can open existing notes or start an empty library. [Library settings](settings.md#library) also let you move a complete library.

## Create your first note

1. Select **Journal**, or create a notebook with the notebook-plus button on the left of the tabs (**Ctrl+Shift+N**).
2. Click the page-plus button on the right, or press **Ctrl+N**, to create a note in the selected notebook.
3. Type your note. NoTaker suggests a title from its first line. Click **Edit title** or press **F2** to rename it; Enter accepts and Escape cancels.
4. Notes open in **Live edit**. Use **Live edit**, **Read**, or **Source** above the page to choose how you work. **Ctrl+P** switches to source and back; **Ctrl+Shift+P** switches between live editing and reading.
5. Check the status bar for **Saved**. Notes autosave; **Ctrl+S** also requests a revision checkpoint.

![NoTaker showing notebook tabs, the entry list and a journal checklist in preview](screenshots/main-window.png)

*The main window with a custom transparent theme. Colours and opacity are configurable; desktop blur is controlled by the compositor.*

Drag notebook tabs to reorder them. If they overflow, scroll over the tab strip or use **Ctrl+Tab** and **Ctrl+Shift+Tab**. Use **Ctrl+F** to search all notes, or **Ctrl+Shift+F** to find text in the current note.

## Sections and subpages

Inside a notebook, use the section selector above the page list to switch between sections. **Unfiled pages** contains notes directly in the notebook folder. Use **New section** beside the selector to create a section; new notes go into the selected section. Journal keeps its chronological entry list.

Use **New page** above the list for a fresh page. Right-click any page or click its **…** button to open actions for that page. Use this menu to create subpages, promote or reorder pages, move them between sections or notebooks, rename them, or move them to trash. The chevron beside a parent page collapses or expands its children. Moving a parent moves its descendants together and updates local Markdown links.

You can also drag a page onto another page's centre to make it a subpage, or onto the top/bottom edge to place it before/after that page. Dropping a parent into its own descendants is rejected. Keyboard users can open Page actions with **Shift+F10**, the **Menu** key, or **Ctrl+Alt+P** and navigate with arrow keys and Enter.

Sections are ordinary folders. Page relationships, page order and notebook order are portable library metadata, so keep that metadata alongside the notes when committing the library to Git. Search still finds notes across the library, including pages inside collapsed groups.

## Try the other views

- Open **Scratch** (**Ctrl+J**) for a small capture window. It saves into the same library. See [Scratch captures](scratch.md).
- Create an embedded task with **Ctrl+Alt+T**. The **Tasks** and **Calendar** views collect these tasks across your notes. See [Tasks and calendar](tasks.md).
- Open the settings gear (**Ctrl+,**) to adjust appearance, shortcuts and other preferences. See [Settings and themes](settings.md).

Hover over toolbar icons to see their labels. The [shortcut reference](shortcuts.md) lists the default bindings.

## Save and back up your library

Autosave updates the note on disk; revision checkpoints let you return to earlier content. Open **Revision history** with **Ctrl+H**. See [Revision history](editing.md#revision-history) for restoration.

For a complete backup, copy the **whole library**, including the hidden `.notaker` directory and attachments. A copy of just the Markdown files does not include native history or all metadata. If a save fails, check the status message before closing the application.

Git is optional and user-managed. Read the [Git compatibility notes](storage.md#git-repositories) before using branch checkouts, merges or resets in a library. [Storage and recovery](storage.md) explains how to recover conflicting edits.
