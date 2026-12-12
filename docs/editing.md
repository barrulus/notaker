# Writing and editing

[Documentation](README.md) · [Project README](../README.md)

## Live edit, Read and Source

Your Markdown source remains the document in all three modes. Preview does not rewrite it into a different format.

| Mode | How to use it |
| --- | --- |
| Live edit | The default for Markdown notes in both main and scratch windows. Type into formatted text. |
| Read | Read rendered Markdown, follow links and interact with checklists and embedded tasks. |
| Source | Edit Markdown directly. Standalone source-code files always use this mode. |

The selected mode is highlighted above the page. A window remembers your explicit choice when switching between Markdown notes; new windows start in Live edit. **Ctrl+P** switches between Source and the last rendered mode; **Ctrl+Shift+P** switches between Live edit and Read. Hover over buttons for their descriptions and shortcut hints. Rename a note with **Edit title**, its title, or **F2**.

New notes use the complete first line as their title, including corrections after autosave. **Edit title** pins your chosen title so later body edits do not change it. Live edit uses one line break per Enter and keeps code fence markers editable; type or paste a fenced block directly in Live edit.

Formatted editing works in both the main and scratch windows. You can edit prose, headings, lists, inline formatting, link labels and code text. Enter adds one line break or continues a list; Enter on an empty list item exits the list. **Ctrl+P** returns to source with the corresponding selection.

The formatting toolbar is available in **Live edit** and **Source**. Its style menu offers **Paragraph** and **Heading 1–6**. Select text for **Bold**, **Italic**, **Strikethrough**, **Inline code**, and **Link**; active styles are highlighted. Bold, italic and links retain **Ctrl+B**, **Ctrl+I** and **Ctrl+K**. An empty link destination removes an existing link. Without a selection, new inline formatting inserts selected placeholder text that you can type over.

**Lists** offers bullets, numbering, checklists, and indentation. These commands affect the current line or all selected lines. Selecting the same list style again removes its markers. **Block quote** toggles quoting. **Insert** offers links, image references, local image/file imports, labelled code blocks, tables, and horizontal dividers. Inside a code block, the code-block command edits its language label. **Clear inline formatting**, **Undo**, and **Redo** are also available.

The **…** menu contains every action, including tools hidden on smaller windows. **F10** opens this menu from the editor; use Up/Down, Home/End and Enter to choose an action, or Escape to close it. Very short Scratch windows use a compact **Format** menu. Formatting preserves the selection and is a single undoable change. Local images appear directly in Live edit with **Open image**, **Remove** and **Source** actions. Some unusual image syntax retains an **Edit in Source** fallback.

Source and formatted editing share autosave and undo history. The editor supports grouped undo/redo, selection, drag autoscroll, copy/cut/paste, indentation, wrapping, Unicode navigation, bidirectional text and input-method composition.

## Tables

Choose **Table** in the live toolbar, or press **Ctrl+Alt+I**, to choose the table size. Set **Columns** (1–20) and **Body rows** (1–100); the table also includes one header row. Tab moves between fields, Enter inserts, and Escape cancels without changing the note.

Regular Markdown tables support direct cell editing in a grid, with a shaded header and a visible active cell. Click or select a cell's text and type normally. **Tab** or **Enter** selects the next cell; **Shift+Tab** selects the previous one. Advancing past the final cell adds a body row. Undo and redo use the same document history as source editing.

Wide tables scroll horizontally with a trackpad or **Shift+wheel**; keyboard navigation reveals the active cell. Long cell contents stay within their table row.

With a cell selected, the **Table** button opens row and column actions: insert, delete, or move a row or column. The header stays at the top and the final column cannot be deleted. New cells are selected ready for typing; each operation is one undo step. **Insert new table…** in the menu opens the size picker. Use Up/Down and Enter to choose an action, or Escape to cancel; the menu scrolls in small windows.

See the [live editor and table grid](screenshots/live-edit.png) and the [table-size picker](screenshots/insert-table.png).

Cell edits preserve the Markdown alignment row. Literal pipes in ordinary text are escaped, and pasted line breaks and tabs become spaces inside a cell. Separators are protected from cross-cell text edits. Pipes or backticks inside inline-code cells require source editing. Tables containing images or code spans with pipes, tables nested in lists or quotes, and irregular tables retain an **Edit in Source** fallback.

Before saving a cell edit, the editor checks that the result still has the same table structure. Edits that would turn a table into another Markdown block are refused without changing the source.

## Checklists and links

Write a checklist in source like this:

```markdown
Things to do today:

- [ ] Get milk
- [ ] Feed the pets
- [x] Water the plants
```

Click a checkbox in preview or formatted editing to toggle it. Undo restores its previous state. Nested and wrapped items keep their indentation.

These are ordinary Markdown checklists. To add dates, prerequisites or an item to the library-wide task views, create an [embedded task](tasks.md).

Preview follows heading links within a note and across local notes, including percent-encoded Unicode headings. Repeated headings receive numeric suffixes. Home/End, Page Up/Down and arrow keys scroll the preview.

## Attachments

Paste an image or file from the clipboard, or drop local files into the note, to import attachments. NoTaker inserts relative Markdown links and leaves the original files unchanged. PNG and JPEG images display in preview.

In Live edit, click an image to select it, **Open image** to open its local file, or **Remove** to remove its reference from the note. Removing an image leaves the attachment file intact and can be undone. **Source** selects its Markdown for editing. Tab and Enter reach these actions from the keyboard. Copying a selected image copies its Markdown reference; paste in Source mode to preserve the image. Remote images are not downloaded automatically.

Imports show progress. Press **Escape** or choose **Cancel import** to stop an import; completed files remain linked and partial copies are removed. Keep the library's directory structure when copying notes and attachments. See [Attachments and relative links](storage.md#attachments-and-relative-links).

## Code blocks and source files

Use labelled Markdown fences for code:

````markdown
```python
print("Hello from NoTaker")
```
````

**Ctrl+Shift+V** pastes text as a labelled code block. **Ctrl+Alt+N** creates a standalone source file. Markdown rendering and syntax highlighting are built in; formatting and language-server checks use separately installed tools.

To configure formatting:

1. Install the formatter for your language; see the [formatter table](../src/tools/README.md).
2. Open **Settings → Code**, choose **Scan for formatters**, then **Save settings**. Scanning finds installed tools and preserves existing choices. You can also add a custom command with **Add language…**.
3. Press **F6** to format all labelled code fences on the page, or the current standalone source file.
4. Review the change preview and choose **Apply** (**Ctrl+Enter**) to accept it as one undoable edit.

![Code settings after scanning for installed formatters](screenshots/settings-formatters.png)

*The available languages and executable paths depend on the tools installed on your system.*

Unlabelled or unsupported blocks, and blocks whose formatter fails, remain unchanged with an explanation; other blocks can still format. Fences nested in lists and quotes retain their surrounding Markdown. Code tools do not execute the pasted program.

**F5** checks the current block. Diagnostics jump to source positions and show details on hover. **Ctrl+Alt+C** copies the current block without its fences. Configured language servers support **Ctrl+F5** for checks, **Ctrl+F6** for formatting and **Ctrl+F7** to toggle automatic diagnostics. See [Code tool configuration](../src/tools/README.md) for adapters, servers and project context.

### Format as you type

Enable **Settings → Appearance → Format as you type** to format automatically after a one-second typing pause. It is off by default and remembered per library.

The main and scratch windows share one formatting job when editing the same note. Newer edits discard stale results, and caret and selection positions are remapped. Undo/redo does not immediately trigger formatting again. Input-method composition and mouse selection defer formatting. **Ctrl+F6** remains the explicit language-server action for the block at the cursor.

## Revision history

Notes autosave as you write. Press **Ctrl+S** to request a revision checkpoint; identical checkpoints are omitted.

1. Open a note and press **Ctrl+H** for **Revision history**.
2. Select a revision to compare it with the current source.
3. Choose **Apply** (**Ctrl+Enter**) to restore the selected body. Restoring creates a new revision.

Restoring a note also restores the embedded tasks in that version. Title edits are separate from the note body: click the title or **Edit title**, or press **F2**, to change the title.

History is unlimited by default. [History settings](settings.md#history) can limit it by count, age or both. For external edits, save failures and recovery copies, see [Storage and recovery](storage.md).
