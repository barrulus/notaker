# Tasks and calendar

[Documentation](README.md) · [Project README](../README.md)

Embedded tasks live inside your notes and appear in library-wide **Tasks** and **Calendar** views. Use them for items that need a target date, prerequisites or a place in your priority list. Ordinary Markdown checkboxes remain [in-note checklists](editing.md#checklists-and-links).

## Create a task

1. Open the note that should contain the task.
2. Type `::task` (or `::Task::`) and press **Space** or **Enter**. Alternatively, press **Ctrl+Alt+T** to add a task at the end of the note. The typed command is ignored inside code.
3. Give the task a title and, optionally, a Markdown description. The target date defaults to today; click **Target** to choose another day or **No date**.
4. If it depends on another task, check **Has prerequisites** and choose the prerequisites.
5. Choose **Create task** (**Ctrl+Enter**).

Escape cancels without removing a typed command. In the task dialog, T and D edit title and date when the description is not focused; Tab focuses the description and Ctrl+Tab leaves it. Compact dialogs scroll when needed.

In preview and formatted editing, each task has a completion checkbox beside its title, date and blocked state. Click the checkbox to mark it complete or incomplete, or click the title to edit it. Completion uses the same prerequisite checks as the Tasks view and supports undo. **Save** in the task editor updates the task; **Cancel** leaves it unchanged. In formatted editing, Tab selects the checkbox and title separately; Space or Enter activates the selected control. These controls also work in scratch. Malformed task blocks remain visible as code so you can repair their source.

## Choose a target date

Click **Target** in the task editor, or press **D** while the description is not focused, to open a calendar. New tasks start on today in the current month. An existing dated task opens on its selected date; an undated task opens on today without assigning a date until you choose one.

Use the month arrows and click a day, choose **Today**, or choose **No date** to clear the target. The picker returns to the task editor; save the task to keep the change. **Cancel** or Escape closes the picker without changing its date.

With the picker open, arrow keys move by day or week, Page Up/Page Down change months, Home focuses today, and Enter or Space chooses the focused day. Delete or Backspace clears the date. In very small windows, scroll the day grid; keyboard navigation also reveals the focused day.

## Manage the task list

Click **Tasks** or press **Ctrl+Shift+T**.

![The Tasks view with filters and a dated task linked to its source note](screenshots/tasks.png)

- Click a task row to open its source note at the task.
- Click its checkbox to change completion without navigating.
- Use its pencil button to edit the title, description, date or prerequisites.
- Drag its grip to change priority.
- Use the **All**, **Active**, **Completed**, **Blocked** and **Undated** filters to narrow the list.

Incomplete prerequisites block completion. Dependency cycles and missing or duplicate IDs are reported. Deleting a source note removes its tasks from the list and may leave missing prerequisites in other tasks.

## Plan with the calendar

Click **Calendar** or press **Ctrl+Shift+D**.

![The Calendar view showing a task scheduled for December 16](screenshots/calendar.png)

Select a day to see its tasks, or choose **All dates** to clear the day selection. Drag a task's grip onto a day to change its target date. Use the pencil action to edit or clear that date.

Priority and dates are independent: moving a task to another date does not change its priority. Tasks for the selected day use the same priority order as the main list. Targets are date-only planning markers, with overdue highlighting; there are no notifications, recurring schedules or calendar service connections.

## Saving and undo

Task edits use the same autosave, conflict protection and native history as note edits. Undo/redo in the task view reverses task actions, including a reorder spanning multiple notes, after checking that the affected notes still match. Source editing keeps ordinary per-note undo.

Restoring a note revision also restores its tasks. The index is rebuilt from notes and open drafts, with no separate task database. See the [embedded task format](storage.md#embedded-task-format) for the readable fenced blocks stored in your Markdown.
