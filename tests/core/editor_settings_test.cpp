#include "anvil/core/editor_settings.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <regex>

using anvil::ErrorCode;
using anvil::core::AutoClosing;
using anvil::core::AutoClosingEdit;
using anvil::core::AutoSurround;
using anvil::core::EditorDefaults;
using anvil::core::EditorSettings;
using anvil::core::LineEnding;
using anvil::core::Settings;

namespace {

std::expected<EditorSettings, anvil::Error> read(std::string_view text,
                                                 const EditorDefaults& defaults = {}) {
    const auto settings = Settings::parse(text);
    EXPECT_TRUE(settings.has_value());
    return EditorSettings::from_settings(settings ? *settings : Settings(), defaults);
}

TEST(EditorSettings, AbsentKeysTakeTheDefaults) {
    const EditorDefaults defaults{"Mono", 12, LineEnding::crlf};
    const auto result = read("{}", defaults);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->font_family, "Mono");
    EXPECT_EQ(result->font_size, 12);
    EXPECT_EQ(result->tab_size, 4);
    EXPECT_TRUE(result->insert_spaces);
    EXPECT_EQ(result->line_ending, LineEnding::crlf);
}

TEST(EditorSettings, ReadsEveryKey) {
    const auto result = read(R"j({
        "editor.fontFamily": "Fira Code, monospace",
        "editor.fontSize": 18,
        "editor.tabSize": 2,
        "editor.insertSpaces": false,
        "files.eol": "\r\n"
    })j");
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(result->font_family, "Fira Code, monospace");
    EXPECT_EQ(result->font_size, 18);
    EXPECT_EQ(result->tab_size, 2);
    EXPECT_FALSE(result->insert_spaces);
    EXPECT_EQ(result->line_ending, LineEnding::crlf);
}

TEST(EditorSettings, ReadsNestedSpellings) {
    const auto result =
        read(R"j({"editor": {"tabSize": 8, "fontSize": 20}, "files": {"eol": "\n"}})j",
             {"Mono", 14, LineEnding::crlf});
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->tab_size, 8);
    EXPECT_EQ(result->font_size, 20);
    EXPECT_EQ(result->line_ending, LineEnding::lf);
}

TEST(EditorSettings, FontSizeIsClampedAndRounded) {
    EXPECT_EQ(read(R"j({"editor.fontSize": 1})j")->font_size, 6);
    EXPECT_EQ(read(R"j({"editor.fontSize": 6})j")->font_size, 6);
    EXPECT_EQ(read(R"j({"editor.fontSize": 100})j")->font_size, 100);
    EXPECT_EQ(read(R"j({"editor.fontSize": 5000})j")->font_size, 100);
    EXPECT_EQ(read(R"j({"editor.fontSize": -3})j")->font_size, 6);
    EXPECT_EQ(read(R"j({"editor.fontSize": 13.6})j")->font_size, 14);
    EXPECT_EQ(read(R"j({"editor.fontSize": 13.4})j")->font_size, 13);
}

TEST(EditorSettings, TheZoomLevelDefaultsToZeroAndIsClampedToEightEitherWay) {
    EXPECT_EQ(read("{}")->zoom_level, 0);
    EXPECT_EQ(read(R"j({"window.zoomLevel": 3})j")->zoom_level, 3);
    EXPECT_EQ(read(R"j({"window.zoomLevel": -8})j")->zoom_level, -8);
    EXPECT_EQ(read(R"j({"window.zoomLevel": 9})j")->zoom_level, 8);
    EXPECT_EQ(read(R"j({"window.zoomLevel": -100})j")->zoom_level, -8);
    EXPECT_EQ(read(R"j({"window": {"zoomLevel": 2}})j")->zoom_level, 2);
}

TEST(EditorSettings, TheZoomLevelMayHaveDecimals) {
    EXPECT_DOUBLE_EQ(read(R"j({"window.zoomLevel": 1.5})j")->zoom_level, 1.5);
    EXPECT_DOUBLE_EQ(read(R"j({"window.zoomLevel": -0.25})j")->zoom_level, -0.25);
}

TEST(EditorSettings, AZoomLevelThatIsNotANumberIsReportedByKey) {
    for (const char* text : {R"j({"window.zoomLevel": "2"})j", R"j({"window.zoomLevel": true})j",
                             R"j({"window.zoomLevel": null})j"}) {
        const auto result = read(text);
        ASSERT_FALSE(result.has_value()) << text;
        EXPECT_NE(result.error().message.find("window.zoomLevel must be a number"),
                  std::string::npos)
            << result.error().message;
    }
}

TEST(EditorSettings, TabSizeIsClamped) {
    EXPECT_EQ(read(R"j({"editor.tabSize": 0})j")->tab_size, 1);
    EXPECT_EQ(read(R"j({"editor.tabSize": -4})j")->tab_size, 1);
    EXPECT_EQ(read(R"j({"editor.tabSize": 1})j")->tab_size, 1);
    EXPECT_EQ(read(R"j({"editor.tabSize": 1024})j")->tab_size, 1024);
    EXPECT_EQ(read(R"j({"editor.tabSize": 1000000000000})j")->tab_size, 1024);
}

TEST(EditorSettings, AutoLineEndingFollowsThePlatformDefault) {
    EXPECT_EQ(read(R"j({"files.eol": "auto"})j", {"f", 14, LineEnding::lf})->line_ending,
              LineEnding::lf);
    EXPECT_EQ(read(R"j({"files.eol": "auto"})j", {"f", 14, LineEnding::crlf})->line_ending,
              LineEnding::crlf);
}

TEST(EditorSettings, ABlankFontFamilyKeepsTheDefault) {
    EXPECT_EQ(read(R"j({"editor.fontFamily": "  "})j", {"Mono", 14, LineEnding::lf})->font_family,
              "Mono");
}

TEST(EditorSettings, TheColorThemeDefaultsToVsCodesDefaultAndIsReadFromTheSettings) {
    EXPECT_EQ(read("{}")->color_theme, "Dark 2026");
    EXPECT_EQ(read("{}", {"f", 14, LineEnding::lf, "Light 2026"})->color_theme, "Light 2026");
    EXPECT_EQ(read(R"j({"workbench.colorTheme": "Dark Modern"})j")->color_theme, "Dark Modern");
    EXPECT_EQ(read(R"j({"workbench": {"colorTheme": "Light+"}})j")->color_theme, "Light+");
    EXPECT_EQ(read(R"j({"workbench.colorTheme": " "})j", {"f", 14, LineEnding::lf, "Light 2026"})
                  ->color_theme,
              "Light 2026");
}

TEST(EditorSettings, FocusingTheRecentEditorAfterClosingDefaultsToOnAndIsReadFromTheSettings) {
    EXPECT_TRUE(read("{}")->focus_recent_editor_after_close);
    EXPECT_FALSE(read(R"j({"workbench.editor.focusRecentEditorAfterClose": false})j")
                     ->focus_recent_editor_after_close);
    EXPECT_FALSE(read(R"j({"workbench": {"editor": {"focusRecentEditorAfterClose": false}}})j")
                     ->focus_recent_editor_after_close);
    EXPECT_TRUE(read(R"j({"workbench.editor.focusRecentEditorAfterClose": true})j")
                    ->focus_recent_editor_after_close);
}

TEST(EditorSettings, PreviewTabsAreOnForSingleClicksAndOffForQuickOpenAndAreReadFromTheSettings) {
    EXPECT_TRUE(read("{}")->enable_preview);
    EXPECT_FALSE(read("{}")->enable_preview_from_quick_open);
    EXPECT_FALSE(read(R"j({"workbench.editor.enablePreview": false})j")->enable_preview);
    EXPECT_FALSE(read(R"j({"workbench": {"editor": {"enablePreview": false}}})j")->enable_preview);
    const auto from_quick_open = read(R"j({"workbench.editor.enablePreviewFromQuickOpen": true})j");
    EXPECT_TRUE(from_quick_open->enable_preview_from_quick_open);
    EXPECT_TRUE(from_quick_open->enable_preview);
}

TEST(EditorSettings, APreviewSettingThatIsNotABooleanIsReported) {
    const auto settings = read(R"j({"workbench.editor.enablePreview": "no",
                                    "workbench.editor.enablePreviewFromQuickOpen": 1})j");
    ASSERT_FALSE(settings.has_value());
    EXPECT_EQ(settings.error().message,
              "workbench.editor.enablePreview must be true or false; "
              "workbench.editor.enablePreviewFromQuickOpen must be true or false");
}

TEST(EditorSettings, ClosingAPinnedTabIsPreventedByKeyboardAndMouseUnlessTheSettingsSayOtherwise) {
    using anvil::core::PreventPinnedClose;
    EXPECT_EQ(read("{}")->prevent_pinned_close, PreventPinnedClose::keyboard_and_mouse);
    EXPECT_EQ(read(R"j({"workbench.editor.preventPinnedEditorClose": "keyboard"})j")
                  ->prevent_pinned_close,
              PreventPinnedClose::keyboard);
    EXPECT_EQ(read(R"j({"workbench": {"editor": {"preventPinnedEditorClose": "mouse"}}})j")
                  ->prevent_pinned_close,
              PreventPinnedClose::mouse);
    EXPECT_EQ(
        read(R"j({"workbench.editor.preventPinnedEditorClose": "never"})j")->prevent_pinned_close,
        PreventPinnedClose::never);
    EXPECT_EQ(read(R"j({"workbench.editor.preventPinnedEditorClose": "keyboardAndMouse"})j")
                  ->prevent_pinned_close,
              PreventPinnedClose::keyboard_and_mouse);
}

TEST(EditorSettings, EachWayOfClosingAPinnedTabIsPreventedByTheModesThatNameIt) {
    using anvil::core::PreventPinnedClose;
    using anvil::core::prevents_keyboard_close;
    using anvil::core::prevents_mouse_close;
    EXPECT_TRUE(prevents_keyboard_close(PreventPinnedClose::keyboard_and_mouse));
    EXPECT_TRUE(prevents_mouse_close(PreventPinnedClose::keyboard_and_mouse));
    EXPECT_TRUE(prevents_keyboard_close(PreventPinnedClose::keyboard));
    EXPECT_FALSE(prevents_mouse_close(PreventPinnedClose::keyboard));
    EXPECT_FALSE(prevents_keyboard_close(PreventPinnedClose::mouse));
    EXPECT_TRUE(prevents_mouse_close(PreventPinnedClose::mouse));
    EXPECT_FALSE(prevents_keyboard_close(PreventPinnedClose::never));
    EXPECT_FALSE(prevents_mouse_close(PreventPinnedClose::never));
}

TEST(EditorSettings, APreventPinnedEditorCloseThatIsNotOneOfTheModesIsReported) {
    for (const char* bad : {R"j({"workbench.editor.preventPinnedEditorClose": "always"})j",
                            R"j({"workbench.editor.preventPinnedEditorClose": true})j"}) {
        const auto settings = read(bad);
        ASSERT_FALSE(settings.has_value()) << bad;
        EXPECT_EQ(settings.error().message,
                  R"(workbench.editor.preventPinnedEditorClose must be "keyboardAndMouse", )"
                  R"("keyboard", "mouse" or "never")");
    }
}

TEST(EditorSettings, TheTitleBarStyleDefaultsToCustomAndIsReadFromTheSettings) {
    using anvil::core::TitleBarStyle;
    EXPECT_EQ(read("{}")->title_bar_style, TitleBarStyle::custom);
    EXPECT_EQ(read(R"j({"window.titleBarStyle": "custom"})j")->title_bar_style,
              TitleBarStyle::custom);
    EXPECT_EQ(read(R"j({"window.titleBarStyle": "native"})j")->title_bar_style,
              TitleBarStyle::native);
    EXPECT_EQ(read(R"j({"window": {"titleBarStyle": "native"}})j")->title_bar_style,
              TitleBarStyle::native);
}

TEST(EditorSettings, TheCommandCenterAndTheLayoutControlsAreOnUnlessTheSettingsTurnThemOff) {
    EXPECT_TRUE(read("{}")->command_center);
    EXPECT_TRUE(read("{}")->layout_controls);
    EXPECT_FALSE(read(R"j({"window.commandCenter": false})j")->command_center);
    EXPECT_TRUE(read(R"j({"window.commandCenter": false})j")->layout_controls);
    EXPECT_FALSE(read(R"j({"workbench.layoutControl.enabled": false})j")->layout_controls);
    EXPECT_FALSE(
        read(R"j({"workbench": {"layoutControl": {"enabled": false}}})j")->layout_controls);
    EXPECT_TRUE(read(R"j({"window.commandCenter": true})j")->command_center);
}

TEST(EditorSettings, EditorsAreRestoredUnlessTheSettingTurnsItOff) {
    EXPECT_TRUE(read("{}")->restore_editors);
    EXPECT_FALSE(read(R"j({"workbench.editor.restoreEditors": false})j")->restore_editors);
    EXPECT_FALSE(read(R"j({"workbench.editor.restoreEditors": "no"})j").has_value());
}

TEST(EditorSettings, UntitledDocumentsAreNamedAfterTheirContentUnlessTheSettingSaysName) {
    using anvil::core::UntitledLabel;
    EXPECT_EQ(read("{}")->untitled_label, UntitledLabel::content);
    EXPECT_EQ(read(R"j({"workbench.editor.untitled.labelFormat": "name"})j")->untitled_label,
              UntitledLabel::name);
    EXPECT_EQ(read(R"j({"workbench.editor.untitled.labelFormat": "content"})j")->untitled_label,
              UntitledLabel::content);
    EXPECT_FALSE(read(R"j({"workbench.editor.untitled.labelFormat": "line"})j").has_value());
}

TEST(EditorSettings, SaveConflictResolutionHasTheValuesOfVsCode) {
    using anvil::core::SaveConflictResolution;
    EXPECT_EQ(read("{}")->save_conflict_resolution, SaveConflictResolution::ask_user);
    EXPECT_EQ(read(R"j({"files.saveConflictResolution": "overwriteFileOnDisk"})j")
                  ->save_conflict_resolution,
              SaveConflictResolution::overwrite_file_on_disk);
    EXPECT_EQ(read(R"j({"files.saveConflictResolution": "askUser"})j")->save_conflict_resolution,
              SaveConflictResolution::ask_user);
    const auto result = read(R"j({"files.saveConflictResolution": "never"})j");
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().message.find("files.saveConflictResolution"), std::string::npos);
}

TEST(EditorSettings, DetectIndentationIsOnUnlessItIsTurnedOff) {
    EXPECT_TRUE(read("{}")->detect_indentation);
    EXPECT_FALSE(read(R"j({"editor.detectIndentation": false})j")->detect_indentation);
    const auto result = read(R"j({"editor.detectIndentation": "no"})j");
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().message.find("editor.detectIndentation"), std::string::npos);
}

TEST(EditorSettings, CompactFoldersIsOnUnlessItIsTurnedOff) {
    EXPECT_TRUE(read("{}")->explorer_compact_folders);
    EXPECT_FALSE(read(R"j({"explorer.compactFolders": false})j")->explorer_compact_folders);
}

TEST(EditorSettings, TreeExpandModeHasTheValuesOfVsCode) {
    using anvil::core::TreeExpandMode;
    EXPECT_EQ(read("{}")->tree_expand_mode, TreeExpandMode::single_click);
    EXPECT_EQ(read(R"j({"workbench.tree.expandMode": "doubleClick"})j")->tree_expand_mode,
              TreeExpandMode::double_click);
    EXPECT_EQ(read(R"j({"workbench.tree.expandMode": "singleClick"})j")->tree_expand_mode,
              TreeExpandMode::single_click);
    const auto result = read(R"j({"workbench.tree.expandMode": "never"})j");
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().message.find("workbench.tree.expandMode"), std::string::npos);
}

TEST(EditorSettings, AutoRevealHasTheValuesOfVsCode) {
    using anvil::core::AutoReveal;
    EXPECT_EQ(read("{}")->explorer_auto_reveal, AutoReveal::on);
    EXPECT_EQ(read(R"j({"explorer.autoReveal": true})j")->explorer_auto_reveal, AutoReveal::on);
    EXPECT_EQ(read(R"j({"explorer.autoReveal": false})j")->explorer_auto_reveal, AutoReveal::off);
    EXPECT_EQ(read(R"j({"explorer.autoReveal": "focusNoScroll"})j")->explorer_auto_reveal,
              AutoReveal::focus_no_scroll);
    for (const char* wrong :
         {R"j({"explorer.autoReveal": "force"})j", R"j({"explorer.autoReveal": "true"})j",
          R"j({"explorer.autoReveal": 1})j"}) {
        SCOPED_TRACE(wrong);
        const auto result = read(wrong);
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().message.find("explorer.autoReveal"), std::string::npos);
    }
}

TEST(EditorSettings, RestoreWindowsHasTheValuesOfVsCode) {
    using anvil::core::RestoreWindows;
    EXPECT_EQ(read("{}")->restore_windows, RestoreWindows::all);
    const std::pair<const char*, RestoreWindows> values[] = {{"preserve", RestoreWindows::preserve},
                                                             {"all", RestoreWindows::all},
                                                             {"folders", RestoreWindows::folders},
                                                             {"one", RestoreWindows::one},
                                                             {"none", RestoreWindows::none}};
    for (const auto& [name, value] : values) {
        SCOPED_TRACE(name);
        const std::string text = std::string(R"j({"window.restoreWindows": ")j") + name + "\"}";
        EXPECT_EQ(read(text)->restore_windows, value);
    }
    const auto result = read(R"j({"window.restoreWindows": "sometimes"})j");
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().message.find("window.restoreWindows"), std::string::npos);
}

TEST(EditorSettings, ThePartsOfTheWindowAreShownAtTheirDefaultPlacesUnlessTheSettingsSayOtherwise) {
    using anvil::core::ActivityBarLocation;
    using anvil::core::SideBarLocation;
    EXPECT_TRUE(read("{}")->status_bar_visible);
    EXPECT_EQ(read("{}")->side_bar_location, SideBarLocation::left);
    EXPECT_EQ(read("{}")->activity_bar_location, ActivityBarLocation::standard);

    EXPECT_FALSE(read(R"j({"workbench.statusBar.visible": false})j")->status_bar_visible);
    EXPECT_FALSE(read(R"j({"workbench": {"statusBar": {"visible": false}}})j")->status_bar_visible);
    EXPECT_EQ(read(R"j({"workbench.sideBar.location": "right"})j")->side_bar_location,
              SideBarLocation::right);
    EXPECT_EQ(read(R"j({"workbench.sideBar.location": "left"})j")->side_bar_location,
              SideBarLocation::left);
    EXPECT_EQ(read(R"j({"workbench.activityBar.location": "hidden"})j")->activity_bar_location,
              ActivityBarLocation::hidden);
    EXPECT_EQ(read(R"j({"workbench.activityBar.location": "top"})j")->activity_bar_location,
              ActivityBarLocation::top);
    EXPECT_EQ(read(R"j({"workbench.activityBar.location": "bottom"})j")->activity_bar_location,
              ActivityBarLocation::bottom);
    EXPECT_EQ(read(R"j({"workbench.activityBar.location": "default"})j")->activity_bar_location,
              ActivityBarLocation::standard);
}

TEST(EditorSettings, ZenModeHidesAndEntersFullScreenAndCentersUnlessToldNotTo) {
    const auto defaults = read("{}");
    EXPECT_TRUE(defaults->zen_full_screen);
    EXPECT_TRUE(defaults->zen_center_layout);
    EXPECT_TRUE(defaults->zen_hide_status_bar);
    EXPECT_TRUE(defaults->zen_hide_activity_bar);

    EXPECT_FALSE(read(R"j({"zenMode.fullScreen": false})j")->zen_full_screen);
    EXPECT_FALSE(read(R"j({"zenMode": {"centerLayout": false}})j")->zen_center_layout);
    EXPECT_FALSE(read(R"j({"zenMode.hideStatusBar": false})j")->zen_hide_status_bar);
    EXPECT_FALSE(read(R"j({"zenMode.hideActivityBar": false})j")->zen_hide_activity_bar);

    const auto only_one = read(R"j({"zenMode.hideStatusBar": false})j");
    EXPECT_TRUE(only_one->zen_full_screen);
    EXPECT_TRUE(only_one->zen_center_layout);
    EXPECT_TRUE(only_one->zen_hide_activity_bar);
}

TEST(EditorSettings, TabsAreMultipleUnlessTheSettingsSayOtherwise) {
    const auto defaults = read("{}");
    EXPECT_EQ(defaults->show_tabs, anvil::core::TabsMode::multiple);
    EXPECT_EQ(defaults->zen_show_tabs, anvil::core::TabsMode::multiple);

    EXPECT_EQ(read(R"j({"workbench.editor.showTabs": "single"})j")->show_tabs,
              anvil::core::TabsMode::single);
    EXPECT_EQ(read(R"j({"workbench.editor.showTabs": "none"})j")->show_tabs,
              anvil::core::TabsMode::none);
    EXPECT_EQ(read(R"j({"workbench": {"editor": {"showTabs": "multiple"}}})j")->show_tabs,
              anvil::core::TabsMode::multiple);
    EXPECT_EQ(read(R"j({"zenMode.showTabs": "none"})j")->zen_show_tabs,
              anvil::core::TabsMode::none);
    EXPECT_EQ(read(R"j({"zenMode.showTabs": "single"})j")->zen_show_tabs,
              anvil::core::TabsMode::single);

    const auto one = read(R"j({"zenMode.showTabs": "none"})j");
    EXPECT_EQ(one->show_tabs, anvil::core::TabsMode::multiple);
    const auto other = read(R"j({"workbench.editor.showTabs": "none"})j");
    EXPECT_EQ(other->zen_show_tabs, anvil::core::TabsMode::multiple);
}

TEST(EditorSettings, ATabsSettingThatIsNotAModeIsReportedByName) {
    for (const char* key : {"workbench.editor.showTabs", "zenMode.showTabs"}) {
        for (const char* value : {R"j("many")j", "true", "1"}) {
            const auto result = read(std::string("{\"") + key + "\": " + value + "}");
            ASSERT_FALSE(result.has_value()) << key << " " << value;
            EXPECT_NE(result.error().message.find(key), std::string::npos) << key;
        }
    }
}

TEST(EditorSettings, CommentsInsertASpaceAndIgnoreEmptyLinesUnlessTheSettingsSayOtherwise) {
    EXPECT_TRUE(read("{}")->comments_insert_space);
    EXPECT_TRUE(read("{}")->comments_ignore_empty_lines);
    EXPECT_FALSE(read(R"j({"editor.comments.insertSpace": false})j")->comments_insert_space);
    EXPECT_TRUE(read(R"j({"editor.comments.insertSpace": false})j")->comments_ignore_empty_lines);
    EXPECT_FALSE(read(R"j({"editor": {"comments": {"ignoreEmptyLines": false}}})j")
                     ->comments_ignore_empty_lines);
    EXPECT_TRUE(
        read(R"j({"editor": {"comments": {"ignoreEmptyLines": false}}})j")->comments_insert_space);
    for (const char* key : {"editor.comments.insertSpace", "editor.comments.ignoreEmptyLines"}) {
        const auto result = read(std::string(R"j({")j") + key + R"j(": "no"})j");
        ASSERT_FALSE(result.has_value()) << key;
        EXPECT_NE(result.error().message.find(key), std::string::npos) << key;
    }
}

TEST(EditorSettings, AZenModeSettingOfTheWrongKindIsReportedByName) {
    for (const char* key : {"zenMode.fullScreen", "zenMode.centerLayout", "zenMode.hideStatusBar",
                            "zenMode.hideActivityBar"}) {
        const auto result = read(std::string(R"j({")j") + key + R"j(": "no"})j");
        ASSERT_FALSE(result.has_value()) << key;
        EXPECT_NE(result.error().message.find(key), std::string::npos) << key;
    }
}

TEST(EditorSettings, APartSettingOfTheWrongKindIsReportedByName) {
    for (const char* json : {R"j({"workbench.statusBar.visible": "no"})j",
                             R"j({"workbench.sideBar.location": "top"})j",
                             R"j({"workbench.activityBar.location": "side"})j"}) {
        const auto result = read(json);
        ASSERT_FALSE(result.has_value()) << json;
        EXPECT_NE(result.error().message.find("workbench."), std::string::npos) << json;
    }
}

TEST(EditorSettings, AutoSaveIsOffWithADelayOfASecondUnlessTheSettingsSayOtherwise) {
    using anvil::core::AutoSave;
    EXPECT_EQ(read("{}")->auto_save, AutoSave::off);
    EXPECT_EQ(read("{}")->auto_save_delay, 1000);
    EXPECT_EQ(read(R"j({"files.autoSave": "off"})j")->auto_save, AutoSave::off);
    EXPECT_EQ(read(R"j({"files.autoSave": "afterDelay"})j")->auto_save, AutoSave::after_delay);
    EXPECT_EQ(read(R"j({"files.autoSave": "onFocusChange"})j")->auto_save,
              AutoSave::on_focus_change);
    EXPECT_EQ(read(R"j({"files": {"autoSave": "onWindowChange"}})j")->auto_save,
              AutoSave::on_window_change);
    EXPECT_EQ(read(R"j({"files.autoSaveDelay": 250})j")->auto_save_delay, 250);
    EXPECT_EQ(read(R"j({"files.autoSaveDelay": 0})j")->auto_save_delay, 0);
}

TEST(EditorSettings, WhitespaceIsRenderedInSelectionsAndControlCharactersAreShownByDefault) {
    using anvil::core::RenderWhitespace;
    EXPECT_EQ(read("{}")->render_whitespace, RenderWhitespace::selection);
    EXPECT_TRUE(read("{}")->render_control_characters);
    EXPECT_EQ(read(R"j({"editor.renderWhitespace": "none"})j")->render_whitespace,
              RenderWhitespace::none);
    EXPECT_EQ(read(R"j({"editor.renderWhitespace": "boundary"})j")->render_whitespace,
              RenderWhitespace::boundary);
    EXPECT_EQ(read(R"j({"editor": {"renderWhitespace": "trailing"}})j")->render_whitespace,
              RenderWhitespace::trailing);
    EXPECT_EQ(read(R"j({"editor.renderWhitespace": "all"})j")->render_whitespace,
              RenderWhitespace::all);
    EXPECT_FALSE(read(R"j({"editor.renderControlCharacters": false})j")->render_control_characters);
}

TEST(EditorSettings, LinesDoNotWrapUnlessTheSettingsSayWhere) {
    using anvil::core::WordWrap;
    EXPECT_EQ(read("{}")->word_wrap, WordWrap::off);
    EXPECT_EQ(read("{}")->word_wrap_column, 80);
    EXPECT_EQ(read(R"j({"editor.wordWrap": "on"})j")->word_wrap, WordWrap::on);
    EXPECT_EQ(read(R"j({"editor.wordWrap": "off"})j")->word_wrap, WordWrap::off);
    EXPECT_EQ(read(R"j({"editor": {"wordWrap": "wordWrapColumn"}})j")->word_wrap,
              WordWrap::word_wrap_column);
    EXPECT_EQ(read(R"j({"editor.wordWrap": "bounded"})j")->word_wrap, WordWrap::bounded);
    EXPECT_EQ(read(R"j({"editor.wordWrapColumn": 120})j")->word_wrap_column, 120);
    EXPECT_EQ(read(R"j({"editor.wordWrapColumn": 0})j")->word_wrap_column, 1);
    EXPECT_EQ(read(R"j({"editor.wordWrapColumn": 1e12})j")->word_wrap_column,
              anvil::core::EditorSettings::max_word_wrap_column);
}

TEST(EditorSettings,
     TheMultiCursorModifierIsAltAndColumnSelectionIsOffUnlessTheSettingsSayOtherwise) {
    using anvil::core::MultiCursorModifier;
    EXPECT_EQ(read("{}")->multi_cursor_modifier, MultiCursorModifier::alt);
    EXPECT_FALSE(read("{}")->column_selection);
    EXPECT_EQ(read(R"j({"editor.multiCursorModifier": "ctrlCmd"})j")->multi_cursor_modifier,
              MultiCursorModifier::ctrl_cmd);
    EXPECT_EQ(read(R"j({"editor": {"multiCursorModifier": "alt"}})j")->multi_cursor_modifier,
              MultiCursorModifier::alt);
    EXPECT_TRUE(read(R"j({"editor.columnSelection": true})j")->column_selection);
}

TEST(EditorSettings, LinksAreFollowedUnlessTurnedOff) {
    EXPECT_TRUE(read("{}")->links);
    EXPECT_FALSE(read(R"j({"editor.links": false})j")->links);
}

TEST(EditorSettings, ADoubleClickSelectsBlocksUnlessTurnedOff) {
    EXPECT_TRUE(read("{}")->double_click_selects_block);
    EXPECT_FALSE(
        read(R"j({"editor.doubleClickSelectsBlock": false})j")->double_click_selects_block);
}

TEST(EditorSettings, TheAutoSaveDelayIsClamped) {
    EXPECT_EQ(read(R"j({"files.autoSaveDelay": -5})j")->auto_save_delay, 0);
    EXPECT_EQ(read(R"j({"files.autoSaveDelay": 1e12})j")->auto_save_delay,
              anvil::core::EditorSettings::max_auto_save_delay);
}

TEST(EditorSettings, ValuesOfTheWrongTypeFail) {
    for (const auto& [text, key] : std::vector<std::pair<std::string, std::string>>{
             {R"j({"editor.fontFamily": 3})j", "editor.fontFamily"},
             {R"j({"editor.fontSize": "big"})j", "editor.fontSize"},
             {R"j({"editor.tabSize": "4"})j", "editor.tabSize"},
             {R"j({"editor.tabSize": 2.5})j", "editor.tabSize"},
             {R"j({"editor.insertSpaces": "yes"})j", "editor.insertSpaces"},
             {R"j({"workbench.colorTheme": 5})j", "workbench.colorTheme"},
             {R"j({"workbench.editor.focusRecentEditorAfterClose": "no"})j",
              "workbench.editor.focusRecentEditorAfterClose"},
             {R"j({"files.eol": 1})j", "files.eol"},
             {R"j({"editor.renderWhitespace": true})j", "editor.renderWhitespace"},
             {R"j({"editor.renderWhitespace": "All"})j", "editor.renderWhitespace"},
             {R"j({"editor.renderControlCharacters": "yes"})j", "editor.renderControlCharacters"},
             {R"j({"editor.wordWrap": true})j", "editor.wordWrap"},
             {R"j({"editor.wordWrap": "On"})j", "editor.wordWrap"},
             {R"j({"editor.wordWrapColumn": "80"})j", "editor.wordWrapColumn"},
             {R"j({"editor.multiCursorModifier": "ctrl"})j", "editor.multiCursorModifier"},
             {R"j({"editor.multiCursorModifier": 1})j", "editor.multiCursorModifier"},
             {R"j({"editor.columnSelection": "yes"})j", "editor.columnSelection"},
             {R"j({"editor.doubleClickSelectsBlock": 1})j", "editor.doubleClickSelectsBlock"},
             {R"j({"editor.links": "yes"})j", "editor.links"},
             {R"j({"editor.autoClosingBrackets": true})j", "editor.autoClosingBrackets"},
             {R"j({"editor.autoClosingQuotes": "Always"})j", "editor.autoClosingQuotes"},
             {R"j({"editor.autoClosingComments": "auto"})j", "editor.autoClosingComments"},
             {R"j({"editor.autoClosingDelete": "languageDefined"})j", "editor.autoClosingDelete"},
             {R"j({"editor.autoClosingOvertype": true})j", "editor.autoClosingOvertype"},
             {R"j({"editor.autoSurround": "always"})j", "editor.autoSurround"},
             {R"j({"editor.autoIndent": true})j", "editor.autoIndent"},
             {R"j({"editor.autoIndent": "Full"})j", "editor.autoIndent"},
             {R"j({"editor.trimAutoWhitespace": 1})j", "editor.trimAutoWhitespace"},
             {R"j({"editor.useTabStops": "no"})j", "editor.useTabStops"},
             {R"j({"editor.matchBrackets": true})j", "editor.matchBrackets"},
             {R"j({"files.trimTrailingWhitespace": "yes"})j", "files.trimTrailingWhitespace"},
             {R"j({"files.insertFinalNewline": 1})j", "files.insertFinalNewline"},
             {R"j({"files.trimFinalNewlines": null})j", "files.trimFinalNewlines"},
             {R"j({"editor.guides.indentation": "off"})j", "editor.guides.indentation"},
             {R"j({"editor.guides.highlightActiveIndentation": "never"})j",
              "editor.guides.highlightActiveIndentation"},
             {R"j({"editor.matchBrackets": "Always"})j", "editor.matchBrackets"},
             {R"j({"editor.selectionHighlight": "off"})j", "editor.selectionHighlight"},
             {R"j({"editor.quickSuggestions": "on"})j", "editor.quickSuggestions"},
             {R"j({"editor.quickSuggestions": {"other": "sometimes"}})j",
              "editor.quickSuggestions"},
             {R"j({"editor.suggestOnTriggerCharacters": "yes"})j",
              "editor.suggestOnTriggerCharacters"},
             {R"j({"editor.occurrencesHighlight": false})j", "editor.occurrencesHighlight"},
             {R"j({"editor.occurrencesHighlight": "on"})j", "editor.occurrencesHighlight"},
             {R"j({"files.autoSave": true})j", "files.autoSave"},
             {R"j({"files.autoSave": "afterdelay"})j", "files.autoSave"},
             {R"j({"files.autoSaveDelay": "1s"})j", "files.autoSaveDelay"},
             {R"j({"window.titleBarStyle": 1})j", "window.titleBarStyle"},
             {R"j({"window.commandCenter": "no"})j", "window.commandCenter"},
             {R"j({"workbench.layoutControl.enabled": 0})j", "workbench.layoutControl.enabled"},
             {R"j({"window.titleBarStyle": "inherit"})j", "window.titleBarStyle"},
             {R"j({"window.titleBarStyle": "Native"})j", "window.titleBarStyle"},
             {R"j({"files.eol": "\r"})j", "files.eol"},
         }) {
        const auto result = read(text);
        ASSERT_FALSE(result.has_value()) << text;
        EXPECT_EQ(result.error().code, ErrorCode::invalid_argument);
        EXPECT_NE(result.error().message.find(key), std::string::npos) << result.error().message;
    }
}

TEST(EditorSettings, TheErrorNamesEveryOffendingKey) {
    const auto result =
        read(R"j({"editor.fontSize": "x", "editor.insertSpaces": 1, "editor.tabSize": 2})j");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message,
              "editor.fontSize must be a number; editor.insertSpaces must be true or false");
}

TEST(EditorSettings, UnrelatedKeysDoNotMatter) {
    const auto result = read(R"j({"workbench.iconTheme": 5, "editor.rulers": "no"})j");
    EXPECT_TRUE(result.has_value());
}

TEST(EditorSettings, ScrollingDefaultsToVsCodes) {
    const auto result = read("{}");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->wheel.sensitivity, 1);
    EXPECT_EQ(result->wheel.fast_sensitivity, 5);
    EXPECT_TRUE(result->wheel.predominant_axis);
    EXPECT_TRUE(result->scroll_beyond_last_line);
    EXPECT_EQ(result->scroll_beyond_last_column, 4);
    EXPECT_FALSE(result->smooth_scrolling);
}

TEST(EditorSettings, ReadsTheScrollingSettings) {
    const auto result = read(R"j({
        "editor.mouseWheelScrollSensitivity": 2.5,
        "editor.fastScrollSensitivity": 8,
        "editor.scrollPredominantAxis": false,
        "editor.scrollBeyondLastLine": false,
        "editor.scrollBeyondLastColumn": 12,
        "editor.smoothScrolling": true
    })j");
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(result->wheel.sensitivity, 2.5);
    EXPECT_EQ(result->wheel.fast_sensitivity, 8);
    EXPECT_FALSE(result->wheel.predominant_axis);
    EXPECT_FALSE(result->scroll_beyond_last_line);
    EXPECT_EQ(result->scroll_beyond_last_column, 12);
    EXPECT_TRUE(result->smooth_scrolling);
}

TEST(EditorSettings, ScrollingNumbersAreCoercedAsVsCodeDoes) {
    EXPECT_EQ(read(R"j({"editor.mouseWheelScrollSensitivity": 0})j")->wheel.sensitivity, 1);
    EXPECT_EQ(read(R"j({"editor.mouseWheelScrollSensitivity": -2})j")->wheel.sensitivity, -2);
    EXPECT_EQ(read(R"j({"editor.fastScrollSensitivity": 0})j")->wheel.fast_sensitivity, 5);
    EXPECT_EQ(read(R"j({"editor.fastScrollSensitivity": -1})j")->wheel.fast_sensitivity, 5);
    EXPECT_EQ(read(R"j({"editor.fastScrollSensitivity": 0.5})j")->wheel.fast_sensitivity, 0.5);
    EXPECT_EQ(read(R"j({"editor.scrollBeyondLastColumn": -3})j")->scroll_beyond_last_column, 0);
    EXPECT_EQ(read(R"j({"editor.scrollBeyondLastColumn": 6.9})j")->scroll_beyond_last_column, 6);
    EXPECT_EQ(read(R"j({"editor.scrollBeyondLastColumn": 1e12})j")->scroll_beyond_last_column,
              EditorSettings::max_scroll_beyond_last_column);
}

TEST(EditorSettings, AScrollingSettingOfTheWrongTypeIsReported) {
    for (const std::string key :
         {"editor.mouseWheelScrollSensitivity", "editor.fastScrollSensitivity",
          "editor.scrollPredominantAxis", "editor.scrollBeyondLastLine",
          "editor.scrollBeyondLastColumn", "editor.smoothScrolling"}) {
        const auto result = read("{\"" + key + "\": \"x\"}");
        ASSERT_FALSE(result.has_value()) << key;
        EXPECT_NE(result.error().message.find(key), std::string::npos) << result.error().message;
    }
}

TEST(DefaultSettings, ReadingThemGivesTheDefaultsOfTheEditor) {
    const EditorDefaults defaults{"Mono", 12, LineEnding::crlf, "A Theme", 1.5};
    const auto read =
        EditorSettings::from_settings(anvil::core::default_settings(defaults), defaults);
    ASSERT_TRUE(read.has_value()) << read.error().message;

    EditorSettings expected;
    expected.font_family = "Mono";
    expected.font_size = 12;
    expected.line_height_ratio = 1.5;
    expected.line_ending = LineEnding::crlf;
    expected.color_theme = "A Theme";
    EXPECT_TRUE(*read == expected);
}

// A key that is read and has no default would be unknown to extensions, which comparing the values
// above cannot notice.
TEST(DefaultSettings, EveryKeyThatIsReadHasADefault) {
    std::ifstream file(ANVIL_SOURCE_DIR "/src/core/editor_settings.cpp");
    std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto end = source.find("Settings default_settings(");
    ASSERT_NE(end, std::string::npos);
    source.resize(end);

    const std::regex key(R"re("((editor|explorer|files|window|workbench|zenMode)\.[A-Za-z.]+)")re");
    const Settings defaults = anvil::core::default_settings({});
    std::size_t found = 0;
    for (std::sregex_iterator match(source.begin(), source.end(), key), none; match != none;
         ++match) {
        ++found;
        EXPECT_TRUE(defaults.contains((*match)[1].str())) << (*match)[1].str();
    }
    EXPECT_GE(found, defaults.root().size());
}

} // namespace

TEST(FileAssociationsSetting, ReadsPatternsAndLanguageIds) {
    const auto settings =
        Settings::parse(R"j({"files.associations": {"*.cfg": "ini", "**/x/*.conf": "json"}})j");
    ASSERT_TRUE(settings.has_value());
    const auto read = anvil::core::read_file_associations(*settings);
    EXPECT_TRUE(read.problems.empty());
    EXPECT_EQ(read.associations, (std::vector<anvil::core::FileAssociation>{{"**/x/*.conf", "json"},
                                                                            {"*.cfg", "ini"}}));
}

TEST(FileAssociationsSetting, ReadsTheNestedSpelling) {
    const auto settings = Settings::parse(R"j({"files": {"associations": {"*.cfg": "ini"}}})j");
    ASSERT_TRUE(settings.has_value());
    EXPECT_EQ(anvil::core::read_file_associations(*settings).associations,
              (std::vector<anvil::core::FileAssociation>{{"*.cfg", "ini"}}));
}

TEST(FileAssociationsSetting, AbsentOrNullGivesNothingAndNoProblem) {
    for (const char* text : {"{}", R"j({"files.associations": null})j"}) {
        const auto settings = Settings::parse(text);
        ASSERT_TRUE(settings.has_value());
        const auto read = anvil::core::read_file_associations(*settings);
        EXPECT_TRUE(read.associations.empty());
        EXPECT_TRUE(read.problems.empty());
    }
}

TEST(FileAssociationsSetting, AnEntryThatIsNotALanguageIdIsSkippedWithAProblem) {
    const auto settings = Settings::parse(
        R"j({"files.associations": {"*.a": "ini", "*.b": 3, "*.c": "", "*.d": ["x"], "*.e": null}})j");
    ASSERT_TRUE(settings.has_value());
    const auto read = anvil::core::read_file_associations(*settings);
    EXPECT_EQ(read.associations, (std::vector<anvil::core::FileAssociation>{{"*.a", "ini"}}));
    ASSERT_EQ(read.problems.size(), 4U);
    EXPECT_NE(read.problems[0].find("*.b"), std::string::npos) << read.problems[0];
}

TEST(FileAssociationsSetting, ASettingThatIsNotAnObjectIsAProblem) {
    const auto settings = Settings::parse(R"j({"files.associations": ["*.a"]})j");
    ASSERT_TRUE(settings.has_value());
    const auto read = anvil::core::read_file_associations(*settings);
    EXPECT_TRUE(read.associations.empty());
    EXPECT_EQ(read.problems.size(), 1U);
}

TEST(EditorSettings, TheExplorerAsksBeforeDeletingAndUsesTheTrashUnlessTheSettingsSayOtherwise) {
    const auto defaults = read("{}");
    ASSERT_TRUE(defaults.has_value());
    EXPECT_TRUE(defaults->explorer_confirm_delete);
    EXPECT_TRUE(defaults->enable_trash);
    EXPECT_FALSE(read(R"j({"explorer.confirmDelete": false})j")->explorer_confirm_delete);
    EXPECT_FALSE(read(R"j({"explorer": {"confirmDelete": false}})j")->explorer_confirm_delete);
    EXPECT_FALSE(read(R"j({"files.enableTrash": false})j")->enable_trash);
    EXPECT_TRUE(read(R"j({"files.enableTrash": false})j")->explorer_confirm_delete);
}

TEST(EditorSettings, TheExplorerAsksBeforeADragMovesUnlessTheSettingsSayOtherwise) {
    EXPECT_TRUE(read("{}")->explorer_confirm_drag_and_drop);
    EXPECT_FALSE(
        read(R"j({"explorer.confirmDragAndDrop": false})j")->explorer_confirm_drag_and_drop);
    EXPECT_FALSE(
        read(R"j({"explorer": {"confirmDragAndDrop": false}})j")->explorer_confirm_drag_and_drop);
    EXPECT_TRUE(read(R"j({"explorer.confirmDelete": false})j")->explorer_confirm_drag_and_drop);
}

TEST(EditorSettings, AnExplorerSettingOfTheWrongKindIsReportedByName) {
    for (const char* key :
         {"explorer.confirmDelete", "explorer.confirmDragAndDrop", "files.enableTrash"}) {
        const auto result = read(std::string(R"j({")j") + key + R"j(": "no"})j");
        ASSERT_FALSE(result.has_value()) << key;
        EXPECT_NE(result.error().message.find(key), std::string::npos) << key;
    }
}

TEST(EditorSettings, TheDeleteAndOvertypeSettingsOfPairsAreReadWithVisualStudioCodesValues) {
    const auto defaults = read("{}");
    EXPECT_EQ(defaults->auto_closing_delete, AutoClosingEdit::inserted);
    EXPECT_EQ(defaults->auto_closing_overtype, AutoClosingEdit::inserted);

    const auto set = read(R"j({"editor.autoClosingDelete": "always",
        "editor.autoClosingOvertype": "never"})j");
    EXPECT_EQ(set->auto_closing_delete, AutoClosingEdit::always);
    EXPECT_EQ(set->auto_closing_overtype, AutoClosingEdit::never);
    EXPECT_EQ(read(R"j({"editor.autoClosingDelete": "never"})j")->auto_closing_delete,
              AutoClosingEdit::never);
    EXPECT_EQ(read(R"j({"editor.autoClosingOvertype": "auto"})j")->auto_closing_overtype,
              AutoClosingEdit::inserted);
}

TEST(EditorSettings, ThePairSettingsAreReadWithVisualStudioCodesValues) {
    const auto defaults = read("{}");
    EXPECT_EQ(defaults->auto_closing_brackets, AutoClosing::language_defined);
    EXPECT_EQ(defaults->auto_closing_quotes, AutoClosing::language_defined);
    EXPECT_EQ(defaults->auto_closing_comments, AutoClosing::language_defined);
    EXPECT_EQ(defaults->auto_surround, AutoSurround::language_defined);

    const auto set = read(R"j({"editor.autoClosingBrackets": "always",
        "editor.autoClosingQuotes": "beforeWhitespace", "editor.autoClosingComments": "never",
        "editor.autoSurround": "quotes"})j");
    EXPECT_EQ(set->auto_closing_brackets, AutoClosing::always);
    EXPECT_EQ(set->auto_closing_quotes, AutoClosing::before_whitespace);
    EXPECT_EQ(set->auto_closing_comments, AutoClosing::never);
    EXPECT_EQ(set->auto_surround, AutoSurround::quotes);
    EXPECT_EQ(read(R"j({"editor.autoClosingBrackets": "languageDefined"})j")->auto_closing_brackets,
              AutoClosing::language_defined);
    EXPECT_EQ(read(R"j({"editor.autoSurround": "brackets"})j")->auto_surround,
              AutoSurround::brackets);
    EXPECT_EQ(read(R"j({"editor.autoSurround": "never"})j")->auto_surround, AutoSurround::never);
    EXPECT_EQ(read(R"j({"editor.autoSurround": "languageDefined"})j")->auto_surround,
              AutoSurround::language_defined);
}

TEST(EditorSettings, TheIndentationSettingsAreRead) {
    EXPECT_EQ(read("{}")->auto_indent, anvil::core::AutoIndent::full);
    EXPECT_TRUE(read("{}")->trim_auto_whitespace);
    const std::pair<const char*, anvil::core::AutoIndent> levels[] = {
        {"none", anvil::core::AutoIndent::none},
        {"keep", anvil::core::AutoIndent::keep},
        {"brackets", anvil::core::AutoIndent::brackets},
        {"advanced", anvil::core::AutoIndent::advanced},
        {"full", anvil::core::AutoIndent::full}};
    for (const auto& [name, level] : levels) {
        EXPECT_EQ(read(std::string(R"j({"editor.autoIndent": ")j") + name + "\"}")->auto_indent,
                  level)
            << name;
    }
    EXPECT_FALSE(read(R"j({"editor.trimAutoWhitespace": false})j")->trim_auto_whitespace);
}

TEST(EditorSettings, TheHighlightsAreRead) {
    EXPECT_EQ(read("{}")->match_brackets, anvil::core::MatchBrackets::always);
    EXPECT_TRUE(read("{}")->selection_highlight);
    EXPECT_TRUE(read("{}")->occurrences_highlight);
    EXPECT_EQ(read(R"j({"editor.matchBrackets": "near"})j")->match_brackets,
              anvil::core::MatchBrackets::near);
    EXPECT_EQ(read(R"j({"editor.matchBrackets": "never"})j")->match_brackets,
              anvil::core::MatchBrackets::never);
    EXPECT_EQ(read(R"j({"editor": {"matchBrackets": "always"}})j")->match_brackets,
              anvil::core::MatchBrackets::always);
    EXPECT_FALSE(read(R"j({"editor.selectionHighlight": false})j")->selection_highlight);
    EXPECT_EQ(read("{}")->quick_suggestions, (anvil::core::QuickSuggestions{true, false, false}));
    EXPECT_EQ(read(R"j({"editor.quickSuggestions": false})j")->quick_suggestions,
              (anvil::core::QuickSuggestions{false, false, false}));
    EXPECT_EQ(read(R"j({"editor.quickSuggestions": true})j")->quick_suggestions,
              (anvil::core::QuickSuggestions{true, true, true}));
    EXPECT_EQ(read(R"j({"editor.quickSuggestions": {"other": "off", "strings": "inline"}})j")
                  ->quick_suggestions,
              (anvil::core::QuickSuggestions{false, false, true}));
    EXPECT_EQ(read(R"j({"editor": {"quickSuggestions": {"comments": "on"}}})j")->quick_suggestions,
              (anvil::core::QuickSuggestions{true, true, false}));
    EXPECT_TRUE(read("{}")->suggest_on_trigger_characters);
    EXPECT_FALSE(
        read(R"j({"editor.suggestOnTriggerCharacters": false})j")->suggest_on_trigger_characters);
    EXPECT_FALSE(read(R"j({"editor.occurrencesHighlight": "off"})j")->occurrences_highlight);
    for (const char* on : {R"j({"editor.occurrencesHighlight": "singleFile"})j",
                           R"j({"editor.occurrencesHighlight": "multiFile"})j"}) {
        // A value that is refused is a failure, not the default.
        const auto result = read(on);
        ASSERT_TRUE(result.has_value()) << on;
        EXPECT_TRUE(result->occurrences_highlight) << on;
    }
}

TEST(EditorSettings, TheHoverIsRead) {
    using anvil::core::HoverEnabled;
    EXPECT_EQ(read("{}")->hover_enabled, HoverEnabled::on);
    EXPECT_EQ(read("{}")->hover_delay_ms, 300);
    EXPECT_EQ(read(R"j({"editor.hover.enabled": "off"})j")->hover_enabled, HoverEnabled::off);
    EXPECT_EQ(read(R"j({"editor.hover.enabled": "onKeyboardModifier"})j")->hover_enabled,
              HoverEnabled::on_keyboard_modifier);
    EXPECT_EQ(read(R"j({"editor.hover.enabled": false})j")->hover_enabled, HoverEnabled::off);
    EXPECT_EQ(read(R"j({"editor.hover.enabled": true})j")->hover_enabled, HoverEnabled::on);
    EXPECT_EQ(read(R"j({"editor": {"hover": {"delay": 50}}})j")->hover_delay_ms, 50);
    EXPECT_EQ(read(R"j({"editor.hover.delay": -5})j")->hover_delay_ms, 0);
    EXPECT_EQ(read(R"j({"editor.hover.delay": 99999})j")->hover_delay_ms, 10000);
    // A value that is refused is a failure, not the default.
    const auto sometimes =
        read(R"j({"editor.hover.enabled": "sometimes", "editor.hover.delay": "x"})j");
    ASSERT_FALSE(sometimes.has_value());
    EXPECT_NE(sometimes.error().message.find("editor.hover.enabled"), std::string::npos);
    EXPECT_NE(sometimes.error().message.find("editor.hover.delay"), std::string::npos);
}

TEST(EditorSettings, TheWordBasedSuggestionsAreRead) {
    using anvil::core::WordBasedSuggestions;
    const auto mode = [](const char* json) { return read(json)->word_based_suggestions; };
    EXPECT_EQ(mode("{}"), WordBasedSuggestions::matching_documents);
    EXPECT_EQ(mode(R"j({"editor.wordBasedSuggestions": "off"})j"), WordBasedSuggestions::off);
    EXPECT_EQ(mode(R"j({"editor.wordBasedSuggestions": "offWithInlineSuggestions"})j"),
              WordBasedSuggestions::matching_documents);
    EXPECT_EQ(mode(R"j({"editor.wordBasedSuggestions": "currentDocument"})j"),
              WordBasedSuggestions::current_document);
    EXPECT_EQ(mode(R"j({"editor.wordBasedSuggestions": "matchingDocuments"})j"),
              WordBasedSuggestions::matching_documents);
    EXPECT_EQ(mode(R"j({"editor.wordBasedSuggestions": "allDocuments"})j"),
              WordBasedSuggestions::all_documents);
    EXPECT_EQ(mode(R"j({"editor.wordBasedSuggestions": true})j"),
              WordBasedSuggestions::matching_documents);
    EXPECT_EQ(mode(R"j({"editor.wordBasedSuggestions": false})j"), WordBasedSuggestions::off);
    // A value that is refused is a failure, not the default.
    const auto refused = read(R"j({"editor.wordBasedSuggestions": "some"})j");
    ASSERT_FALSE(refused.has_value());
    EXPECT_NE(refused.error().message.find("editor.wordBasedSuggestions"), std::string::npos);
}

TEST(EditorSettings, TheIndentGuidesAreRead) {
    EXPECT_TRUE(read("{}")->indent_guides);
    EXPECT_TRUE(read("{}")->highlight_active_indent_guide);
    EXPECT_FALSE(read(R"j({"editor.guides.indentation": false})j")->indent_guides);
    EXPECT_FALSE(read(R"j({"editor.guides.highlightActiveIndentation": false})j")
                     ->highlight_active_indent_guide);
    // A value that is refused is a failure, not the default.
    const auto always = read(R"j({"editor.guides.highlightActiveIndentation": "always"})j");
    ASSERT_TRUE(always.has_value());
    EXPECT_TRUE(always->highlight_active_indent_guide);
}

TEST(EditorSettings, WhatIsDoneAsADocumentIsSavedIsRead) {
    const anvil::core::SaveParticipants none = read("{}")->save_participants;
    EXPECT_EQ(none, anvil::core::SaveParticipants{});
    EXPECT_EQ(read(R"j({"files.trimTrailingWhitespace": true})j")->save_participants,
              (anvil::core::SaveParticipants{true, false, false}));
    EXPECT_EQ(read(R"j({"files.insertFinalNewline": true})j")->save_participants,
              (anvil::core::SaveParticipants{false, true, false}));
    EXPECT_EQ(read(R"j({"files.trimFinalNewlines": true})j")->save_participants,
              (anvil::core::SaveParticipants{false, false, true}));
}

TEST(EditorSettings, TheUseOfTabStopsIsRead) {
    EXPECT_TRUE(read("{}")->use_tab_stops);
    EXPECT_FALSE(read(R"j({"editor.useTabStops": false})j")->use_tab_stops);
}

TEST(EditorSettings, FindHistoriesAcceptWorkspaceAndNeverIndependently) {
    const auto values = anvil::core::default_settings({});
    EXPECT_EQ(values.get<std::string>("editor.find.history"), "workspace");
    EXPECT_EQ(values.get<std::string>("editor.find.replaceHistory"), "workspace");
    const auto defaults = read("{}");
    ASSERT_TRUE(defaults);
    EXPECT_TRUE(defaults->find_history);
    EXPECT_TRUE(defaults->replace_history);
    for (const char* key : {"editor.find.history", "editor.find.replaceHistory"}) {
        for (const char* mode : {"workspace", "never"}) {
            const auto settings = read(nlohmann::json{{key, mode}}.dump());
            ASSERT_TRUE(settings);
            EXPECT_EQ(settings->find_history, std::string_view(key) != "editor.find.history" ||
                                                  std::string_view(mode) == "workspace");
            EXPECT_EQ(settings->replace_history,
                      std::string_view(key) != "editor.find.replaceHistory" ||
                          std::string_view(mode) == "workspace");
        }
        for (const auto& bad :
             {nlohmann::json(true), nlohmann::json(1), nlohmann::json("session")}) {
            const auto refused = read(nlohmann::json{{key, bad}}.dump());
            ASSERT_FALSE(refused);
            EXPECT_NE(refused.error().message.find(key), std::string::npos);
        }
    }
    const auto nested = read(R"({"editor":{"find":{"history":"never","replaceHistory":"never"}}})");
    ASSERT_TRUE(nested);
    EXPECT_FALSE(nested->find_history);
    EXPECT_FALSE(nested->replace_history);
}

TEST(EditorSettings, SnippetClipboardSpreadingFollowsMultiCursorPaste) {
    EXPECT_TRUE(read("{}")->spread_multi_cursor_paste);
    EXPECT_TRUE(read(R"({"editor.multiCursorPaste":"spread"})")->spread_multi_cursor_paste);
    EXPECT_FALSE(read(R"({"editor.multiCursorPaste":"full"})")->spread_multi_cursor_paste);
    EXPECT_FALSE(read(R"({"editor.multiCursorPaste":"other"})").has_value());
    EXPECT_FALSE(read(R"({"editor.multiCursorPaste":false})").has_value());
}
