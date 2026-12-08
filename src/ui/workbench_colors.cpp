#include "anvil/ui/workbench_colors.hpp"

#include <algorithm>

namespace anvil::ui {
namespace {

constexpr WorkbenchColorKey from_palette(std::string_view key, std::string_view description,
                                         QPalette::ColorRole role) {
    return {key, description, {}, role, 0};
}

constexpr WorkbenchColorKey chained(std::string_view key, std::string_view description,
                                    std::string_view fallback_key, QPalette::ColorRole role) {
    return {key, description, fallback_key, role, 0};
}

constexpr WorkbenchColorKey optional_color(std::string_view key, std::string_view description,
                                           QPalette::ColorRole role) {
    return {key, description, {}, role, 0, true};
}

constexpr WorkbenchColorKey fixed_color(std::string_view key, std::string_view description,
                                        QRgb color) {
    return {key, description, {}, QPalette::NoRole, color};
}

// A key that stays unset without a theme's value or a default of the registry. `color` is the
// answer for one that is unset, which a part that draws only what is set never asks for.
constexpr WorkbenchColorKey optional_fixed(std::string_view key, std::string_view description,
                                           QRgb color, std::string_view fallback_key = {}) {
    return {key, description, fallback_key, QPalette::NoRole, color, true};
}

// Ordered by key, so that a key is found by bisection.
constexpr WorkbenchColorKey table[] = {
    from_palette("activityBar.activeBorder",
                 "Marker on the edge of the activity bar button of the open view container.",
                 QPalette::Highlight),
    from_palette("activityBar.background", "Background of the activity bar.", QPalette::Window),
    optional_color("activityBar.border", "Line between the activity bar and the side bar.",
                   QPalette::Mid),
    from_palette("activityBar.foreground", "Icons of the active button of the activity bar.",
                 QPalette::WindowText),
    from_palette("activityBar.inactiveForeground",
                 "Icons of the inactive buttons of the activity bar.", QPalette::PlaceholderText),
    from_palette("activityBarBadge.background",
                 "Background of the count badge on an activity bar button.", QPalette::Highlight),
    from_palette("activityBarBadge.foreground",
                 "Text of the count badge on an activity bar button.", QPalette::HighlightedText),
    optional_fixed("badge.background", "Background of a count beside a label.",
                   qRgb(0x4d, 0x4d, 0x4d)),
    optional_fixed("badge.foreground", "Text of a count beside a label.", qRgb(0xff, 0xff, 0xff)),
    from_palette("button.background", "Background of a button.", QPalette::Highlight),
    from_palette("button.foreground", "Text of a button.", QPalette::HighlightedText),
    chained("button.hoverBackground", "Background of a button under the mouse.",
            "button.background", QPalette::Highlight),
    chained("commandCenter.activeBackground",
            "Background of the command center while the pointer is over it.",
            "toolbar.hoverBackground", QPalette::Midlight),
    chained("commandCenter.activeBorder",
            "Border of the command center while the pointer is over it.", "commandCenter.border",
            QPalette::Mid),
    chained("commandCenter.activeForeground",
            "Text of the command center while the pointer is over it.", "commandCenter.foreground",
            QPalette::WindowText),
    optional_color("commandCenter.background", "Background of the command center.",
                   QPalette::Window),
    from_palette("commandCenter.border", "Border of the command center.", QPalette::Mid),
    chained("commandCenter.foreground", "Text of the command center.", "titleBar.activeForeground",
            QPalette::WindowText),
    chained("commandCenter.inactiveBorder",
            "Border of the command center in a window that is not active.", "commandCenter.border",
            QPalette::Mid),
    chained("commandCenter.inactiveForeground",
            "Text of the command center in a window that is not active.",
            "titleBar.inactiveForeground", QPalette::PlaceholderText),
    optional_color("contrastBorder",
                   "Border that high contrast themes put around elements to set them apart.",
                   QPalette::WindowText),
    from_palette("descriptionForeground",
                 "Secondary text: descriptions next to a label, and hints.",
                 QPalette::PlaceholderText),
    from_palette("editor.background", "Background of the text editor.", QPalette::Base),
    fixed_color("editor.findMatchBackground", "Background of the find match that is selected.",
                qRgba(255, 190, 0, 90)),
    fixed_color("editor.findMatchHighlightBackground", "Background of the other find matches.",
                qRgba(255, 190, 0, 90)),
    optional_fixed("editor.findRangeHighlightBackground",
                   "Shade of the lines that find in selection searches.",
                   qRgba(0x3a, 0x3d, 0x41, 102)),
    optional_fixed("editor.findRangeHighlightBorder",
                   "Box around the lines that find in selection searches.", qRgba(0, 0, 0, 0)),
    from_palette("editor.foreground", "Default text color of the text editor.", QPalette::Text),
    from_palette("editor.lineHighlightBackground", "Background of the line the caret is on.",
                 QPalette::AlternateBase),
    from_palette("editor.selectionBackground", "Background of selected text in the editor.",
                 QPalette::Highlight),
    optional_color("editor.selectionForeground",
                   "Text that is selected in the editor, in place of its own colors.",
                   QPalette::HighlightedText),
    optional_fixed("editor.selectionHighlightBackground",
                   "Background of the other matches of the selected text.",
                   qRgba(0xad, 0xd6, 0xff, 38)),
    optional_fixed("editor.selectionHighlightBorder",
                   "Box around the other matches of the selected text.", qRgba(0, 0, 0, 0)),
    optional_fixed("editor.snippetFinalTabstopHighlightBackground",
                   "Background of the final tab stop of a snippet.", qRgba(0, 0, 0, 0)),
    optional_fixed("editor.snippetFinalTabstopHighlightBorder",
                   "Box around the final tab stop of a snippet.", qRgb(0x52, 0x52, 0x52)),
    optional_fixed("editor.snippetTabstopHighlightBackground",
                   "Background of the tab stops of a snippet.", qRgba(0x7c, 0x7c, 0x7c, 77)),
    optional_fixed("editor.snippetTabstopHighlightBorder", "Box around the tab stops of a snippet.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editor.wordHighlightBackground",
                   "Background of the occurrences of a symbol that are read.",
                   qRgba(0x57, 0x57, 0x57, 0xb8)),
    optional_fixed("editor.wordHighlightBorder", "Box around the occurrences of a symbol.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editor.wordHighlightTextBackground",
                   "Background of the occurrences of the word at the caret.",
                   qRgba(0x57, 0x57, 0x57, 0xb8), "editor.wordHighlightBackground"),
    optional_fixed("editor.wordHighlightTextBorder",
                   "Box around the occurrences of the word at the caret.", qRgba(0, 0, 0, 0),
                   "editor.wordHighlightBorder"),
    optional_fixed("editorBracketMatch.background", "Background behind matched brackets.",
                   qRgba(0, 100, 0, 26)),
    optional_fixed("editorBracketMatch.border", "Box around matched brackets.",
                   qRgb(0x88, 0x88, 0x88)),
    from_palette("editorCursor.foreground", "The caret of the editor.", QPalette::Text),
    optional_fixed("editorError.foreground", "Underline of an error.", qRgb(0xf1, 0x4c, 0x4c)),
    optional_color("editorGroup.border", "Border between the groups of the editor area.",
                   QPalette::Mid),
    optional_color("editorGroup.dropBackground",
                   "Shade over the part of a group where a dragged tab would go.",
                   QPalette::Highlight),
    from_palette("editorGroupHeader.tabsBackground",
                 "Background of the strip of tabs above an editor.", QPalette::Window),
    optional_color("editorGroupHeader.tabsBorder", "Border below the strip of tabs.",
                   QPalette::Mid),
    chained("editorGutter.background", "Background of the gutter with the line numbers.",
            "editor.background", QPalette::Window),
    optional_fixed("editorHint.foreground", "Dots below a hint.", qRgba(0xee, 0xee, 0xee, 0xb3)),
    chained("editorHoverWidget.background", "Background of the hover.", "editorWidget.background",
            QPalette::Window),
    chained("editorHoverWidget.border", "Border of the hover.", "widget.border",
            QPalette::WindowText),
    chained("editorHoverWidget.foreground", "Text of the hover.", "editorWidget.foreground",
            QPalette::Text),
    optional_fixed("editorIndentGuide.activeBackground",
                   "The older name of editorIndentGuide.activeBackground1.",
                   qRgba(0xe3, 0xe4, 0xe2, 0x29), "editorWhitespace.foreground"),
    optional_fixed("editorIndentGuide.activeBackground1",
                   "Indent guide of the block around the caret.", qRgba(0xe3, 0xe4, 0xe2, 0x29),
                   "editorIndentGuide.activeBackground"),
    optional_fixed("editorIndentGuide.activeBackground2",
                   "Indent guide of the block around the caret at every sixth level from 2.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.activeBackground3",
                   "Indent guide of the block around the caret at every sixth level from 3.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.activeBackground4",
                   "Indent guide of the block around the caret at every sixth level from 4.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.activeBackground5",
                   "Indent guide of the block around the caret at every sixth level from 5.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.activeBackground6",
                   "Indent guide of the block around the caret at every sixth level from 6.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.background",
                   "The older name of "
                   "editorIndentGuide.background1.",
                   qRgba(0xe3, 0xe4, 0xe2, 0x29), "editorWhitespace.foreground"),
    optional_fixed("editorIndentGuide.background1", "Indent guides.", qRgba(0xe3, 0xe4, 0xe2, 0x29),
                   "editorIndentGuide.background"),
    optional_fixed("editorIndentGuide.background2", "Indent guides at every sixth level from 2.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.background3", "Indent guides at every sixth level from 3.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.background4", "Indent guides at every sixth level from 4.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.background5", "Indent guides at every sixth level from 5.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorIndentGuide.background6", "Indent guides at every sixth level from 6.",
                   qRgba(0, 0, 0, 0)),
    optional_fixed("editorInfo.foreground", "Underline of an information.", qRgb(0x59, 0xa4, 0xf9)),
    from_palette("editorLineNumber.activeForeground", "Line number of the line the caret is on.",
                 QPalette::Text),
    from_palette("editorLineNumber.foreground", "Line numbers in the gutter.",
                 QPalette::PlaceholderText),
    optional_fixed("editorLink.activeForeground", "Color of a link under the pointer.",
                   qRgb(0x4e, 0x94, 0xce)),
    chained("editorSuggestWidget.background", "Background of the suggestion list.",
            "editorWidget.background", QPalette::Window),
    chained("editorSuggestWidget.border", "Border of the suggestion list.", "widget.border",
            QPalette::WindowText),
    chained("editorSuggestWidget.focusHighlightForeground",
            "Matched characters of the chosen suggestion.", "list.highlightForeground",
            QPalette::Highlight),
    chained("editorSuggestWidget.foreground", "Text of the suggestion list.", "editor.foreground",
            QPalette::Text),
    chained("editorSuggestWidget.highlightForeground", "Matched characters of a suggestion.",
            "list.highlightForeground", QPalette::Highlight),
    chained("editorSuggestWidget.selectedBackground", "Background of the chosen suggestion.",
            "quickInputList.focusBackground", QPalette::Highlight),
    chained("editorSuggestWidget.selectedForeground", "Text of the chosen suggestion.",
            "quickInputList.focusForeground", QPalette::HighlightedText),
    chained("editorSuggestWidget.selectedIconForeground", "Icon of the chosen suggestion.",
            "quickInputList.focusForeground", QPalette::HighlightedText),
    optional_fixed("editorUnnecessaryCode.border", "Dashes below unused code.", qRgba(0, 0, 0, 0)),
    optional_fixed("editorUnnecessaryCode.opacity", "Its alpha is how strong unused code is drawn.",
                   qRgba(0, 0, 0, 0xaa)),
    optional_fixed("editorWarning.foreground", "Underline of a warning.", qRgb(0xcc, 0xa7, 0x00)),
    from_palette("editorWhitespace.foreground",
                 "Marks drawn for spaces and tabs by editor.renderWhitespace.",
                 QPalette::PlaceholderText),
    from_palette("editorWidget.background",
                 "Background of a widget of the editor, such as find and replace.",
                 QPalette::Window),
    from_palette("editorWidget.foreground", "Text of a widget of the editor.",
                 QPalette::WindowText),
    fixed_color("errorForeground", "Text that reports a failure, such as that nothing was found.",
                qRgb(0xf4, 0x87, 0x71)),
    from_palette("focusBorder",
                 "Border of the focused control; the default of other focus-related borders.",
                 QPalette::Highlight),
    from_palette("foreground", "Text of the workbench where no part has a color of its own.",
                 QPalette::WindowText),
    from_palette("icon.foreground", "Icons of buttons.", QPalette::WindowText),
    from_palette("input.background", "Background of an input field.", QPalette::Base),
    chained("input.border", "Border of an input field.", "widget.border", QPalette::WindowText),
    from_palette("input.foreground", "Text of an input field.", QPalette::Text),
    from_palette("input.placeholderForeground", "Placeholder text of an input field.",
                 QPalette::PlaceholderText),
    from_palette("inputOption.activeBackground",
                 "Background of an option in an input field that is on.", QPalette::Midlight),
    from_palette("inputOption.activeBorder", "Border of an option in an input field that is on.",
                 QPalette::Highlight),
    from_palette("inputOption.activeForeground", "Icon of an option in an input field that is on.",
                 QPalette::Text),
    optional_color("inputOption.hoverBackground",
                   "Background of an option in an input field under the mouse.",
                   QPalette::Midlight),
    fixed_color("inputValidation.errorBackground",
                "Background of the message under an input field that holds a value that is not "
                "accepted.",
                qRgb(0x5a, 0x1d, 0x1d)),
    fixed_color("inputValidation.errorBorder",
                "Border of the message under an input field that holds a value that is not "
                "accepted.",
                qRgb(0xbe, 0x11, 0x00)),
    fixed_color("inputValidation.errorForeground",
                "Text of the message under an input field that holds a value that is not "
                "accepted.",
                qRgb(0xff, 0xff, 0xff)),
    from_palette("keybindingLabel.background", "Background of a key drawn as a keycap.",
                 QPalette::Midlight),
    from_palette("keybindingLabel.border", "Border of a keycap.", QPalette::Mid),
    from_palette("keybindingLabel.bottomBorder", "Bottom border of a keycap.", QPalette::Mid),
    from_palette("keybindingLabel.foreground", "Text of a keycap.", QPalette::WindowText),
    from_palette("list.activeSelectionBackground",
                 "Background of the selected row of a list or tree that has the keyboard focus.",
                 QPalette::Highlight),
    from_palette("list.activeSelectionForeground",
                 "Text of the selected row of a list or tree that has the keyboard focus.",
                 QPalette::HighlightedText),
    from_palette("list.dropBackground",
                 "Background of the rows of the folder that a drag would drop into.",
                 QPalette::Midlight),
    fixed_color("list.errorForeground",
                "Text of an item of a list or tree that has an error, such as the title of the tab "
                "of a file that was deleted.",
                qRgb(0xf4, 0x87, 0x71)),
    from_palette("list.highlightForeground",
                 "The characters of a list item that match what was typed.", QPalette::Link),
    from_palette("list.hoverBackground", "Background of the row of a list or tree under the mouse.",
                 QPalette::Midlight),
    chained("list.hoverForeground", "Text of the row of a list or tree under the mouse.",
            "sideBar.foreground", QPalette::WindowText),
    from_palette("list.inactiveSelectionBackground",
                 "Background of the selected row of a list or tree that does not have the "
                 "keyboard focus.",
                 QPalette::Mid),
    chained("list.inactiveSelectionForeground",
            "Text of the selected row of a list or tree that does not have the keyboard focus.",
            "sideBar.foreground", QPalette::WindowText),
    from_palette("menu.background", "Background of the menus of the menu bar.", QPalette::Window),
    chained("menu.border", "Border around a menu.", "widget.border", QPalette::WindowText),
    from_palette("menu.foreground", "Text of the items of a menu.", QPalette::WindowText),
    from_palette("menu.selectionBackground", "Background of the item of a menu that is chosen.",
                 QPalette::Highlight),
    from_palette("menu.selectionForeground", "Text of the item of a menu that is chosen.",
                 QPalette::HighlightedText),
    from_palette("menu.separatorBackground", "Line between groups of items of a menu.",
                 QPalette::Mid),
    from_palette("panel.background", "Background of the bottom panel.", QPalette::Base),
    from_palette("panel.border", "Border between the panel and the editor area.", QPalette::Mid),
    from_palette("panelTitle.activeBorder", "Line under the active title in the panel header.",
                 QPalette::Highlight),
    from_palette("panelTitle.activeForeground", "The active title in the panel header.",
                 QPalette::Text),
    from_palette("panelTitle.inactiveForeground", "The inactive titles in the panel header.",
                 QPalette::PlaceholderText),
    from_palette("pickerGroup.border", "Line above a group of items of the quick pick.",
                 QPalette::Mid),
    optional_fixed("problemsErrorIcon.foreground", "Icon of an error.", qRgb(0xf1, 0x4c, 0x4c),
                   "editorError.foreground"),
    optional_fixed("problemsInfoIcon.foreground", "Icon of an information.", qRgb(0x59, 0xa4, 0xf9),
                   "editorInfo.foreground"),
    optional_fixed("problemsWarningIcon.foreground", "Icon of a warning.", qRgb(0xcc, 0xa7, 0x00),
                   "editorWarning.foreground"),
    from_palette("quickInput.background", "Background of the quick pick and the command palette.",
                 QPalette::Base),
    from_palette("quickInput.foreground", "Text of the quick pick and the command palette.",
                 QPalette::Text),
    from_palette("quickInputList.focusBackground",
                 "Background of the chosen item of the quick pick list.", QPalette::Highlight),
    from_palette("quickInputList.focusForeground",
                 "Text of the chosen item of the quick pick list.", QPalette::HighlightedText),
    chained("sash.hoverBorder", "Border of a splitter handle that is hovered or dragged.",
            "focusBorder", QPalette::Highlight),
    optional_color("scrollbar.background", "Track of the scroll bars.", QPalette::Window),
    optional_color("scrollbar.shadow", "Shadow at the top of the editor while it is scrolled down.",
                   QPalette::Shadow),
    optional_color("scrollbarSlider.activeBackground",
                   "Slider of a scroll bar while it is dragged.", QPalette::Dark),
    optional_color("scrollbarSlider.background", "Slider of a scroll bar.", QPalette::Mid),
    optional_color("scrollbarSlider.hoverBackground", "Slider of a scroll bar under the pointer.",
                   QPalette::Midlight),
    from_palette("sideBar.background", "Background of the sidebar.", QPalette::Window),
    from_palette("sideBar.border", "Border between the sidebar and the editor area.",
                 QPalette::Mid),
    from_palette("sideBar.foreground", "Text of the sidebar.", QPalette::WindowText),
    from_palette("sideBarTitle.foreground", "Title at the top of the sidebar.",
                 QPalette::WindowText),
    from_palette("statusBar.background", "Background of the status bar.", QPalette::Window),
    optional_color("statusBar.border", "Border above the status bar.", QPalette::Mid),
    from_palette("statusBar.foreground", "Text of the status bar.", QPalette::WindowText),
    from_palette("statusBarItem.activeBackground",
                 "Background of a status bar item while the mouse button is down.", QPalette::Mid),
    from_palette("statusBarItem.hoverBackground",
                 "Background of a status bar item under the mouse.", QPalette::Midlight),
    chained("symbolIcon.arrayForeground", "Icon of a array symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.booleanForeground", "Icon of a boolean symbol.", "foreground",
            QPalette::WindowText),
    optional_fixed("symbolIcon.classForeground", "Icon of a class symbol.", qRgb(0xee, 0x9d, 0x28)),
    chained("symbolIcon.colorForeground", "Icon of a color symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.constantForeground", "Icon of a constant symbol.", "foreground",
            QPalette::WindowText),
    optional_fixed("symbolIcon.constructorForeground", "Icon of a constructor symbol.",
                   qRgb(0xb1, 0x80, 0xd7)),
    optional_fixed("symbolIcon.enumeratorForeground", "Icon of a enumeration symbol.",
                   qRgb(0xee, 0x9d, 0x28)),
    optional_fixed("symbolIcon.enumeratorMemberForeground", "Icon of a enumeration member symbol.",
                   qRgb(0x75, 0xbe, 0xff)),
    optional_fixed("symbolIcon.eventForeground", "Icon of a event symbol.", qRgb(0xee, 0x9d, 0x28)),
    optional_fixed("symbolIcon.fieldForeground", "Icon of a field symbol.", qRgb(0x75, 0xbe, 0xff)),
    chained("symbolIcon.fileForeground", "Icon of a file symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.folderForeground", "Icon of a folder symbol.", "foreground",
            QPalette::WindowText),
    optional_fixed("symbolIcon.functionForeground", "Icon of a function symbol.",
                   qRgb(0xb1, 0x80, 0xd7)),
    optional_fixed("symbolIcon.interfaceForeground", "Icon of a interface symbol.",
                   qRgb(0x75, 0xbe, 0xff)),
    chained("symbolIcon.keyForeground", "Icon of a key symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.keywordForeground", "Icon of a keyword symbol.", "foreground",
            QPalette::WindowText),
    optional_fixed("symbolIcon.methodForeground", "Icon of a method symbol.",
                   qRgb(0xb1, 0x80, 0xd7)),
    chained("symbolIcon.moduleForeground", "Icon of a module symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.namespaceForeground", "Icon of a namespace symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.nullForeground", "Icon of a null symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.numberForeground", "Icon of a number symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.objectForeground", "Icon of a object symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.operatorForeground", "Icon of a operator symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.packageForeground", "Icon of a package symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.propertyForeground", "Icon of a property symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.referenceForeground", "Icon of a reference symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.snippetForeground", "Icon of a snippet symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.stringForeground", "Icon of a string symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.structForeground", "Icon of a struct symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.textForeground", "Icon of a text symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.typeParameterForeground", "Icon of a type parameter symbol.", "foreground",
            QPalette::WindowText),
    chained("symbolIcon.unitForeground", "Icon of a unit symbol.", "foreground",
            QPalette::WindowText),
    optional_fixed("symbolIcon.variableForeground", "Icon of a variable symbol.",
                   qRgb(0x75, 0xbe, 0xff)),
    from_palette("tab.activeBackground", "Background of the selected tab.", QPalette::Base),
    optional_color("tab.activeBorder", "Line below the selected tab.", QPalette::Highlight),
    from_palette("tab.activeBorderTop", "Line on top of the selected tab.", QPalette::Highlight),
    from_palette("tab.activeForeground", "Title of the selected tab.", QPalette::Text),
    from_palette("tab.border", "Border between tabs.", QPalette::Mid),
    chained("tab.dragAndDropBorder", "Line where a dragged tab would go among the tabs.",
            "tab.activeForeground", QPalette::Text),
    optional_color("tab.hoverBackground", "Background of a tab under the mouse.",
                   QPalette::Midlight),
    from_palette("tab.inactiveBackground", "Background of the tabs that are not selected.",
                 QPalette::Window),
    from_palette("tab.inactiveForeground", "Titles of the tabs that are not selected.",
                 QPalette::WindowText),
    chained("tab.lastPinnedBorder",
            "Border on the right of the last pinned tab, when others follow.", "tab.border",
            QPalette::Mid),
    chained("tab.unfocusedActiveBackground",
            "Background of the selected tab of a group that does not have the focus.",
            "tab.activeBackground", QPalette::Base),
    optional_color("tab.unfocusedActiveBorderTop",
                   "Line on top of the selected tab of a group that does not have the focus.",
                   QPalette::Highlight),
    chained("tab.unfocusedActiveForeground",
            "Title of the selected tab of a group that does not have the focus.",
            "tab.activeForeground", QPalette::Text),
    chained("tab.unfocusedInactiveBackground",
            "Background of the other tabs of a group that does not have the focus.",
            "tab.inactiveBackground", QPalette::Window),
    chained("tab.unfocusedInactiveForeground",
            "Titles of the other tabs of a group that does not have the focus.",
            "tab.inactiveForeground", QPalette::WindowText),
    optional_fixed("textBlockQuote.background", "Background of a block quote in Markdown.",
                   qRgb(0x22, 0x22, 0x22)),
    optional_fixed("textBlockQuote.border", "Bar beside a block quote in Markdown.",
                   qRgba(0x00, 0x7a, 0xcc, 0x80)),
    optional_fixed("textCodeBlock.background", "Background of code in Markdown.",
                   qRgba(0x0a, 0x0a, 0x0a, 0x66)),
    optional_fixed("textLink.activeForeground", "Link under the pointer.", qRgb(0x37, 0x94, 0xff)),
    optional_fixed("textLink.foreground", "Link in text.", qRgb(0x37, 0x94, 0xff)),
    optional_fixed("textPreformat.background", "Background of code that is part of a line.",
                   qRgba(0xff, 0xff, 0xff, 0x1a)),
    optional_fixed("textPreformat.foreground", "Code that is part of a line.",
                   qRgb(0xd7, 0xba, 0x7d)),
    optional_fixed("textSeparator.foreground", "Rule in Markdown.", qRgba(0xff, 0xff, 0xff, 0x2e)),
    from_palette("titleBar.activeBackground",
                 "Background of the title bar of the window that is active.", QPalette::Window),
    from_palette("titleBar.activeForeground",
                 "Text and icons of the title bar of the active window.", QPalette::WindowText),
    from_palette("titleBar.border", "Border below the title bar, and around the window.",
                 QPalette::Mid),
    chained("titleBar.inactiveBackground",
            "Background of the title bar of a window that is not active.",
            "titleBar.activeBackground", QPalette::Window),
    chained("titleBar.inactiveForeground",
            "Text and icons of the title bar of a window that is not active.",
            "titleBar.activeForeground", QPalette::PlaceholderText),
    optional_color(
        "toolbar.hoverBackground",
        "Background of a small button, such as the close button of a tab, under the mouse.",
        QPalette::Midlight),
    optional_color("toolbar.hoverOutline",
                   "Dashed outline of a small button under the mouse, in high contrast themes.",
                   QPalette::Highlight),
    from_palette("widget.border", "Border of popups such as the quick pick.", QPalette::WindowText),
    // No shadow where the theme and the registry give none, as in the high contrast themes.
    {"widget.shadow",
     "Shadow around popups such as the quick pick.",
     {},
     QPalette::NoRole,
     0,
     true},
};

constexpr int max_chain = 4;
const QColor unknown_key_color(255, 0, 255);

std::optional<std::size_t> find(std::string_view key) {
    const auto found = std::ranges::lower_bound(table, key, {}, &WorkbenchColorKey::key);
    if (found == std::end(table) || found->key != key) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - std::begin(table));
}

} // namespace

WorkbenchColors::WorkbenchColors(const QPalette& palette, QObject* parent)
    : QObject(parent), palette_(palette), themed_(std::size(table)) {}

std::span<const WorkbenchColorKey> WorkbenchColors::known_keys() {
    return table;
}

QColor WorkbenchColors::color(std::string_view key) const {
    const auto index = find(key);
    return index ? resolve(*index, 0) : unknown_key_color;
}

bool WorkbenchColors::is_themed(std::string_view key) const {
    const auto index = find(key);
    return index && themed_[*index].has_value();
}

QColor WorkbenchColors::resolve(std::size_t index, int depth) const {
    if (themed_[index]) {
        return *themed_[index];
    }
    const WorkbenchColorKey& entry = table[index];
    if (!entry.fallback_key.empty() && depth < max_chain) {
        if (const auto other = find(entry.fallback_key)) {
            return resolve(*other, depth + 1);
        }
    }
    return entry.role == QPalette::NoRole ? QColor::fromRgba(entry.fixed)
                                          : palette_.color(entry.role);
}

std::vector<std::optional<QColor>> WorkbenchColors::themed_values(const Colors& theme) {
    std::vector<std::optional<QColor>> values(std::size(table));
    for (std::size_t i = 0; i < std::size(table); ++i) {
        if (const auto value = theme.find(std::string(table[i].key));
            value != theme.end() && value->second.isValid()) {
            values[i] = value->second;
        }
    }
    return values;
}

void WorkbenchColors::set_colors(const Colors& theme) {
    auto values = themed_values(theme);
    if (values == themed_) {
        return;
    }
    themed_ = std::move(values);
    emit changed();
}

core::ThemeKind WorkbenchColors::kind() const {
    if (kind_) {
        return *kind_;
    }
    return palette_.color(QPalette::Base).lightness() > 127 ? core::ThemeKind::light
                                                            : core::ThemeKind::dark;
}

void WorkbenchColors::set_theme(const Colors& theme,
                                std::shared_ptr<const core::TokenTheme> token_theme,
                                core::ThemeKind kind) {
    auto values = themed_values(theme);
    if (values == themed_ && token_theme == token_theme_ && kind_ == kind) {
        return;
    }
    themed_ = std::move(values);
    token_theme_ = std::move(token_theme);
    kind_ = kind;
    emit changed();
}

void WorkbenchColors::set_palette(const QPalette& palette) {
    if (palette == palette_) {
        return;
    }
    palette_ = palette;
    emit changed();
}

void WorkbenchColors::set_token_theme(std::shared_ptr<const core::TokenTheme> theme) {
    if (theme == token_theme_) {
        return;
    }
    token_theme_ = std::move(theme);
    emit changed();
}

} // namespace anvil::ui
