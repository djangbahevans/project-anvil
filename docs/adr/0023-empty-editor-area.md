# 0023. A window with nothing to show has an empty editor area

- Status: Accepted
- Date: 2026-11-28

## Context

A new window, a start with nothing to restore, a change to a folder without saved editors and the closing of the last editor each leave a window with no document to show. VS Code leaves the editor area empty then, draws its watermark in it, and creates a file only when the user asks for one. An untitled document that appears by itself is a tab the user did not ask for: it takes a number, it is announced to extensions as the active editor, and it stays beside the files opened afterwards.

This decision replaces the statement of [0022](0022-editors-of-an-opened-folder.md) that the window shows one untitled document when the workspace entered has no editors to show. The rest of 0022 is in force.

## Decision

The editor never opens a document that the user did not ask for.

- A window with nothing to restore, and one that loses its last editor, has one empty group and no document. The group takes the keyboard focus.
- An empty group shows no strip of tabs, find bar or editor. A double click on it opens an untitled document in it, as New Text File (Ctrl+N) does in the focused group.
- A command that acts on an editor does nothing without one, and its entry in the menus is disabled. `MainWindow` records which commands those are when it registers them.
- Extensions see no active text editor while the focused group is empty.

## Consequences

- Code that reads the current document handles there being none. `MainWindow::current_uri` and `current_document` need a focused group with a tab, and `view()` is a view without a document otherwise.
- A new command that acts on an editor is registered as one, or its menu entry stays enabled and does nothing.
- The empty area has room for the watermark of VS Code, which is a change to the group widget alone.
- Keeping an untitled document as the last editor would spare that code, at the cost of a window that differs from VS Code's whenever nothing is open.
- Disabling the commands through `when` clauses of the menu table would not cover the items that VS Code leaves enabled without an editor, such as Undo, and would not reach key bindings or extensions.
