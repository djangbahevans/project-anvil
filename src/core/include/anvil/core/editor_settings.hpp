#pragma once

#include "anvil/core/auto_closing.hpp"
#include "anvil/core/error.hpp"
#include "anvil/core/language_registry.hpp"
#include "anvil/core/settings.hpp"
#include "anvil/core/text_file.hpp"
#include "anvil/core/wheel_scroll.hpp"

#include <expected>
#include <string>
#include <vector>

namespace anvil::core {

// What the settings default to on a platform. The values are VS Code's per-platform defaults;
// `platform::editor_defaults()` supplies them, so that core holds no per-OS code.
struct EditorDefaults {
    // A comma-separated list of families, with quotes around names that need them.
    std::string font_family = "'Droid Sans Mono', monospace";
    int font_size = 14;
    // The line ending that `files.eol: "auto"` stands for.
    LineEnding auto_line_ending = LineEnding::lf;
    // The color theme when `workbench.colorTheme` is not set: VS Code's default in the pinned
    // release, which is the `id` of one of the themes in resources/themes/themes.json.
    std::string color_theme = "Dark 2026";
    // The distance between lines as a multiple of the font size: VS Code's, which is 1.5 on macOS.
    double line_height_ratio = 1.35;
};

// Whether the window draws its own title bar (`custom`) or has the system's frame (`native`).
enum class TitleBarStyle { custom, native };

// files.autoSave: when a document with a file and unsaved changes is saved without being asked.
enum class AutoSave { off, after_delay, on_focus_change, on_window_change };

// editor.renderWhitespace: which spaces and tabs the editor draws a mark for.
enum class RenderWhitespace { none, boundary, selection, trailing, all };

// editor.matchBrackets: which brackets the editor outlines for a caret: none, those of the pair the
// caret touches, or else also those of the pair around it.
enum class MatchBrackets { never, near, always };

// editor.wordWrap: where the lines of the editor wrap: nowhere, at the width of the view, at
// editor.wordWrapColumn, or at the smaller of the two.
enum class WordWrap { off, on, word_wrap_column, bounded };

// editor.multiCursorModifier: the key that makes a click add a cursor. `ctrl_cmd` is Ctrl, or Cmd
// on macOS.
enum class MultiCursorModifier { alt, ctrl_cmd };

// editor.hover.enabled: whether the pointer resting on text shows a hover. `on_keyboard_modifier`
// shows it only while the key that goes to definition is held.
enum class HoverEnabled { off, on, on_keyboard_modifier };

// editor.wordBasedSuggestions: which open documents give the words of the list of suggestions.
// `offWithInlineSuggestions`, VS Code's default, turns the words off only where inline suggestions
// exist, which they do not here, and so counts as `matching_documents`.
enum class WordBasedSuggestions { off, current_document, matching_documents, all_documents };

// window.restoreWindows: what a start opens again. With one window to a process, `all`, `folders`
// and `one` open the folder of the window closed last when nothing is named, `preserve` also when
// files are, and `none` never does.
enum class RestoreWindows { preserve, all, folders, one, none };

// workbench.sideBar.location: the edge of the window the primary side bar is on.
enum class SideBarLocation { left, right };

// workbench.activityBar.location. `top` and `bottom` are valid values that the window shows as
// `standard`, because the activity bar has no place other than beside the side bar yet.
enum class ActivityBarLocation { standard, top, bottom, hidden };

// workbench.editor.showTabs and zenMode.showTabs: every editor of a group is a tab, only the active
// editor is shown as one large tab, or the group has no strip of tabs.
enum class TabsMode { multiple, single, none };

// workbench.editor.preventPinnedEditorClose: which ways of closing the active tab leave a pinned
// tab open, the keyboard (Close Editor) and a middle click.
enum class PreventPinnedClose { keyboard_and_mouse, keyboard, mouse, never };

inline bool prevents_keyboard_close(PreventPinnedClose mode) {
    return mode == PreventPinnedClose::keyboard_and_mouse || mode == PreventPinnedClose::keyboard;
}

inline bool prevents_mouse_close(PreventPinnedClose mode) {
    return mode == PreventPinnedClose::keyboard_and_mouse || mode == PreventPinnedClose::mouse;
}

// workbench.editor.untitled.labelFormat: what an untitled document is named after.
enum class UntitledLabel { content, name };

// files.saveConflictResolution: what saving does with a file that another program changed.
enum class SaveConflictResolution { ask_user, overwrite_file_on_disk };

// workbench.tree.expandMode: which clicks open and close a folder of a tree.
enum class TreeExpandMode { single_click, double_click };

// explorer.autoReveal: what the Explorer does with the file of the active editor. `true` selects
// it and scrolls to it, "focusNoScroll" selects it and `false` does nothing.
enum class AutoReveal { on, focus_no_scroll, off };

// What is done to a document as it is saved: files.trimTrailingWhitespace,
// files.insertFinalNewline and files.trimFinalNewlines (see save_participants.hpp).
struct SaveParticipants {
    bool trim_trailing_whitespace = false;
    bool insert_final_newline = false;
    bool trim_final_newlines = false;

    friend bool operator==(const SaveParticipants&, const SaveParticipants&) = default;
};

// editor.quickSuggestions: where the list of suggestions opens by itself while a word is typed,
// by what the caret is in. `inline` shows the suggestion in the text in VS Code, which is not done
// here, and counts as on.
struct QuickSuggestions {
    bool other = true;
    bool comments = false;
    bool strings = false;

    friend bool operator==(const QuickSuggestions&, const QuickSuggestions&) = default;
};

// The editor's settings, read from `Settings` with VS Code's key names, ranges and defaults.
struct EditorSettings {
    static constexpr int min_font_size = 6;
    static constexpr int max_font_size = 100;
    static constexpr int max_tab_size = 1024;
    static constexpr int max_word_wrap_column = 1 << 30;
    static constexpr int max_hover_delay_ms = 10000;
    static constexpr int max_scroll_beyond_last_column = 1 << 30;
    static constexpr int max_auto_save_delay = 24 * 60 * 60 * 1000;

    // editor.fontFamily
    std::string font_family;
    // editor.fontSize, in pixels
    int font_size = 14;
    // The distance between lines as a multiple of the font size, from EditorDefaults
    double line_height_ratio = 1.35;
    // window.zoomLevel: the level of the window's zoom, from -8 to 8 (see `zoom_factor`); the
    // editor's font is `font_size` scaled by it
    double zoom_level = 0;
    // editor.tabSize
    int tab_size = 4;
    bool find_history = true;
    bool replace_history = true;
    // editor.insertSpaces
    bool insert_spaces = true;
    // editor.detectIndentation: a document's own indentation stands for the two settings above
    bool detect_indentation = true;
    // files.eol, with "auto" resolved: the line ending of new documents
    LineEnding line_ending = LineEnding::lf;
    // workbench.colorTheme: the `id` of a color theme, or its label when it has no id
    std::string color_theme;
    // workbench.editor.focusRecentEditorAfterClose: closing the active tab activates the tab used
    // before it, and not the neighbor
    bool focus_recent_editor_after_close = true;
    // workbench.editor.enablePreview: opening a file with a single click shows it in a preview
    // tab, which the next preview replaces
    bool enable_preview = true;
    // workbench.editor.enablePreviewFromQuickOpen: Go to File opens previews too
    bool enable_preview_from_quick_open = false;
    // workbench.editor.preventPinnedEditorClose
    PreventPinnedClose prevent_pinned_close = PreventPinnedClose::keyboard_and_mouse;

    // editor.multiCursorModifier
    MultiCursorModifier multi_cursor_modifier = MultiCursorModifier::alt;
    bool spread_multi_cursor_paste = true;
    // editor.columnSelection: dragging the mouse selects a rectangle
    bool column_selection = false;
    // editor.doubleClickSelectsBlock: a double click just inside a bracket or a quote selects what
    // is between it and its pair
    bool double_click_selects_block = true;
    // editor.links: a web address under the pointer is underlined while the key of Go to
    // Definition is held, and a click with it opens the address
    bool links = true;

    // editor.autoClosingBrackets, editor.autoClosingQuotes, editor.autoClosingComments and
    // editor.autoSurround
    AutoClosing auto_closing_brackets = AutoClosing::language_defined;
    AutoClosing auto_closing_quotes = AutoClosing::language_defined;
    AutoClosing auto_closing_comments = AutoClosing::language_defined;
    // editor.autoClosingDelete and editor.autoClosingOvertype.
    AutoClosingEdit auto_closing_delete = AutoClosingEdit::inserted;
    AutoClosingEdit auto_closing_overtype = AutoClosingEdit::inserted;
    AutoSurround auto_surround = AutoSurround::language_defined;
    // editor.autoIndent
    AutoIndent auto_indent = AutoIndent::full;
    // editor.useTabStops
    bool use_tab_stops = true;
    // editor.trimAutoWhitespace
    bool trim_auto_whitespace = true;

    SaveParticipants save_participants;

    // files.autoSave
    AutoSave auto_save = AutoSave::off;
    // files.autoSaveDelay, in milliseconds: how long after its last change a document is saved
    // when `auto_save` is `after_delay`
    int auto_save_delay = 1000;

    // editor.wordWrap
    WordWrap word_wrap = WordWrap::off;
    // editor.wordWrapColumn
    int word_wrap_column = 80;

    // editor.mouseWheelScrollSensitivity, editor.fastScrollSensitivity and
    // editor.scrollPredominantAxis
    WheelSettings wheel;
    // editor.scrollBeyondLastLine: the editor scrolls until the last line is at the top
    bool scroll_beyond_last_line = true;
    // editor.scrollBeyondLastColumn: the characters that the editor scrolls past the longest line
    int scroll_beyond_last_column = 4;
    // editor.smoothScrolling: the editor moves to a new scroll position instead of jumping there
    bool smooth_scrolling = false;

    // editor.renderWhitespace
    RenderWhitespace render_whitespace = RenderWhitespace::selection;
    // editor.renderControlCharacters: control characters are drawn as symbols
    bool render_control_characters = true;
    // editor.matchBrackets
    MatchBrackets match_brackets = MatchBrackets::always;
    // editor.selectionHighlight: the other matches of the selected text are marked
    bool selection_highlight = true;
    // editor.occurrencesHighlight: the occurrences of the word at the caret are marked
    bool occurrences_highlight = true;
    // editor.quickSuggestions
    QuickSuggestions quick_suggestions;
    // editor.suggestOnTriggerCharacters: typing a character that a provider names opens the list
    bool suggest_on_trigger_characters = true;
    // editor.wordBasedSuggestions
    WordBasedSuggestions word_based_suggestions = WordBasedSuggestions::matching_documents;
    // editor.hover.enabled
    HoverEnabled hover_enabled = HoverEnabled::on;
    // editor.hover.delay: how long the pointer rests before the hover shows, in milliseconds
    int hover_delay_ms = 300;
    // editor.guides.indentation: a vertical line for each level of indentation
    bool indent_guides = true;
    // editor.guides.highlightActiveIndentation: the guide of the block around the caret stands out
    bool highlight_active_indent_guide = true;

    // window.titleBarStyle: read when the window is created, so a change applies after a restart
    TitleBarStyle title_bar_style = TitleBarStyle::custom;

    // window.commandCenter: the title bar shows the box that opens the command palette
    bool command_center = true;
    // workbench.layoutControl.enabled: the title bar shows the buttons that toggle the side bar and
    // the panel
    bool layout_controls = true;

    // workbench.editor.restoreEditors: a workspace gets back the editors it was left with
    bool restore_editors = true;
    // workbench.editor.untitled.labelFormat
    UntitledLabel untitled_label = UntitledLabel::content;
    // window.restoreWindows
    RestoreWindows restore_windows = RestoreWindows::all;
    // explorer.compactFolders: chains of single folders share a row of the Explorer
    bool explorer_compact_folders = true;
    // explorer.autoReveal
    AutoReveal explorer_auto_reveal = AutoReveal::on;
    // workbench.tree.expandMode
    TreeExpandMode tree_expand_mode = TreeExpandMode::single_click;
    // files.saveConflictResolution
    SaveConflictResolution save_conflict_resolution = SaveConflictResolution::ask_user;

    // workbench.tips.enabled: an empty editor area lists commands and their keys
    bool tips_enabled = true;
    // workbench.statusBar.visible
    bool status_bar_visible = true;
    // workbench.sideBar.location
    SideBarLocation side_bar_location = SideBarLocation::left;
    // workbench.activityBar.location, where "default" is `standard`
    ActivityBarLocation activity_bar_location = ActivityBarLocation::standard;

    // workbench.editor.showTabs
    TabsMode show_tabs = TabsMode::multiple;
    // zenMode.showTabs: what `show_tabs` is while Zen Mode is on
    TabsMode zen_show_tabs = TabsMode::multiple;
    // editor.comments.insertSpace: a space follows a line comment token and goes inside a block
    // comment
    bool comments_insert_space = true;
    // editor.comments.ignoreEmptyLines: Toggle Line Comment leaves lines with nothing on them alone
    bool comments_ignore_empty_lines = true;
    // zenMode.fullScreen: turning on Zen Mode also puts the window into full screen
    bool zen_full_screen = true;
    // zenMode.centerLayout: turning on Zen Mode also centers the editor area
    bool zen_center_layout = true;
    // zenMode.hideStatusBar, zenMode.hideActivityBar: Zen Mode hides the part
    bool zen_hide_status_bar = true;
    bool zen_hide_activity_bar = true;
    // explorer.confirmDelete: the Explorer asks before it deletes
    bool explorer_confirm_delete = true;
    // `explorer.confirmDragAndDrop`: whether the Explorer asks before a drag moves items.
    bool explorer_confirm_drag_and_drop = true;
    // files.enableTrash: the Explorer moves what it deletes to the trash; without it a delete is
    // for good
    bool enable_trash = true;

    friend bool operator==(const EditorSettings&, const EditorSettings&) = default;

    // Absent keys take their defaults, and numbers outside their range are clamped (font size to
    // 6-100, zoom level to -8-8, tab size to 1-1024: the upper bound keeps a typo from making Tab
    // insert gigabytes; the word wrap column to 1-2^30; the columns scrolled beyond the last one to
    // 0-2^30; the auto save delay to 0 ms-24 h). A wheel sensitivity of 0 stands for 1, and a fast
    // scroll sensitivity of 0 or less for 5. A value
    // of the wrong type, an `editor.wordWrap` that is not "off", "on", "wordWrapColumn" or
    // "bounded", a `files.eol`
    // that is not one of "\n", "\r\n" and "auto", an `editor.multiCursorModifier` that is not "alt"
    // or "ctrlCmd", an `editor.renderWhitespace` that is not "none", "boundary", "selection",
    // "trailing" or "all", a `files.autoSave` that is not "off", "afterDelay", "onFocusChange" or
    // "onWindowChange", a `workbench.sideBar.location` that is not "left" or "right", a
    // `workbench.activityBar.location` that is not "default", "top", "bottom" or "hidden", a
    // `workbench.editor.showTabs` or `zenMode.showTabs` that is not "multiple", "single" or "none",
    // a `workbench.editor.preventPinnedEditorClose` that is not "keyboardAndMouse", "keyboard",
    // "mouse" or "never", an `explorer.autoReveal` that is not true, false or "focusNoScroll", or a
    // `window.titleBarStyle` that is not "custom" or "native", fails with
    // ErrorCode::invalid_argument and a message that names every offending key.
    static std::expected<EditorSettings, Error> from_settings(const Settings& settings,
                                                              const EditorDefaults& defaults);
};

// The defaults of the settings that `EditorSettings` reads, as a settings file with a flat key for
// each would spell them.
Settings default_settings(const EditorDefaults& defaults);

// The user's `files.associations`: an object from a glob to a language id. An entry whose value is
// not a non-empty string, and a setting that is not an object, is skipped with a problem that
// names it, so that one mistake does not take the other associations away. The entries are in the
// order of the keys of the parsed object, which is alphabetical.
struct FileAssociations {
    std::vector<FileAssociation> associations;
    std::vector<std::string> problems;
};
FileAssociations read_file_associations(const Settings& settings);

} // namespace anvil::core
