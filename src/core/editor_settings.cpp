#include "anvil/core/editor_settings.hpp"

#include "anvil/core/zoom.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>
#include <vector>

namespace anvil::core {
namespace {

bool is_blank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

int clamped(double value, int minimum, int maximum) {
    return static_cast<int>(
        std::lround(std::clamp(value, static_cast<double>(minimum), static_cast<double>(maximum))));
}

} // namespace

std::expected<EditorSettings, Error> EditorSettings::from_settings(const Settings& settings,
                                                                   const EditorDefaults& defaults) {
    EditorSettings result;
    result.font_family = defaults.font_family;
    result.font_size = defaults.font_size;
    result.line_height_ratio = defaults.line_height_ratio;
    result.line_ending = defaults.auto_line_ending;
    result.color_theme = defaults.color_theme;
    std::vector<std::string> problems;

    if (settings.contains("editor.fontFamily")) {
        if (const auto family = settings.get<std::string>("editor.fontFamily")) {
            if (!is_blank(*family)) {
                result.font_family = *family;
            }
        } else {
            problems.emplace_back("editor.fontFamily must be a string");
        }
    }
    if (settings.contains("editor.fontSize")) {
        if (const auto size = settings.get<double>("editor.fontSize")) {
            result.font_size = clamped(*size, min_font_size, max_font_size);
        } else {
            problems.emplace_back("editor.fontSize must be a number");
        }
    }
    if (settings.contains("window.zoomLevel")) {
        if (const auto level = settings.get<double>("window.zoomLevel")) {
            result.zoom_level = std::clamp(*level, min_zoom_level, max_zoom_level);
        } else {
            problems.emplace_back("window.zoomLevel must be a number");
        }
    }
    if (settings.contains("editor.tabSize")) {
        if (const auto size = settings.get<std::int64_t>("editor.tabSize")) {
            result.tab_size = clamped(static_cast<double>(*size), 1, max_tab_size);
        } else {
            problems.emplace_back("editor.tabSize must be an integer");
        }
    }
    for (const auto& [key, member] :
         {std::pair{"editor.find.history", &EditorSettings::find_history},
          std::pair{"editor.find.replaceHistory", &EditorSettings::replace_history}}) {
        if (!settings.contains(key)) {
            continue;
        }
        const auto mode = settings.get<std::string>(key);
        if (mode == "workspace" || mode == "never") {
            result.*member = mode == "workspace";
        } else {
            problems.emplace_back(std::string(key) + R"( must be "never" or "workspace")");
        }
    }
    if (settings.contains("editor.insertSpaces")) {
        if (const auto insert = settings.get<bool>("editor.insertSpaces")) {
            result.insert_spaces = *insert;
        } else {
            problems.emplace_back("editor.insertSpaces must be true or false");
        }
    }
    if (settings.contains("editor.detectIndentation")) {
        if (const auto detect = settings.get<bool>("editor.detectIndentation")) {
            result.detect_indentation = *detect;
        } else {
            problems.emplace_back("editor.detectIndentation must be true or false");
        }
    }
    if (settings.contains("workbench.colorTheme")) {
        if (const auto theme = settings.get<std::string>("workbench.colorTheme")) {
            if (!is_blank(*theme)) {
                result.color_theme = *theme;
            }
        } else {
            problems.emplace_back("workbench.colorTheme must be a string");
        }
    }
    if (settings.contains("window.commandCenter")) {
        if (const auto shown = settings.get<bool>("window.commandCenter")) {
            result.command_center = *shown;
        } else {
            problems.emplace_back("window.commandCenter must be true or false");
        }
    }
    if (settings.contains("workbench.layoutControl.enabled")) {
        if (const auto shown = settings.get<bool>("workbench.layoutControl.enabled")) {
            result.layout_controls = *shown;
        } else {
            problems.emplace_back("workbench.layoutControl.enabled must be true or false");
        }
    }
    if (settings.contains("workbench.statusBar.visible")) {
        if (const auto shown = settings.get<bool>("workbench.statusBar.visible")) {
            result.status_bar_visible = *shown;
        } else {
            problems.emplace_back("workbench.statusBar.visible must be true or false");
        }
    }
    for (const auto& [key, field] :
         {std::pair{"editor.comments.insertSpace", &EditorSettings::comments_insert_space},
          std::pair{"editor.scrollBeyondLastLine", &EditorSettings::scroll_beyond_last_line},
          std::pair{"editor.smoothScrolling", &EditorSettings::smooth_scrolling},
          std::pair{"editor.comments.ignoreEmptyLines",
                    &EditorSettings::comments_ignore_empty_lines},
          std::pair{"zenMode.fullScreen", &EditorSettings::zen_full_screen},
          std::pair{"zenMode.centerLayout", &EditorSettings::zen_center_layout},
          std::pair{"zenMode.hideStatusBar", &EditorSettings::zen_hide_status_bar},
          std::pair{"zenMode.hideActivityBar", &EditorSettings::zen_hide_activity_bar},
          std::pair{"explorer.compactFolders", &EditorSettings::explorer_compact_folders},
          std::pair{"workbench.tips.enabled", &EditorSettings::tips_enabled},
          std::pair{"explorer.confirmDelete", &EditorSettings::explorer_confirm_delete},
          std::pair{"explorer.confirmDragAndDrop", &EditorSettings::explorer_confirm_drag_and_drop},
          std::pair{"files.enableTrash", &EditorSettings::enable_trash},
          std::pair{"workbench.editor.restoreEditors", &EditorSettings::restore_editors}}) {
        if (settings.contains(key)) {
            if (const auto value = settings.get<bool>(key)) {
                result.*field = *value;
            } else {
                problems.emplace_back(std::string(key) + " must be true or false");
            }
        }
    }
    for (const auto& [key, field] :
         {std::pair{"workbench.editor.showTabs", &EditorSettings::show_tabs},
          std::pair{"zenMode.showTabs", &EditorSettings::zen_show_tabs}}) {
        if (settings.contains(key)) {
            const auto mode = settings.get<std::string>(key);
            if (mode == "multiple") {
                result.*field = TabsMode::multiple;
            } else if (mode == "single") {
                result.*field = TabsMode::single;
            } else if (mode == "none") {
                result.*field = TabsMode::none;
            } else {
                problems.emplace_back(std::string(key) +
                                      " must be \"multiple\", \"single\" or \"none\"");
            }
        }
    }
    if (settings.contains("workbench.editor.untitled.labelFormat")) {
        const auto format = settings.get<std::string>("workbench.editor.untitled.labelFormat");
        if (format == "content") {
            result.untitled_label = UntitledLabel::content;
        } else if (format == "name") {
            result.untitled_label = UntitledLabel::name;
        } else {
            problems.emplace_back(
                R"(workbench.editor.untitled.labelFormat must be "content" or "name")");
        }
    }
    if (settings.contains("window.restoreWindows")) {
        const auto restore = settings.get<std::string>("window.restoreWindows");
        if (restore == "preserve") {
            result.restore_windows = RestoreWindows::preserve;
        } else if (restore == "all") {
            result.restore_windows = RestoreWindows::all;
        } else if (restore == "folders") {
            result.restore_windows = RestoreWindows::folders;
        } else if (restore == "one") {
            result.restore_windows = RestoreWindows::one;
        } else if (restore == "none") {
            result.restore_windows = RestoreWindows::none;
        } else {
            problems.emplace_back("window.restoreWindows must be \"preserve\", \"all\", "
                                  "\"folders\", \"one\" or \"none\"");
        }
    }
    if (settings.contains("workbench.tree.expandMode")) {
        const auto mode = settings.get<std::string>("workbench.tree.expandMode");
        if (mode == "singleClick") {
            result.tree_expand_mode = TreeExpandMode::single_click;
        } else if (mode == "doubleClick") {
            result.tree_expand_mode = TreeExpandMode::double_click;
        } else {
            problems.emplace_back(
                "workbench.tree.expandMode must be \"singleClick\" or \"doubleClick\"");
        }
    }
    if (const nlohmann::json* reveal = settings.find("explorer.autoReveal")) {
        if (reveal->is_boolean()) {
            result.explorer_auto_reveal = reveal->get<bool>() ? AutoReveal::on : AutoReveal::off;
        } else if (reveal->is_string() && reveal->get<std::string>() == "focusNoScroll") {
            result.explorer_auto_reveal = AutoReveal::focus_no_scroll;
        } else {
            problems.emplace_back(R"(explorer.autoReveal must be true, false or "focusNoScroll")");
        }
    }
    if (settings.contains("files.saveConflictResolution")) {
        const auto resolution = settings.get<std::string>("files.saveConflictResolution");
        if (resolution == "askUser") {
            result.save_conflict_resolution = SaveConflictResolution::ask_user;
        } else if (resolution == "overwriteFileOnDisk") {
            result.save_conflict_resolution = SaveConflictResolution::overwrite_file_on_disk;
        } else {
            problems.emplace_back(
                "files.saveConflictResolution must be \"askUser\" or \"overwriteFileOnDisk\"");
        }
    }
    if (settings.contains("workbench.sideBar.location")) {
        const auto location = settings.get<std::string>("workbench.sideBar.location");
        if (location == "left") {
            result.side_bar_location = SideBarLocation::left;
        } else if (location == "right") {
            result.side_bar_location = SideBarLocation::right;
        } else {
            problems.emplace_back(R"(workbench.sideBar.location must be "left" or "right")");
        }
    }
    if (settings.contains("workbench.activityBar.location")) {
        const auto location = settings.get<std::string>("workbench.activityBar.location");
        if (location == "default") {
            result.activity_bar_location = ActivityBarLocation::standard;
        } else if (location == "top") {
            result.activity_bar_location = ActivityBarLocation::top;
        } else if (location == "bottom") {
            result.activity_bar_location = ActivityBarLocation::bottom;
        } else if (location == "hidden") {
            result.activity_bar_location = ActivityBarLocation::hidden;
        } else {
            problems.emplace_back(
                R"(workbench.activityBar.location must be "default", "top", "bottom" or "hidden")");
        }
    }
    if (settings.contains("window.titleBarStyle")) {
        const auto style = settings.get<std::string>("window.titleBarStyle");
        if (style && *style == "custom") {
            result.title_bar_style = TitleBarStyle::custom;
        } else if (style && *style == "native") {
            result.title_bar_style = TitleBarStyle::native;
        } else {
            problems.emplace_back("window.titleBarStyle must be \"custom\" or \"native\"");
        }
    }
    if (settings.contains("workbench.editor.focusRecentEditorAfterClose")) {
        if (const auto recent =
                settings.get<bool>("workbench.editor.focusRecentEditorAfterClose")) {
            result.focus_recent_editor_after_close = *recent;
        } else {
            problems.emplace_back(
                "workbench.editor.focusRecentEditorAfterClose must be true or false");
        }
    }
    for (const auto& [key, field] :
         {std::pair{"workbench.editor.enablePreview", &EditorSettings::enable_preview},
          std::pair{"workbench.editor.enablePreviewFromQuickOpen",
                    &EditorSettings::enable_preview_from_quick_open}}) {
        if (!settings.contains(key)) {
            continue;
        }
        if (const auto value = settings.get<bool>(key)) {
            result.*field = *value;
        } else {
            problems.emplace_back(std::string(key) + " must be true or false");
        }
    }
    if (settings.contains("workbench.editor.preventPinnedEditorClose")) {
        const auto mode = settings.get<std::string>("workbench.editor.preventPinnedEditorClose");
        if (mode == "keyboardAndMouse") {
            result.prevent_pinned_close = PreventPinnedClose::keyboard_and_mouse;
        } else if (mode == "keyboard") {
            result.prevent_pinned_close = PreventPinnedClose::keyboard;
        } else if (mode == "mouse") {
            result.prevent_pinned_close = PreventPinnedClose::mouse;
        } else if (mode == "never") {
            result.prevent_pinned_close = PreventPinnedClose::never;
        } else {
            problems.emplace_back(
                R"(workbench.editor.preventPinnedEditorClose must be "keyboardAndMouse", )"
                R"("keyboard", "mouse" or "never")");
        }
    }
    if (settings.contains("editor.multiCursorPaste")) {
        const auto paste = settings.get<std::string>("editor.multiCursorPaste");
        if (paste == "spread" || paste == "full") {
            result.spread_multi_cursor_paste = paste == "spread";
        } else {
            problems.emplace_back(R"(editor.multiCursorPaste must be "spread" or "full")");
        }
    }
    if (settings.contains("editor.multiCursorModifier")) {
        const auto modifier = settings.get<std::string>("editor.multiCursorModifier");
        if (modifier == "alt") {
            result.multi_cursor_modifier = MultiCursorModifier::alt;
        } else if (modifier == "ctrlCmd") {
            result.multi_cursor_modifier = MultiCursorModifier::ctrl_cmd;
        } else {
            problems.emplace_back(R"(editor.multiCursorModifier must be "alt" or "ctrlCmd")");
        }
    }
    if (settings.contains("editor.columnSelection")) {
        if (const auto enabled = settings.get<bool>("editor.columnSelection")) {
            result.column_selection = *enabled;
        } else {
            problems.emplace_back("editor.columnSelection must be true or false");
        }
    }
    if (settings.contains("editor.doubleClickSelectsBlock")) {
        if (const auto enabled = settings.get<bool>("editor.doubleClickSelectsBlock")) {
            result.double_click_selects_block = *enabled;
        } else {
            problems.emplace_back("editor.doubleClickSelectsBlock must be true or false");
        }
    }
    if (settings.contains("editor.links")) {
        if (const auto enabled = settings.get<bool>("editor.links")) {
            result.links = *enabled;
        } else {
            problems.emplace_back("editor.links must be true or false");
        }
    }
    const std::pair<const char*, AutoClosing*> auto_closing[] = {
        {"editor.autoClosingBrackets", &result.auto_closing_brackets},
        {"editor.autoClosingQuotes", &result.auto_closing_quotes},
        {"editor.autoClosingComments", &result.auto_closing_comments}};
    for (const auto& [key, strategy] : auto_closing) {
        if (!settings.contains(key)) {
            continue;
        }
        const auto value = settings.get<std::string>(key);
        if (value == "always") {
            *strategy = AutoClosing::always;
        } else if (value == "languageDefined") {
            *strategy = AutoClosing::language_defined;
        } else if (value == "beforeWhitespace") {
            *strategy = AutoClosing::before_whitespace;
        } else if (value == "never") {
            *strategy = AutoClosing::never;
        } else {
            problems.push_back(std::string(key) + R"( must be "always", "languageDefined", )"
                                                  R"("beforeWhitespace" or "never")");
        }
    }
    const std::pair<const char*, AutoClosingEdit*> auto_closing_edit[] = {
        {"editor.autoClosingDelete", &result.auto_closing_delete},
        {"editor.autoClosingOvertype", &result.auto_closing_overtype}};
    for (const auto& [key, strategy] : auto_closing_edit) {
        if (!settings.contains(key)) {
            continue;
        }
        const auto value = settings.get<std::string>(key);
        if (value == "always") {
            *strategy = AutoClosingEdit::always;
        } else if (value == "auto") {
            *strategy = AutoClosingEdit::inserted;
        } else if (value == "never") {
            *strategy = AutoClosingEdit::never;
        } else {
            problems.push_back(std::string(key) + R"( must be "always", "auto" or "never")");
        }
    }
    if (settings.contains("editor.autoSurround")) {
        const auto value = settings.get<std::string>("editor.autoSurround");
        if (value == "languageDefined") {
            result.auto_surround = AutoSurround::language_defined;
        } else if (value == "quotes") {
            result.auto_surround = AutoSurround::quotes;
        } else if (value == "brackets") {
            result.auto_surround = AutoSurround::brackets;
        } else if (value == "never") {
            result.auto_surround = AutoSurround::never;
        } else {
            problems.emplace_back(R"(editor.autoSurround must be "languageDefined", "quotes", )"
                                  R"("brackets" or "never")");
        }
    }
    if (settings.contains("editor.autoIndent")) {
        const auto value = settings.get<std::string>("editor.autoIndent");
        if (value == "none") {
            result.auto_indent = AutoIndent::none;
        } else if (value == "keep") {
            result.auto_indent = AutoIndent::keep;
        } else if (value == "brackets") {
            result.auto_indent = AutoIndent::brackets;
        } else if (value == "advanced") {
            result.auto_indent = AutoIndent::advanced;
        } else if (value == "full") {
            result.auto_indent = AutoIndent::full;
        } else {
            problems.emplace_back(R"(editor.autoIndent must be "none", "keep", "brackets", )"
                                  R"("advanced" or "full")");
        }
    }
    if (settings.contains("editor.useTabStops")) {
        if (const auto stops = settings.get<bool>("editor.useTabStops")) {
            result.use_tab_stops = *stops;
        } else {
            problems.emplace_back("editor.useTabStops must be true or false");
        }
    }
    if (settings.contains("editor.trimAutoWhitespace")) {
        if (const auto trim = settings.get<bool>("editor.trimAutoWhitespace")) {
            result.trim_auto_whitespace = *trim;
        } else {
            problems.emplace_back("editor.trimAutoWhitespace must be true or false");
        }
    }
    if (settings.contains("editor.wordWrap")) {
        const auto mode = settings.get<std::string>("editor.wordWrap");
        if (mode == "off") {
            result.word_wrap = WordWrap::off;
        } else if (mode == "on") {
            result.word_wrap = WordWrap::on;
        } else if (mode == "wordWrapColumn") {
            result.word_wrap = WordWrap::word_wrap_column;
        } else if (mode == "bounded") {
            result.word_wrap = WordWrap::bounded;
        } else {
            problems.emplace_back(
                R"(editor.wordWrap must be "off", "on", "wordWrapColumn" or "bounded")");
        }
    }
    if (settings.contains("editor.wordWrapColumn")) {
        if (const auto column = settings.get<double>("editor.wordWrapColumn")) {
            result.word_wrap_column = clamped(*column, 1, max_word_wrap_column);
        } else {
            problems.emplace_back("editor.wordWrapColumn must be a number");
        }
    }
    if (settings.contains("editor.mouseWheelScrollSensitivity")) {
        if (const auto value = settings.get<double>("editor.mouseWheelScrollSensitivity")) {
            result.wheel.sensitivity = *value == 0 ? 1 : *value;
        } else {
            problems.emplace_back("editor.mouseWheelScrollSensitivity must be a number");
        }
    }
    if (settings.contains("editor.fastScrollSensitivity")) {
        if (const auto value = settings.get<double>("editor.fastScrollSensitivity")) {
            result.wheel.fast_sensitivity = *value <= 0 ? 5 : *value;
        } else {
            problems.emplace_back("editor.fastScrollSensitivity must be a number");
        }
    }
    if (settings.contains("editor.scrollPredominantAxis")) {
        if (const auto value = settings.get<bool>("editor.scrollPredominantAxis")) {
            result.wheel.predominant_axis = *value;
        } else {
            problems.emplace_back("editor.scrollPredominantAxis must be true or false");
        }
    }
    if (settings.contains("editor.scrollBeyondLastColumn")) {
        if (const auto columns = settings.get<double>("editor.scrollBeyondLastColumn")) {
            result.scroll_beyond_last_column =
                clamped(std::trunc(*columns), 0, max_scroll_beyond_last_column);
        } else {
            problems.emplace_back("editor.scrollBeyondLastColumn must be a number");
        }
    }
    if (settings.contains("editor.renderWhitespace")) {
        const auto mode = settings.get<std::string>("editor.renderWhitespace");
        if (mode == "none") {
            result.render_whitespace = RenderWhitespace::none;
        } else if (mode == "boundary") {
            result.render_whitespace = RenderWhitespace::boundary;
        } else if (mode == "selection") {
            result.render_whitespace = RenderWhitespace::selection;
        } else if (mode == "trailing") {
            result.render_whitespace = RenderWhitespace::trailing;
        } else if (mode == "all") {
            result.render_whitespace = RenderWhitespace::all;
        } else {
            problems.emplace_back(
                R"(editor.renderWhitespace must be "none", "boundary", "selection", "trailing" or "all")");
        }
    }
    if (settings.contains("editor.matchBrackets")) {
        const auto mode = settings.get<std::string>("editor.matchBrackets");
        if (mode == "never") {
            result.match_brackets = MatchBrackets::never;
        } else if (mode == "near") {
            result.match_brackets = MatchBrackets::near;
        } else if (mode == "always") {
            result.match_brackets = MatchBrackets::always;
        } else {
            problems.emplace_back(R"(editor.matchBrackets must be "never", "near" or "always")");
        }
    }
    if (settings.contains("editor.selectionHighlight")) {
        if (const auto marked = settings.get<bool>("editor.selectionHighlight")) {
            result.selection_highlight = *marked;
        } else {
            problems.emplace_back("editor.selectionHighlight must be true or false");
        }
    }
    if (settings.contains("editor.occurrencesHighlight")) {
        const auto mode = settings.get<std::string>("editor.occurrencesHighlight");
        if (mode == "off") {
            result.occurrences_highlight = false;
        } else if (mode == "singleFile" || mode == "multiFile") {
            result.occurrences_highlight = true;
        } else {
            problems.emplace_back(
                R"(editor.occurrencesHighlight must be "off", "singleFile" or "multiFile")");
        }
    }
    if (const nlohmann::json* quick = settings.find("editor.quickSuggestions")) {
        // A boolean is the answer for all three, and an object gives each its own, with the default
        // for one it leaves out.
        const auto read = [&](const nlohmann::json& value, bool& answer, const char* what) {
            if (value.is_boolean()) {
                answer = value.get<bool>();
            } else if (value.is_string() && (value == "on" || value == "inline")) {
                answer = true;
            } else if (value.is_string() && value == "off") {
                answer = false;
            } else {
                problems.push_back(std::string("editor.quickSuggestions") + what +
                                   R"( must be "on", "inline" or "off")");
            }
        };
        if (quick->is_boolean()) {
            result.quick_suggestions = {quick->get<bool>(), quick->get<bool>(), quick->get<bool>()};
        } else if (quick->is_object()) {
            for (const auto& [name, answer] :
                 {std::pair{"other", &result.quick_suggestions.other},
                  std::pair{"comments", &result.quick_suggestions.comments},
                  std::pair{"strings", &result.quick_suggestions.strings}}) {
                if (quick->contains(name)) {
                    read((*quick)[name], *answer, (std::string(".") + name).c_str());
                }
            }
        } else {
            problems.emplace_back("editor.quickSuggestions must be true, false or an object");
        }
    }
    if (settings.contains("editor.suggestOnTriggerCharacters")) {
        if (const auto enabled = settings.get<bool>("editor.suggestOnTriggerCharacters")) {
            result.suggest_on_trigger_characters = *enabled;
        } else {
            problems.emplace_back("editor.suggestOnTriggerCharacters must be true or false");
        }
    }
    if (settings.contains("editor.wordBasedSuggestions")) {
        const auto mode = settings.get<std::string>("editor.wordBasedSuggestions");
        const auto flag = settings.get<bool>("editor.wordBasedSuggestions");
        if (mode == "off" || flag == false) {
            result.word_based_suggestions = WordBasedSuggestions::off;
        } else if (mode == "currentDocument") {
            result.word_based_suggestions = WordBasedSuggestions::current_document;
        } else if (mode == "matchingDocuments" || mode == "offWithInlineSuggestions" ||
                   flag == true) {
            result.word_based_suggestions = WordBasedSuggestions::matching_documents;
        } else if (mode == "allDocuments") {
            result.word_based_suggestions = WordBasedSuggestions::all_documents;
        } else {
            problems.emplace_back(
                R"(editor.wordBasedSuggestions must be "off", "offWithInlineSuggestions", )"
                R"("currentDocument", "matchingDocuments" or "allDocuments")");
        }
    }
    if (settings.contains("editor.hover.enabled")) {
        const auto mode = settings.get<std::string>("editor.hover.enabled");
        const auto flag = settings.get<bool>("editor.hover.enabled");
        if (mode == "on" || flag == true) {
            result.hover_enabled = HoverEnabled::on;
        } else if (mode == "off" || flag == false) {
            result.hover_enabled = HoverEnabled::off;
        } else if (mode == "onKeyboardModifier") {
            result.hover_enabled = HoverEnabled::on_keyboard_modifier;
        } else {
            problems.emplace_back(
                R"(editor.hover.enabled must be "on", "off" or "onKeyboardModifier")");
        }
    }
    if (settings.contains("editor.hover.delay")) {
        if (const auto delay = settings.get<double>("editor.hover.delay")) {
            result.hover_delay_ms = clamped(*delay, 0, max_hover_delay_ms);
        } else {
            problems.emplace_back("editor.hover.delay must be a number");
        }
    }
    if (settings.contains("editor.guides.indentation")) {
        if (const auto shown = settings.get<bool>("editor.guides.indentation")) {
            result.indent_guides = *shown;
        } else {
            problems.emplace_back("editor.guides.indentation must be true or false");
        }
    }
    if (settings.contains("editor.guides.highlightActiveIndentation")) {
        if (const auto shown = settings.get<bool>("editor.guides.highlightActiveIndentation")) {
            result.highlight_active_indent_guide = *shown;
        } else if (settings.get<std::string>("editor.guides.highlightActiveIndentation") ==
                   "always") {
            result.highlight_active_indent_guide = true;
        } else {
            problems.emplace_back(
                R"(editor.guides.highlightActiveIndentation must be true, false or "always")");
        }
    }
    if (settings.contains("editor.renderControlCharacters")) {
        if (const auto shown = settings.get<bool>("editor.renderControlCharacters")) {
            result.render_control_characters = *shown;
        } else {
            problems.emplace_back("editor.renderControlCharacters must be true or false");
        }
    }
    const auto read_participant = [&](const char* key, bool& enabled) {
        if (!settings.contains(key)) {
            return;
        }
        if (const auto value = settings.get<bool>(key)) {
            enabled = *value;
        } else {
            problems.push_back(std::string(key) + " must be true or false");
        }
    };
    read_participant("files.trimTrailingWhitespace",
                     result.save_participants.trim_trailing_whitespace);
    read_participant("files.insertFinalNewline", result.save_participants.insert_final_newline);
    read_participant("files.trimFinalNewlines", result.save_participants.trim_final_newlines);
    if (settings.contains("files.autoSave")) {
        const auto mode = settings.get<std::string>("files.autoSave");
        if (mode == "off") {
            result.auto_save = AutoSave::off;
        } else if (mode == "afterDelay") {
            result.auto_save = AutoSave::after_delay;
        } else if (mode == "onFocusChange") {
            result.auto_save = AutoSave::on_focus_change;
        } else if (mode == "onWindowChange") {
            result.auto_save = AutoSave::on_window_change;
        } else {
            problems.emplace_back(
                R"(files.autoSave must be "off", "afterDelay", "onFocusChange" or "onWindowChange")");
        }
    }
    if (settings.contains("files.autoSaveDelay")) {
        if (const auto delay = settings.get<double>("files.autoSaveDelay")) {
            result.auto_save_delay = clamped(*delay, 0, max_auto_save_delay);
        } else {
            problems.emplace_back("files.autoSaveDelay must be a number");
        }
    }
    if (settings.contains("files.eol")) {
        const auto eol = settings.get<std::string>("files.eol");
        if (eol == "\n") {
            result.line_ending = LineEnding::lf;
        } else if (eol == "\r\n") {
            result.line_ending = LineEnding::crlf;
        } else if (eol == "auto") {
            result.line_ending = defaults.auto_line_ending;
        } else {
            problems.emplace_back(R"(files.eol must be "\n", "\r\n" or "auto")");
        }
    }

    if (problems.empty()) {
        return result;
    }
    std::string message;
    for (const std::string& problem : problems) {
        message += message.empty() ? problem : "; " + problem;
    }
    return std::unexpected(Error{ErrorCode::invalid_argument, std::move(message)});
}

Settings default_settings(const EditorDefaults& defaults) {
    nlohmann::json values = {
        {"editor.autoClosingBrackets", "languageDefined"},
        {"editor.autoClosingComments", "languageDefined"},
        {"editor.autoClosingDelete", "auto"},
        {"editor.autoClosingOvertype", "auto"},
        {"editor.autoClosingQuotes", "languageDefined"},
        {"editor.autoIndent", "full"},
        {"editor.autoSurround", "languageDefined"},
        {"editor.columnSelection", false},
        {"editor.comments.ignoreEmptyLines", true},
        {"editor.comments.insertSpace", true},
        {"editor.detectIndentation", true},
        {"editor.doubleClickSelectsBlock", true},
        {"editor.fastScrollSensitivity", 5},
        {"editor.find.history", "workspace"},
        {"editor.find.replaceHistory", "workspace"},
        {"editor.fontFamily", defaults.font_family},
        {"editor.fontSize", defaults.font_size},
        {"editor.guides.highlightActiveIndentation", true},
        {"editor.guides.indentation", true},
        {"editor.insertSpaces", true},
        {"editor.links", true},
        {"editor.hover.delay", 300},
        {"editor.hover.enabled", "on"},
        {"editor.matchBrackets", "always"},
        {"editor.mouseWheelScrollSensitivity", 1},
        {"editor.multiCursorModifier", "alt"},
        {"editor.multiCursorPaste", "spread"},
        {"editor.occurrencesHighlight", "singleFile"},
        {"editor.quickSuggestions", {{"other", "on"}, {"comments", "off"}, {"strings", "off"}}},
        {"editor.renderControlCharacters", true},
        {"editor.renderWhitespace", "selection"},
        {"editor.suggestOnTriggerCharacters", true},
        {"editor.wordBasedSuggestions", "offWithInlineSuggestions"},
        {"editor.scrollBeyondLastColumn", 4},
        {"editor.scrollBeyondLastLine", true},
        {"editor.scrollPredominantAxis", true},
        {"editor.selectionHighlight", true},
        {"editor.smoothScrolling", false},
        {"editor.tabSize", 4},
        {"editor.trimAutoWhitespace", true},
        {"editor.useTabStops", true},
        {"editor.wordWrap", "off"},
        {"editor.wordWrapColumn", 80},
        {"explorer.autoReveal", true},
        {"explorer.compactFolders", true},
        {"explorer.confirmDelete", true},
        {"explorer.confirmDragAndDrop", true},
        {"files.autoSave", "off"},
        {"files.autoSaveDelay", 1000},
        {"files.enableTrash", true},
        {"files.eol", "auto"},
        {"files.insertFinalNewline", false},
        {"files.saveConflictResolution", "askUser"},
        {"files.trimFinalNewlines", false},
        {"files.trimTrailingWhitespace", false},
        {"window.commandCenter", true},
        {"window.restoreWindows", "all"},
        {"window.titleBarStyle", "custom"},
        {"window.zoomLevel", 0},
        {"workbench.activityBar.location", "default"},
        {"workbench.colorTheme", defaults.color_theme},
        {"workbench.editor.enablePreview", true},
        {"workbench.editor.enablePreviewFromQuickOpen", false},
        {"workbench.editor.focusRecentEditorAfterClose", true},
        {"workbench.editor.preventPinnedEditorClose", "keyboardAndMouse"},
        {"workbench.editor.restoreEditors", true},
        {"workbench.editor.showTabs", "multiple"},
        {"workbench.editor.untitled.labelFormat", "content"},
        {"workbench.layoutControl.enabled", true},
        {"workbench.sideBar.location", "left"},
        {"workbench.statusBar.visible", true},
        {"workbench.tips.enabled", true},
        {"workbench.tree.expandMode", "singleClick"},
        {"zenMode.centerLayout", true},
        {"zenMode.fullScreen", true},
        {"zenMode.hideActivityBar", true},
        {"zenMode.hideStatusBar", true},
        {"zenMode.showTabs", "multiple"},
    };
    return *Settings::from_json(std::move(values));
}

FileAssociations read_file_associations(const Settings& settings) {
    FileAssociations result;
    const nlohmann::json* found = settings.find("files.associations");
    if (found == nullptr || found->is_null()) {
        return result;
    }
    if (!found->is_object()) {
        result.problems.emplace_back("files.associations must be an object");
        return result;
    }
    for (const auto& [pattern, value] : found->items()) {
        if (pattern.empty() || !value.is_string() || value.get<std::string>().empty()) {
            result.problems.push_back("files.associations[\"" + pattern +
                                      "\"] must be a language id");
            continue;
        }
        result.associations.push_back({pattern, value.get<std::string>()});
    }
    return result;
}

} // namespace anvil::core
