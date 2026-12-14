# Anvil

A native C++ code editor for the VS Code workflow, with a Qt 6 UI and a Node.js extension host. See [docs/design.md](docs/design.md) for the architecture and [docs/adr/](docs/adr/) for the decisions behind it.

## Requirements

- CMake 3.25 or later and Ninja
- GCC 13 or later, or Clang 18 or later
- GoogleTest, nlohmann-json, PCRE2 and, for benchmarks, Google Benchmark (system packages, or vcpkg when `VCPKG_ROOT` is set)
- Qt 6.4 or later with the Widgets module, needed only for the UI and the `anvil` executable. When Qt is not found, only the libraries and tests are built; `-DANVIL_BUILD_UI=ON` makes a missing Qt an error.

On Debian and Ubuntu: `sudo apt install build-essential clang cmake ninja-build libgtest-dev nlohmann-json3-dev libpcre2-dev qt6-base-dev`.

## Build and test

```sh
cmake --preset linux-clang-debug
cmake --build --preset linux-clang-debug
ctest --preset linux-clang-debug
```

Presets: `linux-clang-debug`, `linux-clang-release`, `linux-clang-asan`, `linux-gcc-debug`, `windows-msvc-debug`, `windows-msvc-release`, `macos-debug`, `macos-release`. Build output goes to `build/<preset>/`.

## Running

```sh
build/linux-clang-debug/bin/anvil [--new-window] [folder] [file...]
```

The first argument that is a directory is the workspace folder: its name is in the window title and in the box in the middle of the title bar, and extensions see it as `workspace.workspaceFolders[0]`. It is not opened as a file; File > Open Folder… and Close Folder change it in a running window by restarting the extension host, and switch to the editors that the folder was left with, after asking about unsaved documents; another directory is reported and ignored, and so is an argument that ends in a separator but does not exist. Started without arguments, the editor opens the folder that the window closed last had open (`window.restoreWindows`, see Settings); `--new-window` (`-n`), which File > New Window uses, starts an empty window instead. A window with nothing to restore has an empty editor area, and so does one whose last editor is closed; the area lists a few commands with their keys, as VS Code's does, and a click on one runs it (`workbench.tips.enabled`). Ctrl+N (File > New Text File), a double click there or a double click on the empty part of a tab strip opens an untitled document, which takes the lowest free `Untitled-` number and is named after its first line as you type it. Ctrl+K Ctrl+O opens a folder (not on macOS). The editor opens the given files in one window with VS Code's menus (items whose feature does not exist yet are shown disabled) and a command palette (Ctrl+Shift+P runs a command). Ctrl+F opens the find widget at the top right of the editor, as VS Code's, with the selected text or the word at the caret already in its field: matches are highlighted and counted as the pattern is typed, Enter and Shift+Enter (or F3 and Shift+F3) step through them and wrap around, and the options match case, whole word and regular expression are toggles (Alt+C, Alt+W and Alt+R, Cmd+Alt on macOS, from the editor and its find bar while the bar is open; each split has its own bar and keys), and Escape closes the bar from the editor as well as from its fields. Up and Down in the find and replace fields, with or without Alt, bring back the last hundred searches and replacements, which all editors of the window share and which are kept for the workspace between sessions; Down past the newest gives back what was being typed. Find in selection (its button, or Alt+L, Cmd+Alt+L on macOS) limits the count, the steps, Replace, Replace All, Alt+Enter and Ctrl+Shift+L to the selection, widened to whole lines when it spans several; the lines stay shaded and the range follows edits until the option is turned off, the bar closes or another document is shown. Tab and Shift+Tab indent and outdent the selected lines (Ctrl+] and Ctrl+[ do too), and Ctrl+Backspace and Ctrl+Delete delete by word (Alt on macOS). With nothing selected, Ctrl+C and Ctrl+X copy and cut the caret's line, and pasting that text inserts it above the line of the caret. With several cursors, copying takes each selection and the line of each caret (once per line), in document order; pasting into as many cursors as pieces gives each cursor its own piece, and text from another program whose line count equals the number of cursors goes one line to each cursor (a final line break is not counted). Any other text goes to every cursor. Ctrl+H adds a replace field with Replace and Replace All, where regular expressions can use `$1`-style groups. Ctrl+D (Cmd+D on macOS) selects the word at the caret and then adds the next occurrence of it as another cursor, wrapping around the document; with a selection it searches the selected text with the find bar's match case and whole word options, and with a lone caret it matches whole words with the same case. Ctrl+Shift+L selects every occurrence at once, and Alt+Enter with the find bar open selects every match of the bar's pattern, regular expression included, and moves the focus to the editor; at most 20000 are selected, and the status bar says so when there are more. Keys run commands through VS Code's default key bindings for the platform (Ctrl+S, Ctrl+W, Ctrl+B, Ctrl+J, Ctrl+\, Ctrl+Z and Ctrl+Y, F1 and the rest), including chords, and the menus show the key of each command; a chord in progress is shown in the status bar. Your own bindings go in `keybindings.json` (see Key bindings). Commands that extensions contribute are in the command palette under `Category: Title`, and their key bindings apply. It uses the extension host when a Node.js binary and the checkout from `scripts/fetch-vscode.sh` are found, and reads these environment variables:

Ctrl+P (Cmd+P on macOS) or Go > Go to File... opens a file by name: type parts of its name or path. The same box does more by what its text starts with: `>` lists the commands, which is what Ctrl+Shift+P opens with, and `:` goes to a line, which is what Ctrl+G opens with. It lists the files you opened first, and searches the opened folder with ripgrep, leaving out what `files.exclude`, `search.exclude` and `.gitignore` files say (see the settings below). Without a folder it lists the open documents.

The first button of the activity bar opens the Explorer: the folder as a tree, folders first. One click on the row of a folder expands or collapses it, and Alt+click does so for every folder read below it too; Enter or a double click opens a file in a tab. One click on a file opens it in the preview tab of the focused group, as VS Code does, and leaves the keyboard focus in the tree: the title of a preview tab is in italics, and the next single click replaces it. A tab stays when its document is edited, when its file or its tab is double-clicked, or with Keep Open in the tab's menu or Keep Editor (Ctrl+K Enter) (`workbench.editor.enablePreview`). A folder that holds nothing but one folder shares its row, as `src/main/java`, once it has been opened. Click a name of such a row, or move between them with Left, Right, Home and End, to have rename, new file and folder, delete, the context menu and drags act on that folder; otherwise they act on the innermost. The pointer is a hand over the rows. The Explorer follows the editor: the folders above the file of the active editor open and its row is selected and scrolled into view, without moving the keyboard focus (`explorer.autoReveal`); files of dependencies are left alone (`explorer.autoRevealExclude`). With no folder open it offers Open Folder. `files.exclude` (see the settings below) decides what the tree hides. The tree follows the disk: files that other programs create, delete and rename in the folders that are open appear and disappear without a refresh, and a problem with the watch (the system's limit of watches, lost events) is said in the status bar.

A tab can be pinned, as in VS Code: Pin in its menu, or Pin Editor (Ctrl+K Shift+Enter, which unpins a pinned tab) moves it to the left of its group, where a pin takes the place of its close button and a click on the pin unpins it. Close Others, Close to the Right and Close Saved leave pinned tabs open; Close Editor (Ctrl+W) and a middle click do too, as `workbench.editor.preventPinnedEditorClose` says, while Close in the tab's menu closes it. A new tab opens to the right of the pinned ones, a tab dragged in among them is pinned, a pinned tab dragged past them is unpinned, and the pinned tabs are saved and restored with the editors.

An open file follows the disk. Without unsaved changes it takes what another program writes to it, as one change that undo takes back. With unsaved changes it keeps its text, and saving it asks whether to overwrite the file, to revert to it or to cancel; auto save leaves the file alone and says so in the status bar, and an extension's save fails. `files.saveConflictResolution` `"overwriteFileOnDisk"` writes without asking. The tab of a file that is deleted is struck through until the file is there again, and saving writes it again.

The Explorer creates, renames and deletes files and folders. The commands have VS Code's ids, are in the command palette and in the context menu of the tree (right click), and apply to the selection; a command on one item takes the row that has the focus:

| Command | What it does | Keys (Linux and Windows, macOS) |
| --- | --- | --- |
| `explorer.newFile`, `explorer.newFolder` | New File..., New Folder...: a row with a field for the name at the top of the selected folder, of the folder of the selected file, or of the opened folder when nothing is selected. Enter creates it (a new file opens in an editor) and Escape drops the row | |
| `renameFile` | Rename...: edits the name in its row, without the extension selected. Open files keep their tabs and unsaved changes under the new name | F2, Enter |
| `moveFileToTrash` | Delete: asks, then moves the item to the trash. Without a trash (`files.enableTrash` is `false`) it deletes for good. The tab of a deleted file closes, except when it has unsaved changes, which stay open | Delete, Cmd+Backspace |
| `deleteFile` | Delete Permanently: asks, then deletes the item and what is in it for good | Shift+Delete, Cmd+Alt+Backspace |
| `revealFileInOS` | Opens the file manager on the folder that holds the selected row, or the file of the active editor when the Explorer does not have the focus | |

The keys apply while the tree has the focus and no name is being edited. A name that is empty, starts with a slash, has a separator, is `.` or `..`, or is taken is refused with the reason under the field, as it is typed, and nothing changes. A failure of the system (a folder that cannot be written to, a trash that cannot take the item) is said in the status bar.

Several rows can be selected (Ctrl+click, Shift+click). Dragging them onto a folder, or onto the space below the rows for the opened folder, moves them there after asking (`explorer.confirmDragAndDrop`), or copies them with Ctrl (Cmd on macOS) held when the button is released; a drop on a file is a drop on its folder. The folder under the pointer is highlighted, a closed one opens when the pointer rests on it, and Escape ends the drag. A folder cannot be dropped onto itself or into itself, and a name that is taken asks before it is replaced. Open files follow a move as they follow a rename, a copy leaves them alone, and a move does not replace a file that has unsaved changes. Typing the first letters of a name selects the next row that starts with them, ignoring case, among the rows that show; the letters start again after a short pause.

View > Split Editor Right (Ctrl+\) and Split Editor Down add an empty editor group next to the focused one, each group with its own tabs; Focus Next Group, Focus Previous Group and Close Editor Group move between groups and remove one. Opening a file that is open in another group focuses its tab there, because a document is shown in one group at a time. Dragging a tab onto the tabs of another group moves it there, onto the middle of a group moves it to the end, and onto the nearest quarter of a group's edge splits the group and puts the tab in the new half; Escape cancels the drag.

A right click in the editor, the menu key or Shift+F10 opens the editor's menu: Change All Occurrences (Ctrl+F2, Cmd+F2 on macOS), which selects every occurrence of the word or the selection, then Cut, Copy, Paste and Command Palette.... A right click outside the selections puts the caret there first; one inside a selection keeps every selection. The line numbers have no menu.

The problems that extensions report are marked in the editor as VS Code marks them: a zigzag under errors, warnings and information, three dots under hints, faded unused code and struck-through deprecated code, in the colors of the theme. The marks move with your edits until the extension reports again. The Problems view of the panel (Ctrl+Shift+M, View > Problems) lists them by file; a click shows one and Enter moves to the editor. The left of the status bar counts the errors and warnings, and clicking it shows and hides the view. The view has no filter, and there is no message on hover.

Extensions that provide definitions take you to them: F12 (Go > Go to Definition, and the editor's context menu when a provider serves the file) goes to the definition of the symbol at the cursor, and a click on a word with Ctrl held (Cmd on macOS), or with Alt held when `editor.multiCursorModifier` is `"ctrlCmd"`, goes to the one of that word; while the key is held, the word under the pointer is underlined when it has one. The cursor goes to the start of the definition, and Go > Back returns. Every extension that has a provider for the file is asked, and the places that they find are listed in the quick pick, with their files and lines, when there are several. There is no peek view, and the status bar says when no definition was found.

Ctrl+Shift+O (Cmd+Shift+O on macOS, Go > Go to Symbol in Editor...) lists the symbols that extensions find in the shown document, or type `@` in the box of Go to File: each symbol has the icon of its kind, in the color of the theme, and the name of the symbol that holds it after its name; they are in the order of the document and are filtered as you type. The symbol around the cursor is where the list starts. Moving through the list shows the symbol in the middle of the editor without moving the cursor, Enter puts the cursor on it (Go > Back returns), and Escape scrolls back. A document that no extension provides symbols for says so in the list. The list does not group by kind (`@:`), and deprecated symbols are not struck through.
Resting the mouse on text for `editor.hover.delay` shows a hover, and Ctrl+K Ctrl+I (Cmd+K Cmd+I on macOS, Show or Focus Hover) shows the one at the cursor. It lists the diagnostics there, with their source and code, and then what the hover providers of extensions say, in their order, with their Markdown drawn: paragraphs, headings, emphasis, lists, quotes, code, and links. HTML in the Markdown is shown as text. A link to a web or mail address opens after the same question as other external addresses, and links of any other kind (such as commands) are not links. The hover stays while the mouse is on the text it is about or on the hover, and Escape, typing, a click, scrolling or another editor close it. It does not take the keyboard focus. `editor.hover.enabled` can turn it off or show it only while the key of Go to Definition is held.

The list of suggestions at the caret is filled with the items of the providers of extensions and with the words of the open documents. Ctrl+Space (Ctrl+I, and on macOS Ctrl+Space, Option+Escape and Cmd+I) asks for it, typing a character that a provider names (such as `.`) asks the providers that name it, and typing a word asks them where `editor.quickSuggestions` allows, which is in code by default and not in comments or strings. Typing goes on while the providers answer, and the list opens when they do, already filtered by what was typed. Each item has the icon of its kind and its label with the matching characters marked, and the detail of the selected item is at the right end. Up and Down, Page Up and Page Down move, Enter or Tab (or a click) puts the item in, and Escape closes the list. An item replaces the word that was typed, or the range it names, at every cursor, as one undo step. A snippet is put in with its tab stops filled by their defaults and the first one selected, at every place of its number: Tab goes to the next one and Shift+Tab to the one before, in the order of their numbers with `$0` last, and a tab stop whose text was deleted is passed over. The tab stops are marked while this lasts, which is until the last one is reached, the cursor leaves them, the insertion is undone, or Escape is pressed; Tab then indents again. A snippet accepted inside a placeholder joins the active session: Tab visits the inner tab stops and their final position before continuing with the outer ones, and Shift+Tab goes back through them. While the list of suggestions is open, Tab accepts a suggestion. A choice tab stop such as `${1|one,two,three|}` opens the list with its choices alone, in the order written, even when its current text matches one of them. Accepting a choice replaces every mirror and moves to the next tab stop. Shift+Tab moves to the previous tab stop while the choice list is open; Escape closes the list and keeps the snippet session. The providers of the best score that give something are the ones shown, and the words of the documents count as a provider of the lowest score: they show when no provider of a better score gives an item, and with the items of providers of that score. The words are the runs of letters, digits, underscores and other characters that are not ASCII punctuation, without numbers and the word the caret is in, taken from the document that is edited, then the others that `editor.wordBasedSuggestions` names (the open documents of the same language by default; the open documents are taken in the order of their addresses) and found on a thread of its own, so that typing does not wait for large documents; a document of more than 50 MiB is not read, and at most 10,000 distinct words are taken. Documentation, additional edits and commands of an item, and commit characters are not there yet.

The status bar shows the language of the shown document, from VS Code's languages, the languages that extensions contribute and `files.associations` (see the settings below). Clicking it, the command palette's Change Language Mode, or Ctrl+K M (Cmd+K M on macOS) opens a list that starts with Auto Detect (for a document that has text), which gives up a language picked by hand and lets the file name and the first line decide again, and, for a file with an extension, Configure File Association for '.ext'…, which asks for a language and writes `"*.ext": "<language>"` to `files.associations` in the settings file, for every file with that extension. Under the line `languages (identifier)` come the languages by name, with the id after each and the current one marked: choosing one sets the language of that document until it is closed, whatever its file is called, and the settings do not change it. VS Code's entries for the settings of a language and for the Marketplace are not there.

| Variable | Meaning |
| --- | --- |
| `ANVIL_EXTENSIONS` | unpacked extension directories, separated like `PATH` entries |
| `ANVIL_NODE` | the Node.js binary (default: `node` on `PATH`) |
| `ANVIL_VSCODE_DIR` | the VS Code checkout (default: `.deps/vscode` of the source tree) |
| `ANVIL_RG` | the ripgrep binary that file search runs (default: the one in the VS Code checkout, else `rg` on `PATH`) |
| `ANVIL_EXTENSION_HOST=off` | run the editor without the extension host |
| `ANVIL_NATIVE_FRAME=1` | give the window the system's frame and menu bar instead of its own title bar (Linux and Windows) |

Extension host messages are printed to standard error. Under WSLg the window appears through Wayland or X11; `QT_QPA_PLATFORM=xcb` forces X11.

## Settings

The editor reads a user settings file at startup and again whenever it changes, so edits apply without a restart. The file is JSON with comments and trailing commas, with VS Code's key names and defaults:

| Platform | File |
| --- | --- |
| Linux | `$XDG_CONFIG_HOME/anvil/settings.json`, or `~/.config/anvil/settings.json` |
| macOS | `~/Library/Application Support/anvil/settings.json` |
| Windows | `%APPDATA%\anvil\settings.json` |

A missing file means the defaults; the editor never creates it. Keys can be written flat (`"editor.fontSize": 16`) or nested (`"editor": {"fontSize": 16}`), and keys that nothing reads are kept as written.

| Key | Meaning | Default |
| --- | --- | --- |
| `editor.fontFamily` | Comma-separated font families; the first installed one is used, `monospace` and an unknown list stand for the system's fixed-width font | `'Droid Sans Mono', monospace` on Linux, `Menlo, Monaco, 'Courier New', monospace` on macOS, `Consolas, 'Courier New', monospace` on Windows |
| `editor.fontSize` | Font size in pixels, clamped to 6-100 | 14 (12 on macOS) |
| `window.restoreWindows` | What a start opens again. `"all"`, `"folders"` and `"one"`: the folder of the window closed last, when no folder or file is named; none when that window had none or the folder is gone. `"preserve"`: that folder and its editors also when files are named, which open beside them. `"none"`: nothing | `"all"` |
| `window.zoomLevel` | The zoom of the window, in steps of a factor of 1.2: -8 to 8, decimals allowed, written by View > Appearance > Zoom In, Zoom Out and Reset Zoom (Ctrl+=, Ctrl+-, Ctrl+NumPad0). Every size of the window follows it: the text, the bars, the side bar, the panel, the menus and the quick pick | 0 |
| `editor.tabSize` | Columns per tab stop, an integer of at least 1 (values above 1024 are treated as 1024) | 4 |
| `editor.insertSpaces` | Tab inserts spaces up to the next tab stop when `true`, a tab character when `false` | `true` |
| `editor.detectIndentation` | Each document is indented as its content shows when it is opened; `editor.tabSize` and `editor.insertSpaces` apply to what the content does not decide, and to everything when `false` | `true` |
| `editor.multiCursorModifier` | The key that makes a click add a cursor, or remove the cursor or selection clicked when there are others: `"alt"` (Alt+click), or `"ctrlCmd"` (Ctrl+click, Cmd+click on macOS). Shift with it, or Shift+Alt with `"ctrlCmd"`, selects a rectangle | `"alt"` |
| `editor.columnSelection` | Dragging the mouse selects a rectangle, one selection per line, instead of a stream of text | `false` |
| `editor.doubleClickSelectsBlock` | A double click just after an opening bracket or just before a closing one selects what is between the two, and one just inside the quotes of a string selects the text of the string, instead of a word | `true` |
| `editor.quickSuggestions` | Where the list of suggestions opens by itself while a word is typed: `true`, `false`, or an object with `other` (in code), `comments` and `strings`, each `"on"`, `"inline"` (the same as `"on"`) or `"off"` | `{"other": "on", "comments": "off", "strings": "off"}` |
| `editor.suggestOnTriggerCharacters` | Typing a character that a completion provider names opens the list | `true` |
| `editor.find.history` | Search history: `workspace` keeps the last 100 entries per workspace between sessions; `never` clears and disables it | `workspace` |
| `editor.find.replaceHistory` | Replacement history, with the same values as `editor.find.history` | `workspace` |
| `editor.wordBasedSuggestions` | Which open documents give the words of the list of suggestions: `off`, `currentDocument`, `matchingDocuments` (those of the language of the edited one), `allDocuments`, or `offWithInlineSuggestions`, which is the same as `matchingDocuments` because there are no inline suggestions; `true` and `false` mean `matchingDocuments` and `off` | `offWithInlineSuggestions` |
| `editor.hover.enabled` | Resting the pointer on text shows a hover: `on`, `off`, or `onKeyboardModifier` (only while the key of Go to Definition is held) | `on` |
| `editor.hover.delay` | Milliseconds the pointer rests before the hover shows | `300` |
| `editor.links` | A web address (`http://`, `https://`) under the pointer is underlined while Ctrl is held (Alt when `editor.multiCursorModifier` is `"ctrlCmd"`), and a click with the key opens it in the browser after asking | `true` |
| `editor.autoClosingBrackets` | Typing an opening bracket inserts the closing one too: `"languageDefined"` (before the characters the language allows), `"beforeWhitespace"`, `"always"` or `"never"`. Typing the inserted character steps over it, and Backspace between the two removes both. The pairs are those of the language's configuration | `"languageDefined"` |
| `editor.autoClosingQuotes` | The same for quotes, with the same values. A quote typed after a word is not completed | `"languageDefined"` |
| `editor.autoClosingComments` | The same for the opening of a block comment, such as `/*` | `"languageDefined"` |
| `editor.autoClosingOvertype` | Typing a closing character with the caret before the same character steps over it: `"auto"` (only one that typing inserted, which stays known through edits of the text by an extension or another view of the document), `"always"` (any, except a quote after a backslash) or `"never"` | `"auto"` |
| `editor.autoClosingDelete` | Backspace between the two characters of a pair removes both: `"auto"` (only when typing inserted the closing character), `"always"` or `"never"` | `"auto"` |
| `editor.autoSurround` | Typing a bracket or quote with text selected puts the pair around it: `"languageDefined"`, `"quotes"`, `"brackets"` or `"never"` | `"languageDefined"` |
| `editor.autoIndent` | How much Enter and typing indent: `"full"` (the indentation rules of the language, so that closing brackets and keywords are outdented), `"advanced"` (the language's rules for Enter, such as continuing a block comment), `"brackets"` (one level more after an opening bracket, and a line of its own for a closing one), `"keep"` (the indentation of the line) or `"none"` | `"full"` |
| `editor.useTabStops` | Backspace in the indentation of a line deletes back to the previous tab stop, and Indent Line and Outdent Line move a line to the next or previous one, when `true`. When `false`, Backspace deletes one character, and the commands add or take off one level | `true` |
| `editor.trimAutoWhitespace` | Indentation that Enter or Tab inserted on a line that was then left blank is removed by the next edit, when `true` | `true` |
| `editor.matchBrackets` | Which brackets get a box for a caret, in a focused editor: `"near"` for the pair the caret touches, `"always"` for that and otherwise the pair around the caret, or `"never"`. Where the language has a grammar, brackets in strings, comments and regular expressions are not brackets, as for Go to Bracket and Expand Selection | `"always"` |
| `editor.selectionHighlight` | The other matches of the selected text are marked, when it is within a line, at most 200 characters long and more than blanks. The match case and whole word options of the find bar apply | `true` |
| `editor.occurrencesHighlight` | The occurrences of the word at the caret are marked as whole words in the same case, in a focused editor: `"singleFile"`, `"multiFile"` (which marks in the same way) or `"off"` | `"singleFile"` |
| `editor.guides.indentation` | A vertical line for each level of indentation, as wide as the tab size, in `editorIndentGuide.background1`; blank lines inside a block have them too | `true` |
| `editor.guides.highlightActiveIndentation` | The guide of the block around the caret is drawn in `editorIndentGuide.activeBackground1`: `true`, `"always"` (the same) or `false` | `true` |
| `editor.renderWhitespace` | Which spaces and tabs get a mark (a dot for a space, an arrow for a tab, in `editorWhitespace.foreground`): `"none"`, `"boundary"` (all but a single space between words), `"selection"` (inside selections), `"trailing"` (at the end of the line) or `"all"` | `"selection"` |
| `editor.wordWrap` | Where long lines wrap: `"off"` (nowhere), `"on"` (at the width of the editor), `"wordWrapColumn"` (at `editor.wordWrapColumn`) or `"bounded"` (at the smaller of the two). View > Word Wrap (Alt+Z) turns wrapping on or off for one file until it is closed, without changing the setting | `"off"` |
| `editor.wordWrapColumn` | The column that `"wordWrapColumn"` and `"bounded"` wrap at, an integer of at least 1 | 80 |
| `editor.mouseWheelScrollSensitivity` | Multiplies how far a turn of the mouse wheel scrolls the editor, 50 pixels a notch at 1. A negative number reverses the direction, and 0 stands for 1 | 1 |
| `editor.fastScrollSensitivity` | Multiplies the sensitivity while Alt is held; 0 or less stands for 5 | 5 |
| `editor.scrollPredominantAxis` | A turn of the wheel or touchpad in two directions at once scrolls only in the larger one. Shift turns a vertical turn sideways | `true` |
| `editor.scrollBeyondLastLine` | The editor scrolls until the last line is at the top when `true`, at the bottom when `false` | `true` |
| `editor.scrollBeyondLastColumn` | The characters that the editor scrolls past the longest line, 0 or more. Not used where lines wrap at the width of the editor | 4 |
| `editor.smoothScrolling` | The editor moves to a new scroll position over an eighth of a second instead of jumping there: for a mouse wheel, Page Up and Page Down, and a caret that is shown from out of view. A touchpad, a scroll bar and a drag of the mouse scroll at once | `false` |
| `editor.renderControlCharacters` | Control characters are drawn as symbols (white on red) when `true` | `true` |
| `workbench.colorTheme` | The color theme, by id or label: one of the ten that ship with the editor, or one that an extension contributes in `contributes.themes` (the `uiTheme` of the manifest decides its kind) | `"Dark 2026"` |
| `workbench.editor.enablePreview` | A single click on a file in the Explorer opens it in a preview tab, which the next preview replaces and which an edit keeps; `false` opens an ordinary tab, and turns the previews that are open into ordinary tabs | `true` |
| `workbench.editor.enablePreviewFromQuickOpen` | Go to File opens its file in a preview tab as well; it has no effect while `workbench.editor.enablePreview` is `false` | `false` |
| `workbench.editor.preventPinnedEditorClose` | Which ways of closing a pinned tab are refused: `"keyboardAndMouse"` refuses Close Editor and a middle click, `"keyboard"` only Close Editor, `"mouse"` only a middle click, `"never"` neither. Close Editor on a pinned tab that it refuses to close shows the tab used last that is not pinned | `"keyboardAndMouse"` |
| `workbench.editor.focusRecentEditorAfterClose` | Closing the active tab shows the tab that was shown before it when `true`, its right neighbor (the left one for the last tab) when `false` | `true` |
| `window.commandCenter` | Shows the box in the middle of the title bar that shows the workspace name and opens the command palette (custom title bar only) | `true` |
| `workbench.layoutControl.enabled` | Shows the buttons in the title bar that show and hide the side bar and the panel (custom title bar only) | `true` |
| `window.titleBarStyle` | `"custom"`: on Linux and Windows the window has no frame and draws its own title bar, with the menus and the window buttons in it; `"native"`: the window has the system's frame and the menus below it. macOS always has the system's frame. Read when the window opens, so a change applies after a restart | `"custom"` |
| `files.eol` | Line ending of new documents: `"\n"`, `"\r\n"` or `"auto"` (CRLF on Windows, LF elsewhere). Opened files keep their own | `"auto"` |
| `editor.comments.insertSpace` | A space follows the token of a line comment and goes inside a block comment, when `true` | `true` |
| `editor.comments.ignoreEmptyLines` | Toggle Line Comment leaves lines with nothing on them alone, when `true` | `true` |
| `workbench.statusBar.visible` | Shows the status bar | `true` |
| `workbench.tips.enabled` | An empty editor area lists commands and their keys | `true` |
| `workbench.sideBar.location` | The edge of the window the primary side bar and the activity bar are at: `"left"` or `"right"` | `"left"` |
| `workbench.activityBar.location` | `"default"` shows the activity bar beside the side bar and `"hidden"` hides it; `"top"` and `"bottom"` are accepted and show it as `"default"` | `"default"` |
| `workbench.editor.restoreEditors` | A workspace gets back the editor groups and file tabs it was left with, at a start that names no files and when its folder is opened | `true` |
| `workbench.editor.untitled.labelFormat` | What an untitled document is named after: `"content"` (its first line, with `Untitled-1` beside it on its tab) or `"name"` (`Untitled-1`) | `"content"` |
| `workbench.editor.showTabs` | How a group shows its editors: `"multiple"` (a tab for each), `"single"` (only the active one, as a tab as wide as the group) or `"none"` (no strip of tabs; the group keeps its editor). View > Appearance > Tab Bar sets it | `"multiple"` |
| `zenMode.showTabs` | The same, while Zen Mode is on | `"multiple"` |
| `zenMode.fullScreen` | Zen Mode also puts the window into full screen (and leaves it when Zen Mode ends, unless the window was full screen before) | `true` |
| `zenMode.centerLayout` | Zen Mode also centers the editor area | `true` |
| `zenMode.hideStatusBar` | Zen Mode also hides the status bar | `true` |
| `zenMode.hideActivityBar` | Zen Mode also hides the activity bar | `true` |
| `files.autoSave` | When a document with a file and unsaved changes is saved by itself: `"off"`, `"afterDelay"` (`files.autoSaveDelay` after its last change), `"onFocusChange"` (when its editor loses the focus, another tab replaces it, or the window loses the focus) or `"onWindowChange"` (when the window loses the focus). With the last two, closing an editor, the window or a folder saves the document in place of asking, and asks only when it cannot be saved; with `"afterDelay"`, closing the window or a folder does too, without waiting for the delay. A document that is asked about is not saved by itself, so Discard leaves the file as it is. Untitled documents are never saved. File > Auto Save switches between `"off"` and `"afterDelay"` | `"off"` |
| `files.autoSaveDelay` | Milliseconds between the last change and the save, with `"afterDelay"` (0 to 86400000) | `1000` |
| `files.trimTrailingWhitespace` | Saving removes the spaces and tabs at the ends of lines. A save after a delay keeps what is before a caret on its line | `false` |
| `files.insertFinalNewline` | Saving adds a line break after a last line that has more than spaces and tabs | `false` |
| `files.trimFinalNewlines` | Saving removes the empty lines at the end, after the line break of the last other line. A save after a delay keeps the lines up to the last caret | `false` |
| `files.saveConflictResolution` | What saving does with a file that another program changed: `"askUser"` asks (an automatic save and a save that an extension asks for fail), `"overwriteFileOnDisk"` writes over it | `"askUser"` |
| `files.associations` | An object from a glob to a language id that decides the language of the files it matches before any language's own rules, as in `{"*.cfg": "ini", "**/.config/*": "json"}`. A pattern with a `/` is matched against the whole path and any other against the file name, ignoring case. The language shows in the status bar. An entry whose value is not a language id is skipped and logged | `{}` |
| `files.exclude` | An object from a glob to `true` or `false` of the files and folders the Explorer hides, matched against the path relative to the opened folder, as in `{"**/node_modules": true}`. The entries are laid over VS Code's defaults (`**/.git`, `**/.svn`, `**/.hg`, `**/.jj`, `**/.DS_Store`, `**/Thumbs.db`), so a default stays hidden unless it is set to `false`. An entry whose value is an object (a `when` condition) is skipped and logged. A change applies to the open tree without collapsing it | the defaults above |
| `search.exclude` | An object from a glob to `true` or `false` of what file search leaves out besides `files.exclude`, over which it lies: `**/node_modules`, `**/bower_components` and `**/*.code-search` unless set to `false` | those three |
| `search.useIgnoreFiles` | Whether file search respects `.gitignore` and `.ignore` files | `true` |
| `search.useGlobalIgnoreFiles` | Whether it also respects the user's global ignore file of git | `false` |
| `search.useParentIgnoreFiles` | Whether it also respects the ignore files in the folders above the searched one | `false` |
| `search.followSymlinks` | Whether file search follows symbolic links | `true` |
| `explorer.autoReveal` | `true` selects the file of the active editor in the Explorer and scrolls to it, `"focusNoScroll"` selects it without scrolling, `false` leaves the Explorer as it is | `true` |
| `explorer.autoRevealExclude` | An object from a glob to `true` or `false` of the files and folders that the Explorer does not select for the editor: a file that matches, or that is in a folder that matches, leaves the tree as it is. Globs are matched against the path relative to the opened folder, or against the whole path when they are absolute. The entries are laid over the defaults, so a default stays unless it is set to `false`. An entry whose value is an object (a `when` condition) is skipped and logged | `**/node_modules`, `**/bower_components` |
| `explorer.confirmDelete` | Whether the Explorer asks before it deletes | `true` |
| `explorer.compactFolders` | Whether a folder that holds nothing but one folder shares a row of the Explorer with it, as `src/main/java` | `true` |
| `workbench.tree.expandMode` | `"singleClick"` opens and closes a folder of the Explorer with one click on its row, `"doubleClick"` with a double click; the arrow beside the name takes one click in both | `"singleClick"` |
| `explorer.confirmDragAndDrop` | Whether the Explorer asks before dragging moves items; "Do not ask me again" in the question writes `false` | `true` |
| `files.enableTrash` | Whether the Explorer moves what it deletes to the trash; without it a delete is for good | `true` |

Extensions read the settings with `workspace.getConfiguration()`, over the defaults of the settings they contribute and of the settings in this table (except `files.associations`, `files.exclude` and the `search.` settings, which have no value until the file sets one), and are told of changes; they also see the per-language sections (`"[python]": {...}`), which the editor itself does not apply. The tab size and `insertSpaces` are also what extensions see in `TextEditor.options`. A file with a syntax error, or a value of the wrong type, leaves the previous settings in force; the problem is shown once in the status bar with its line and column or key name, and is written to standard error.

A command that changes a setting edits `settings.json` in place, so your comments, order and formatting stay, and the change is in force at once. When the file cannot be edited safely (it has a syntax error, it is open in a tab with unsaved changes, or it changed while the command ran), the file is left as it is, the setting changes for the running window only, and the status bar says why.

## Key bindings

Lines are worked on with VS Code's keys: Alt+Up and Down move them, Ctrl+Shift+K deletes them, and Ctrl+Enter and Ctrl+Shift+Enter insert a line below and above (Cmd instead of Ctrl on macOS, where Ctrl+J joins lines). Join Lines on other platforms, Sort Lines Ascending and Sort Lines Descending are run from the command palette.

The editor reads `keybindings.json` from the same directory as `settings.json` at startup and again whenever it changes. The file is JSON with comments and trailing commas, and an array of entries as in VS Code:

```jsonc
[
  { "key": "ctrl+alt+p", "command": "workbench.action.showCommands" },
  { "key": "ctrl+k ctrl+t", "command": "workbench.action.togglePanel", "when": "editorTextFocus" },
  { "key": "ctrl+b", "command": "-workbench.action.toggleSidebarVisibility" }
]
```

A key is one to four steps (`ctrl+k ctrl+c`), a `when` is VS Code's context key expression, and a command that starts with `-` removes the default bindings of that command. Your bindings win over the default ones, and among them the later entry wins. A missing file means the default bindings; the editor never creates it. A file with a syntax error leaves the previous bindings in force, and an entry that cannot be used is skipped while the others apply; each problem is shown once in the status bar and written to standard error. Only the key spelling of the platform you run on is read, and the `mac`, `win` and `linux` fields of an entry are not.

## Window state

The window opens with the size, position and layout it had when it was last closed: the sidebar and the panel, their sizes and the views they show. The visibility, the views and the expanded folders of the Explorer are remembered for each folder. A folder shows the sidebar with the Explorer until it is hidden there; a window without a folder starts with it hidden, and the panel starts hidden in both. Opening or closing a folder changes to the layout saved for it. A start without arguments opens the folder of the window closed last (`window.restoreWindows`). The editor groups and their tabs of files are remembered for each folder, and for the window without one, and come back at a start and when the folder is opened (`workbench.editor.restoreEditors`); untitled documents and unsaved changes are not kept, and a window asks about them before it closes them. The editor keeps this in the `state` directory next to `settings.json`; deleting it restores the defaults.

## Extension host tests

`scripts/fetch-vscode.sh` fetches and transpiles the pinned VS Code release into `.deps/vscode` and builds the two native modules the extension host uses (this needs make, a C++ compiler and Python). With it and Node.js on `PATH`, the integration test starts the real extension host and runs an extension command; without them that test is skipped.

## Syntax highlighting

`scripts/fetch-tree-sitter.sh` downloads the pinned versions of the tree-sitter runtime (a commit of its development line) and the pinned releases of the grammars into `.deps/tree-sitter`, and checks each archive against its SHA-256 (`--check` verifies what is already there without downloading). When that directory exists at configure time the build compiles them as C into the core library and defines `ANVIL_TREE_SITTER`; this needs a C compiler besides the C++ one. Without it everything else builds, the editor has no syntax highlighting, and the tests of the highlighter are skipped. Documents in these languages are highlighted, with the colors that the color theme gives the scopes of VS Code's grammars: JSON (with or without comments, as `settings.json` and `tsconfig.json` have them), C, C++, JavaScript (and JSX), TypeScript (and TSX) and Markdown (the blocks and what is inside them, not the code in fences). A document of more than 5 MiB is not highlighted, and neither is a line of more than 10,000 characters.

## Benchmarks

`cmake --preset linux-clang-release -DANVIL_BUILD_BENCHMARKS=ON` builds `bin/anvil_text_bench` (Google Benchmark), which compares the text buffer with a plain string.

## Layout

| Path | Contents |
| --- | --- |
| `src/core` | Text buffer, documents, editing commands, encoding, JSON with comments and settings, with no UI or OS dependencies |
| `src/exthost` | Extension host protocol: codecs, session, and host process launcher |
| `src/platform` | Per-OS code behind portable interfaces |
| `src/search` | Listing the files of a folder with ripgrep |
| `src/ui` | Qt Widgets user interface: main window, editor view, extension host bridge |
| `src/app` | The `anvil` executable |
| `resources` | Files the editor ships with: the color themes and the icon font of VS Code |
| `tests` | Unit tests, mirroring `src` |

## License

Anvil is released under the [MIT License](LICENSE). The extension host it runs comes from the VS Code repository (also MIT) and is fetched at build time by `scripts/fetch-vscode.sh`; it is not part of this repository.

The color themes in `resources/themes` are VS Code's default themes, copied unchanged from its `theme-defaults` extension under the VS Code MIT license (`resources/themes/LICENSE-vscode.txt`); see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The default theme is the `workbench.colorTheme` setting's default, `Dark 2026`, VS Code's default in the pinned release.

The icons are from VS Code's [Codicons](https://github.com/microsoft/vscode-codicons), Copyright (c) Microsoft Corporation, licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The font is embedded unchanged; the license text is `resources/codicons/LICENSE-codicons.txt`.

The icons of languages are those of VS Code's Seti file icon theme, from [Seti UI](https://github.com/jesseweed/seti-ui), Copyright (c) 2014 Jesse Weed, under the MIT license. The font is embedded unchanged; the notice is `resources/seti/LICENSE-seti.txt`.
