# Scratch captures

[Documentation](README.md) · [Project README](../README.md)

Scratch is a small window for quick notes in your existing library. Click the **Scratch** pencil icon in the main window, press **Ctrl+J**, or launch it directly:

```sh
notaker --scratch
```

From a local build, with a specific library:

```sh
./build/notaker --library ~/Notes --scratch
```

![Scratch window showing a journal capture and the Save to notebook selector](screenshots/scratch-window.png)

## Capture a note

1. Choose a destination with **Save to**. Journal is the default.
2. Type your note. Scratch autosaves like the main editor; check the status bar for **Saved**.
3. Use **Edit title** (**F2**) to change the title. Enter accepts and Escape cancels.
4. Choose **New capture** (page-plus icon) to start another entry in the selected notebook.

Changing **Save to** starts a new, empty capture in the chosen notebook. Pending edits to the previous capture are saved in its original notebook; its content, identity and any main-window view stay there. Selecting the current notebook keeps the current capture. Use **New capture** for another capture in the same notebook. To move an existing note, open it in the main window and use **Move to notebook…** from its page menu. Scratch opens Markdown notes in **Live edit**, with the same **Live edit / Read / Source** controls as the main window. The pencil, eye and code icons switch between these modes; hover for labels and shortcuts. Use **Ctrl+P** and **Ctrl+Shift+P** to switch modes, or **Ctrl+Alt+I** to choose dimensions for a new table.

Closing flushes pending edits. Reopening starts an empty Journal capture, including after restarting the app. Calling Scratch while its window is already open retains the current capture. Previous captures remain saved in their chosen notebook. Save errors keep the window open and visible, and conflicts preserve local content in recovery files. See [Storage and recovery](storage.md).

## Put scratch on its own workspace

Main and scratch windows remain independent even when they share one process for a library. Their stable Wayland app IDs are `notaker` and `notaker-scratch`. Match the app ID when configuring window rules.

See [Compositor rules](compositor-rules.md) for Umbriel and niri examples, including launch and focus commands.
