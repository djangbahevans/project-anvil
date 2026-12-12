#include "anvil/core/char_class.hpp"
#include "anvil/core/editing.hpp"
#include "line_spans.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::core;

namespace {

constexpr const char* astral = "\xF0\x9F\x98\x80"; // 4 bytes, 2 UTF-16 units
constexpr const char* eacute = "\xC3\xA9";         // 2 bytes

struct Editor {
    explicit Editor(std::string_view text,
                    std::vector<Selection> selections = {Selection::caret(0)})
        : document(*Text::from_utf8(text)), controller(document) {
        EXPECT_TRUE(document.set_selections(SelectionSet::from(std::move(selections))).has_value());
    }

    std::string text() const {
        return document.text().to_string();
    }
    std::vector<Selection> selections() const {
        return document.selections().all();
    }
    Selection primary() const {
        return document.selections().primary();
    }

    Document document;
    EditController controller;
};

using Carets = std::vector<Selection>;

} // namespace

TEST(EditControllerTyping, InsertsAtTheCaretAndAdvancesIt) {
    Editor editor("ac", {Selection::caret(1)});
    const EditOutcome outcome = editor.controller.type("b");
    EXPECT_EQ(editor.text(), "abc");
    EXPECT_EQ(editor.primary(), Selection::caret(2));
    ASSERT_TRUE(outcome.change.has_value());
    EXPECT_TRUE(outcome.selections_changed);
}

TEST(EditControllerTyping, ReplacesTheSelection) {
    Editor editor("hello world", {Selection{6, 11}});
    editor.controller.type("there");
    EXPECT_EQ(editor.text(), "hello there");
    EXPECT_EQ(editor.primary(), Selection::caret(11));
}

TEST(EditControllerTyping, TypesAtEveryCursor) {
    Editor editor("a b", {Selection::caret(1), Selection::caret(3)});
    editor.controller.type("!");
    EXPECT_EQ(editor.text(), "a! b!");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(2), Selection::caret(5)}));
}

TEST(EditControllerTyping, MultiCursorReplacementKeepsEachCaretAfterItsText) {
    Editor editor("one two", {Selection{0, 3}, Selection{4, 7}});
    editor.controller.type("X");
    EXPECT_EQ(editor.text(), "X X");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection::caret(3)}));
}

TEST(EditControllerTyping, IgnoresEmptyInputAndNormalizesLineBreaks) {
    Editor editor("ab", {Selection::caret(1)});
    EXPECT_FALSE(editor.controller.type("").changed_anything());
    editor.controller.type("x\r\ny");
    EXPECT_EQ(editor.text(), "ax\nyb");
    EXPECT_EQ(editor.primary(), Selection::caret(4));
}

TEST(EditControllerTyping, ConsecutiveTypingUndoesAsOneStep) {
    Editor editor("");
    editor.controller.type("a");
    editor.controller.type("b");
    editor.controller.type("c");
    ASSERT_EQ(editor.text(), "abc");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "");
    EXPECT_FALSE(editor.document.can_undo());
}

TEST(EditControllerTyping, MovingTheCaretStartsANewUndoStep) {
    Editor editor("");
    editor.controller.type("a");
    editor.controller.type("b");
    editor.controller.move(Motion::left);
    editor.controller.type("X");
    ASSERT_EQ(editor.text(), "aXb");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "ab");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "");
}

TEST(EditControllerTyping, ALineBreakDoesNotJoinThePrecedingTyping) {
    Editor editor("");
    editor.controller.type("a");
    editor.controller.type("\n");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a");
}

TEST(EditControllerTyping, EditsMadeElsewhereStartANewStep) {
    Editor editor("");
    editor.controller.type("a");
    ASSERT_TRUE(editor.document.apply_edits(std::vector<Edit>{{1, 1, "!"}}).has_value());
    editor.controller.type("b");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a!");
}

TEST(EditControllerTyping, PasteIsItsOwnUndoStep) {
    Editor editor("");
    editor.controller.type("a");
    editor.controller.paste("xyz");
    editor.controller.type("b");
    ASSERT_EQ(editor.text(), "axyzb");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "axyz");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a");
}

TEST(EditControllerNewline, KeepsTheIndentationOfTheLine) {
    Editor editor("    foo", {Selection::caret(7)});
    editor.controller.insert_newline({});
    EXPECT_EQ(editor.text(), "    foo\n    ");
    EXPECT_EQ(editor.primary(), Selection::caret(12));
}

TEST(EditControllerNewline, InsideTheIndentationKeepsOnlyWhatPrecedesTheCaret) {
    Editor editor("    foo", {Selection::caret(2)});
    editor.controller.insert_newline({});
    EXPECT_EQ(editor.text(), "  \n    foo");
    EXPECT_EQ(editor.primary(), Selection::caret(5));
}

TEST(EditControllerNewline, ReplacesTheSelectionAndWorksAtEveryCursor) {
    Editor editor("\tab\n  cd", {Selection{2, 3}, Selection::caret(8)});
    editor.controller.insert_newline({.indentation = {4, false}});
    EXPECT_EQ(editor.text(), "\ta\n\t\n  cd\n  ");
    EXPECT_EQ(editor.selections().size(), 2u);
}

TEST(EditControllerNewline, StartsAnUndoStepThatTheTypingAfterItJoins) {
    Editor editor("");
    editor.controller.type("a");
    editor.controller.insert_newline({});
    editor.controller.type("b");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "");
}

TEST(EditControllerDelete, BackspaceRemovesTheCharacterBeforeTheCaret) {
    Editor editor("abc", {Selection::caret(3)});
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "ab");
    EXPECT_EQ(editor.primary(), Selection::caret(2));
}

TEST(EditControllerDelete, BackspaceRemovesWholeCharacters) {
    Editor editor(std::string("a") + astral + eacute, {Selection::caret(7)});
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), std::string("a") + astral);
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "a");
}

TEST(EditControllerDelete, BackspaceAtTheStartDoesNothing) {
    Editor editor("abc", {Selection::caret(0)});
    EXPECT_FALSE(editor.controller.delete_backward().changed_anything());
    EXPECT_EQ(editor.text(), "abc");
}

TEST(EditControllerDelete, BackspaceDeletesTheSelectionInsteadOfACharacter) {
    Editor editor("hello", {Selection{1, 4}});
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "ho");
    EXPECT_EQ(editor.primary(), Selection::caret(1));
}

TEST(EditControllerDelete, BackspaceAtEveryCursor) {
    Editor editor("abcd", {Selection::caret(2), Selection::caret(4)});
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "ac");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection::caret(2)}));
}

TEST(EditControllerDelete, BackspaceSkipsCursorsAtTheStartButServesTheOthers) {
    Editor editor("ab", {Selection::caret(0), Selection::caret(2)});
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "a");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(0), Selection::caret(1)}));
}

TEST(EditControllerDelete, DeleteForwardRemovesTheCharacterAfterTheCaret) {
    Editor editor(std::string(astral) + "bc", {Selection::caret(0)});
    editor.controller.delete_forward();
    EXPECT_EQ(editor.text(), "bc");
    EXPECT_FALSE(Editor("x", {Selection::caret(1)}).controller.delete_forward().changed_anything());
}

TEST(EditControllerDelete, ConsecutiveBackspacesUndoTogether) {
    Editor editor("abcd", {Selection::caret(4)});
    editor.controller.delete_backward();
    editor.controller.delete_backward();
    editor.controller.delete_backward();
    ASSERT_EQ(editor.text(), "a");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "abcd");
}

TEST(EditControllerDelete, BackspaceAndForwardDeleteDoNotJoinEachOther) {
    Editor editor("abcd", {Selection::caret(2)});
    editor.controller.delete_backward();
    editor.controller.delete_forward();
    ASSERT_EQ(editor.text(), "ad");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "acd");
}

TEST(EditControllerDelete, ABackspaceThatJoinsLinesStartsAnUndoStepThatLaterOnesJoin) {
    Editor editor("a\nbc", {Selection::caret(4)});
    editor.controller.delete_backward();
    editor.controller.delete_backward();
    editor.controller.delete_backward();
    editor.controller.delete_backward();
    ASSERT_EQ(editor.text(), "");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a\n");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a\nbc");
}

TEST(EditControllerDelete, ADeleteThatJoinsLinesStartsAnUndoStepThatLaterOnesJoin) {
    Editor editor("ab\nc", {Selection::caret(0)});
    editor.controller.delete_forward();
    editor.controller.delete_forward();
    editor.controller.delete_forward();
    editor.controller.delete_forward();
    ASSERT_EQ(editor.text(), "");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "\nc");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "ab\nc");
}

TEST(EditControllerDelete, OneCaretThatJoinsLinesStartsAStepForAllOfThem) {
    Editor editor("ab\ncd", {Selection::caret(2), Selection::caret(4)});
    editor.controller.delete_backward();
    ASSERT_EQ(editor.text(), "a\nd");
    editor.controller.delete_backward();
    ASSERT_EQ(editor.text(), "d");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a\nd");
}

TEST(EditControllerDelete, AKeyThatDeletesNothingEndsTheUndoStepOfTheOtherKey) {
    Editor e("abc", {Selection::caret(0)});
    e.controller.delete_forward();
    e.controller.delete_backward();
    e.controller.delete_forward();
    EXPECT_EQ(e.text(), "c");
    e.controller.undo();
    EXPECT_EQ(e.text(), "bc");

    Editor end("abc", {Selection::caret(3)});
    end.controller.delete_backward();
    end.controller.delete_forward();
    end.controller.delete_backward();
    EXPECT_EQ(end.text(), "a");
    end.controller.undo();
    EXPECT_EQ(end.text(), "ab");
}

TEST(EditControllerDelete, DeleteSelectionLeavesCaretsAlone) {
    Editor editor("abcdef", {Selection{0, 2}, Selection::caret(5)});
    editor.controller.delete_selection();
    EXPECT_EQ(editor.text(), "cdef");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(0), Selection::caret(3)}));
    EXPECT_FALSE(
        Editor("abc", {Selection::caret(2)}).controller.delete_selection().changed_anything());
}

TEST(EditControllerMove, LeftAndRightStepOverWholeCharacters) {
    Editor editor(std::string("a") + astral + "b");
    for (const std::size_t expected : {1u, 5u, 6u, 6u}) {
        editor.controller.move(Motion::right);
        EXPECT_EQ(editor.primary(), Selection::caret(expected));
    }
    for (const std::size_t expected : {5u, 1u, 0u, 0u}) {
        editor.controller.move(Motion::left);
        EXPECT_EQ(editor.primary(), Selection::caret(expected));
    }
}

TEST(EditControllerMove, LeftAndRightCollapseASelection) {
    Editor left("abcdef", {Selection{4, 2}});
    left.controller.move(Motion::left);
    EXPECT_EQ(left.primary(), Selection::caret(2));
    Editor right("abcdef", {Selection{2, 4}});
    right.controller.move(Motion::right);
    EXPECT_EQ(right.primary(), Selection::caret(4));
}

TEST(EditControllerMove, ExtendingKeepsTheAnchor) {
    Editor editor("abcdef", {Selection::caret(2)});
    editor.controller.move(Motion::right, true);
    editor.controller.move(Motion::right, true);
    EXPECT_EQ(editor.primary(), (Selection{2, 4}));
    editor.controller.move(Motion::left, true);
    editor.controller.move(Motion::left, true);
    editor.controller.move(Motion::left, true);
    EXPECT_EQ(editor.primary(), (Selection{2, 1}));
}

TEST(EditControllerMove, VerticalMovementReturnsToTheOriginalColumn) {
    Editor editor("abcdef\nab\nabcdef", {Selection::caret(5)});
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.primary(), Selection::caret(9));
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.primary(), Selection::caret(15));
    editor.controller.move(Motion::up);
    EXPECT_EQ(editor.primary(), Selection::caret(9));
    editor.controller.move(Motion::up);
    EXPECT_EQ(editor.primary(), Selection::caret(5));
}

TEST(EditControllerMove, HorizontalMovementForgetsTheGoalColumn) {
    Editor editor("abcdef\nab\nabcdef", {Selection::caret(5)});
    editor.controller.move(Motion::down);
    editor.controller.move(Motion::left);
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.primary(), Selection::caret(11)); // column 1 of the last line
}

TEST(EditControllerMove, UpOnTheFirstLineGoesToTheStartAndDownOnTheLastToTheEnd) {
    Editor editor("ab\ncd", {Selection::caret(1)});
    editor.controller.move(Motion::up);
    EXPECT_EQ(editor.primary(), Selection::caret(0));
    editor.controller.move(Motion::down);
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.primary(), Selection::caret(5));
}

TEST(EditControllerMove, VerticalMovementKeepsTheVisibleColumnAcrossATab) {
    Editor editor("\tab\n    cd", {Selection::caret(2)});
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.primary(), Selection::caret(9)) << "after the c, visible column 5";
    editor.controller.move(Motion::up);
    EXPECT_EQ(editor.primary(), Selection::caret(2));
}

TEST(EditControllerMove, TheTabSizeSetsTheVisibleColumns) {
    Editor editor("\ta\nabcdefghij", {Selection::caret(1)});
    editor.controller.set_tab_size(8);
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.primary(), Selection::caret(11));
}

TEST(EditControllerMove, TheColumnReturnedToAfterAShortLineIsAVisibleColumn) {
    Editor editor("\t\tx\n\nabcdefghij", {Selection::caret(2)});
    editor.controller.move(Motion::down);
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.primary(), Selection::caret(13)); // visible column 8 of the last line
}

TEST(EditControllerMove, SeveralCursorsEachKeepTheirOwnVisibleColumn) {
    Editor editor("\ta\n\tb\n    cd\nabcdefgh", {Selection::caret(2), Selection::caret(4)});
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.selections(),
              (std::vector<Selection>{Selection::caret(5), Selection::caret(10)}));
}

TEST(EditControllerMove, LineAndDocumentBoundaries) {
    Editor editor("abc\ndef\nghi", {Selection::caret(5)});
    editor.controller.move(Motion::line_start);
    EXPECT_EQ(editor.primary(), Selection::caret(4));
    editor.controller.move(Motion::line_end);
    EXPECT_EQ(editor.primary(), Selection::caret(7));
    editor.controller.move(Motion::document_start);
    EXPECT_EQ(editor.primary(), Selection::caret(0));
    editor.controller.move(Motion::document_end);
    EXPECT_EQ(editor.primary(), Selection::caret(11));
}

namespace {

// Where Home goes, by the book: the column of the first character that is not a space or a tab,
// the start of the line when the caret is there already or the line has no such character.
std::size_t reference_home(const std::string& text, std::size_t offset) {
    const std::size_t newline = offset == 0 ? std::string::npos : text.rfind('\n', offset - 1);
    const std::size_t start = newline == std::string::npos ? 0 : newline + 1;
    const std::size_t end = std::min(text.find('\n', start), text.size());
    const std::size_t first = text.find_first_not_of(" \t", start);
    if (first == std::string::npos || first >= end || first == offset) {
        return start;
    }
    return first;
}

std::size_t home_from(std::string_view text, std::size_t offset) {
    Editor editor(text, {Selection::caret(offset)});
    editor.controller.move(Motion::home);
    EXPECT_TRUE(editor.primary().empty());
    return editor.primary().active;
}

} // namespace

TEST(EditControllerHome, GoesToTheFirstNonWhitespaceCharacterOfAnIndentedLine) {
    EXPECT_EQ(home_from("    abc", 7), 4U);
    EXPECT_EQ(home_from("    abc", 0), 4U);
    EXPECT_EQ(home_from("    abc", 2), 4U);
    EXPECT_EQ(home_from("\t\t abc", 6), 3U);
}

TEST(EditControllerHome, GoesToTheStartOfTheLineWhenTheCaretIsAtTheFirstCharacter) {
    EXPECT_EQ(home_from("    abc", 4), 0U);
    EXPECT_EQ(home_from("x\n  abc", 4), 2U);
}

TEST(EditControllerHome, GoesFromTheStartOfTheLineToTheFirstCharacter) {
    EXPECT_EQ(home_from("x\n  abc", 2), 4U);
}

TEST(EditControllerHome, StaysAtColumnOneOnAnUnindentedLine) {
    EXPECT_EQ(home_from("abc", 2), 0U);
    EXPECT_EQ(home_from("abc", 0), 0U);
    EXPECT_EQ(home_from("x\nabc", 4), 2U);
}

TEST(EditControllerHome, GoesToTheStartOfABlankOrWhitespaceOnlyLine) {
    EXPECT_EQ(home_from("a\n\nb", 2), 2U);
    EXPECT_EQ(home_from("a\n   \nb", 5), 2U);
    EXPECT_EQ(home_from("a\n   \nb", 2), 2U);
    EXPECT_EQ(home_from("a\n \t \nb", 4), 2U);
}

TEST(EditControllerHome, WorksOnTheLastLineAndWithMultibyteText) {
    EXPECT_EQ(home_from("a\n  b", 5), 4U);
    EXPECT_EQ(home_from(std::string("  ") + eacute + astral, 8), 2U);
    EXPECT_EQ(home_from(std::string("  ") + eacute + astral, 2), 0U);
}

TEST(EditControllerHome, FindsTheCharacterBeyondALongRunOfWhitespace) {
    const std::string indent(200, ' ');
    EXPECT_EQ(home_from(indent + "x", 201), 200U);
    EXPECT_EQ(home_from(indent + "x", 200), 0U);
    EXPECT_EQ(home_from(indent, 100), 0U);
    EXPECT_EQ(home_from(std::string(64, ' ') + "x", 0), 64U);
}

TEST(EditControllerHome, ExtendsTheSelectionFromTheAnchor) {
    Editor editor("  abc", {Selection{5, 5}});
    editor.controller.move(Motion::home, true);
    EXPECT_EQ(editor.primary(), (Selection{5, 2}));
    editor.controller.move(Motion::home, true);
    EXPECT_EQ(editor.primary(), (Selection{5, 0}));
    editor.controller.move(Motion::home, true);
    EXPECT_EQ(editor.primary(), (Selection{5, 2}));
}

TEST(EditControllerHome, MovesFromTheActiveEndAndCollapsesASelection) {
    Editor editor("  abc", {Selection{4, 3}});
    editor.controller.move(Motion::home);
    EXPECT_EQ(editor.primary(), Selection::caret(2));
}

TEST(EditControllerHome, MovesEveryCaretByItsOwnLine) {
    // Lines: "  a" at 0, "b" at 4, "    c" at 6, "  " at 12.
    Editor editor("  a\nb\n    c\n  ", {Selection::caret(3), Selection::caret(4),
                                        Selection::caret(11), Selection::caret(14)});
    editor.controller.move(Motion::home);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(2), Selection::caret(4),
                                           Selection::caret(10), Selection::caret(12)}));
    editor.controller.move(Motion::home);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(0), Selection::caret(4),
                                           Selection::caret(6), Selection::caret(12)}));
}

TEST(EditControllerHome, AgreesWithTheReferenceOnRandomText) {
    std::uint32_t seed = 12345;
    const auto next = [&seed](std::uint32_t bound) {
        seed = seed * 1664525U + 1013904223U;
        return (seed >> 8) % bound;
    };
    constexpr char alphabet[] = {' ', ' ', '\t', 'a', 'b', '\n'};
    for (int round = 0; round < 400; ++round) {
        std::string text;
        const std::uint32_t length = next(40);
        for (std::uint32_t i = 0; i < length; ++i) {
            text += alphabet[next(6)];
        }
        for (std::size_t offset = 0; offset <= text.size(); ++offset) {
            ASSERT_EQ(home_from(text, offset), reference_home(text, offset))
                << "text " << testing::PrintToString(text) << " offset " << offset;
        }
    }
}

TEST(EditControllerMove, WordMotionsSkipSpacesAndStopAtClassChanges) {
    Editor editor("foo bar_baz  +-  qux");
    for (const std::size_t expected : {3u, 11u, 15u, 20u, 20u}) {
        editor.controller.move(Motion::word_right);
        EXPECT_EQ(editor.primary(), Selection::caret(expected));
    }
    for (const std::size_t expected : {17u, 13u, 4u, 0u, 0u}) {
        editor.controller.move(Motion::word_left);
        EXPECT_EQ(editor.primary(), Selection::caret(expected));
    }
}

TEST(EditControllerMove, WordMotionsTreatNonAsciiLettersAsWordCharacters) {
    Editor editor(std::string("caf") + eacute + " ok");
    editor.controller.move(Motion::word_right);
    EXPECT_EQ(editor.primary(), Selection::caret(5));
}

TEST(EditControllerMove, AnEditThatLeavesTheCaretWhereItWasForgetsTheColumn) {
    Editor editor("abcdef\nx\nabcdef", {Selection::caret(4)});
    editor.controller.move(Motion::down);
    ASSERT_EQ(editor.primary(), Selection::caret(8)) << "the end of the short line";
    editor.controller.delete_forward();
    ASSERT_EQ(editor.text(), "abcdef\nxabcdef");
    ASSERT_EQ(editor.primary(), Selection::caret(8));
    editor.controller.move(Motion::up);
    EXPECT_EQ(editor.primary(), Selection::caret(1)) << "the column it has, not the one it wanted";
}

TEST(EditControllerMove, EveryCursorMoves) {
    Editor editor("abcd", {Selection::caret(1), Selection::caret(3)});
    editor.controller.move(Motion::right);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(2), Selection::caret(4)}));
}

TEST(EditControllerMove, CursorsThatMeetAreMerged) {
    Editor editor("abc", {Selection::caret(1), Selection::caret(2)});
    editor.controller.move(Motion::right);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(2), Selection::caret(3)}));
    editor.controller.move(Motion::line_end);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(3)}));
}

TEST(EditControllerMove, ReportsWhetherAnythingChanged) {
    Editor editor("abc", {Selection::caret(0)});
    EXPECT_FALSE(editor.controller.move(Motion::left).changed_anything());
    EXPECT_FALSE(editor.controller.move(Motion::document_start).changed_anything());
    const EditOutcome moved = editor.controller.move(Motion::right);
    EXPECT_TRUE(moved.selections_changed);
    EXPECT_FALSE(moved.change.has_value());
}

TEST(EditControllerSelect, SelectAllCoversTheText) {
    Editor editor("abc\ndef");
    editor.controller.select_all();
    EXPECT_EQ(editor.primary(), (Selection{0, 7}));
}

TEST(EditControllerSelect, SetCaretPlacesASingleCaretOnACharacterBoundary) {
    Editor editor(std::string("a") + eacute + "b", {Selection::caret(0), Selection::caret(1)});
    editor.controller.set_caret(2);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1)}));
    editor.controller.set_caret(999);
    EXPECT_EQ(editor.primary(), Selection::caret(4));
}

TEST(EditControllerSelect, SetCaretWithExtendMovesTheActiveEnd) {
    Editor editor("abcdef", {Selection::caret(2)});
    editor.controller.set_caret(5, true);
    EXPECT_EQ(editor.primary(), (Selection{2, 5}));
    editor.controller.set_caret(0, true);
    EXPECT_EQ(editor.primary(), (Selection{2, 0}));
}

TEST(EditControllerSelect, AddCaretKeepsTheOthersAndMakesTheNewOnePrimary) {
    Editor editor("abcdef", {Selection::caret(1)});
    editor.controller.add_caret(4);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection::caret(4)}));
    EXPECT_EQ(editor.primary(), Selection::caret(4));
}

TEST(EditControllerSelect, ToggleCaretRemovesTheSelectionThatHasTheOffsetOrAddsACaret) {
    Editor editor("abcdefghij", {Selection::caret(1)});
    editor.controller.select_ranges({Selection::caret(1), Selection{5, 3}, Selection{7, 9}});
    for (const std::size_t end : {3U, 4U, 5U}) {
        editor.controller.toggle_caret(end);
        EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection{7, 9}})) << end;
        editor.controller.select_ranges({Selection::caret(1), Selection{5, 3}, Selection{7, 9}});
    }
    editor.controller.toggle_caret(1);
    EXPECT_EQ(editor.selections(), (Carets{Selection{5, 3}, Selection{7, 9}}));
    editor.controller.toggle_caret(6);
    EXPECT_EQ(editor.selections(), (Carets{Selection{5, 3}, Selection::caret(6), Selection{7, 9}}));
    EXPECT_EQ(editor.primary(), Selection::caret(6));
}

TEST(EditControllerSelect, ToggleCaretLeavesTheOnlySelection) {
    Editor editor("abcdef", {Selection::caret(2)});
    EXPECT_FALSE(editor.controller.toggle_caret(2).changed_anything());
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(2)}));
    editor.controller.select_ranges({Selection{1, 4}});
    editor.controller.toggle_caret(2);
    EXPECT_EQ(editor.selections(), (Carets{Selection{1, 4}}));
}

TEST(EditControllerSelect, ToggleCaretGoesBackThroughTheCursorsThatWerePrimary) {
    Editor editor("abcdefghijklmnop", {Selection::caret(0)});
    editor.controller.toggle_caret(8);
    editor.controller.toggle_caret(4);
    editor.controller.toggle_caret(12);
    editor.controller.toggle_caret(12);
    EXPECT_EQ(editor.primary(), Selection::caret(4));
    editor.controller.toggle_caret(4);
    EXPECT_EQ(editor.primary(), Selection::caret(8));
}

TEST(EditControllerSelect, ToggleCaretPassesOverTheCursorsThatAreGone) {
    Editor editor("abcdefghijklmnop", {Selection::caret(8)});
    editor.controller.toggle_caret(0);
    editor.controller.toggle_caret(4);
    editor.controller.toggle_caret(12);
    editor.controller.toggle_caret(4);
    EXPECT_EQ(editor.primary(), Selection::caret(12)) << "removing another leaves the primary";
    editor.controller.toggle_caret(12);
    EXPECT_EQ(editor.primary(), Selection::caret(0));
}

TEST(EditControllerSelect, ToggleCaretTakesSelectionsMadeAtOnceInTheOrderOfTheText) {
    Editor editor("abcdefghij", {Selection::caret(0)});
    editor.controller.select_ranges(
        {Selection::caret(1), Selection::caret(3), Selection::caret(5), Selection::caret(7)}, 2);
    editor.controller.toggle_caret(5);
    EXPECT_EQ(editor.primary(), Selection::caret(7)) << "the next one made";
    editor.controller.toggle_caret(7);
    EXPECT_EQ(editor.primary(), Selection::caret(3)) << "the one before, the last having gone";
    editor.controller.toggle_caret(3);
    EXPECT_EQ(editor.primary(), Selection::caret(1));
    editor.controller.toggle_caret(1);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1)})) << "the only one is not removed";
}

TEST(EditControllerSelect, ToggleCaretGoesBackThroughTheOrderTheCursorsWereMadeIn) {
    Editor editor("abcdefghijklmnop", {Selection::caret(8)});
    editor.controller.add_caret(2);
    editor.controller.add_caret(14);
    editor.controller.move(Motion::right);
    editor.controller.move(Motion::right);
    EXPECT_EQ(editor.selections(),
              (Carets{Selection::caret(4), Selection::caret(10), Selection::caret(16)}));
    editor.controller.toggle_caret(16);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(4), Selection::caret(10)}));
    EXPECT_EQ(editor.primary(), Selection::caret(4))
        << "made before 16, and 4 is where it moved to";
}

TEST(EditControllerSelect, ToggleCaretGoesBackThroughTheOrderAfterTextIsTyped) {
    Editor editor("abcdefghijklmnop", {Selection::caret(8)});
    editor.controller.add_caret(2);
    editor.controller.add_caret(14);
    editor.controller.type("xy");
    editor.controller.toggle_caret(20);
    EXPECT_EQ(editor.selections().size(), 2u);
    EXPECT_EQ(editor.primary(), Selection::caret(4)) << "the one made second";
}

TEST(EditControllerSelect, CursorsThatMeetByAMovementLeaveTheOneMadeBeforeTheMergedOnePrimary) {
    Editor editor("abcdef\nabcdef\nabcdef", {Selection::caret(1)});
    editor.controller.add_caret(9);
    editor.controller.add_caret(3);
    ASSERT_EQ(editor.primary(), Selection::caret(3));
    editor.controller.move(Motion::line_start);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(0), Selection::caret(7)}));
    EXPECT_EQ(editor.primary(), Selection::caret(7))
        << "not the one that the added one merged into";
}

TEST(EditControllerSelect, ASelectionOfWordsThatMergesAnotherDoesNotKeepTheWordItStartedWith) {
    Editor editor("one two three", {Selection::caret(7)});
    editor.controller.add_caret(1);
    editor.controller.move_word_to(1);
    ASSERT_EQ(editor.primary(), (Selection{0, 3}));
    ASSERT_EQ(editor.controller.selection_unit(), SelectionUnit::words);
    editor.controller.extend_words_to(5, true);
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 7}}));
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::characters);
}

TEST(EditControllerSelect, ASelectionOfWordsThatMergesNothingKeepsTheWordItStartedWith) {
    Editor editor("one two three", {Selection::caret(12)});
    editor.controller.add_caret(1);
    editor.controller.move_word_to(1);
    editor.controller.extend_words_to(5, true);
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 7}, Selection::caret(12)}));
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::words);
}

TEST(EditControllerSelect, MoveWordToTakesAWordWithThePrimaryAndExtendsByWords) {
    Editor editor("one two three four", {Selection::caret(1)});
    editor.controller.add_caret(9);
    editor.controller.move_word_to(9);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection{8, 13}}));
    editor.controller.move_word_to(16);
    EXPECT_EQ(editor.primary(), (Selection{8, 18}));
    editor.controller.move_word_to(5);
    EXPECT_EQ(editor.primary(), (Selection{13, 4})) << "the word it started with stays";
    editor.controller.move_word_to(14);
    EXPECT_EQ(editor.primary(), (Selection{8, 14})) << "not inside a word, so to that place";
    EXPECT_EQ(editor.selections().size(), 2u);
}

TEST(EditControllerSelect, MoveWordToExtendsFromTheWordOfASelectionAfterAnotherIsRemoved) {
    Editor editor("one two three four", {Selection::caret(1)});
    editor.controller.add_caret(9);
    editor.controller.move_word_to(9);
    editor.controller.add_caret(16);
    editor.controller.toggle_caret(16);
    editor.controller.move_word_to(5);
    EXPECT_EQ(editor.primary(), (Selection{13, 4}));
}

TEST(EditControllerSelect, MoveWordToExtendsFromTheAnchorOnceACaretHasMergedIn) {
    Editor editor("one two three four", {Selection::caret(9)});
    editor.controller.select_word_at(9);
    editor.controller.add_caret(10);
    editor.controller.move_word_to(5);
    EXPECT_EQ(editor.primary(), (Selection{8, 4}));
}

TEST(EditControllerSelect, MoveWordToExtendsFromTheLineThatADragStartedWith) {
    Editor editor("aa bb\ncc dd\nee ff", {Selection::caret(1)});
    editor.controller.add_caret(7);
    editor.controller.move_line_to(7);
    editor.controller.extend_lines_to(13, 12, 17, true);
    ASSERT_EQ(editor.primary(), (Selection{6, 17}));
    editor.controller.add_caret(3);
    editor.controller.toggle_caret(3);
    editor.controller.move_word_to(4);
    EXPECT_EQ(editor.primary(), (Selection{12, 3}));
}

TEST(EditControllerSelect, MoveWordToWithinASelectedLineEndsOnTheLineOfThePlace) {
    Editor editor("aa bb\ncc dd\nee", {Selection::caret(0)});
    editor.controller.select_line_at(7);
    editor.controller.move_word_to(9);
    EXPECT_EQ(editor.primary(), (Selection{12, 6}));
}

TEST(EditControllerSelect, ASelectionIsMadeOfWhatSelectedItWhileItStays) {
    Editor editor("aa bb\ncc dd\nee", {Selection::caret(1)});
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::characters);
    editor.controller.select_word_at(1);
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::words);
    editor.controller.extend_words_to(4);
    EXPECT_EQ(editor.primary(), (Selection{0, 5}));
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::words);
    editor.controller.extend_lines_to(7, 6, 12);
    EXPECT_EQ(editor.primary(), (Selection{0, 12}));
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::words)
        << "extending by lines does not change what it was made of";
    editor.controller.set_caret(4, true);
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::characters);
    editor.controller.select_line_at(7);
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::lines);
    editor.controller.set_caret(1);
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::characters);
}

TEST(EditControllerSelect, ACaretPlacedWhereOneOfWordsIsIsOneOfCharacters) {
    Editor editor("aa\n\nbb", {Selection::caret(0)});
    editor.controller.select_word_at(3);
    ASSERT_EQ(editor.primary(), Selection::caret(3));
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::words);
    editor.controller.set_caret(3);
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::characters);
}

TEST(EditControllerSelect, ExtendWordsToDropsTheOthersUnlessKept) {
    Editor editor("one two three", {Selection::caret(1)});
    editor.controller.add_caret(5);
    editor.controller.extend_words_to(10, true);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection{5, 13}}));
    editor.controller.extend_words_to(10);
    EXPECT_EQ(editor.selections(), (Carets{Selection{5, 13}}));
}

TEST(EditControllerSelect, SelectAllIsOfCharactersAlsoWhereAWordWasAllOfIt) {
    Editor editor("word", {Selection::caret(0)});
    editor.controller.select_word_at(1);
    ASSERT_EQ(editor.controller.selection_unit(), SelectionUnit::words);
    editor.controller.select_all();
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::characters);
}

TEST(EditControllerSelect, AMovementKeepsTheLineASelectionStartedWith) {
    Editor editor("ab\ncd\nef", {Selection::caret(0)});
    editor.controller.select_line_at(4);
    ASSERT_EQ(editor.primary(), (Selection{3, 6}));
    editor.controller.move(Motion::up, true);
    EXPECT_EQ(editor.primary(), (Selection{6, 3})) << "reversed, the line still selected";
    editor.controller.move(Motion::up, true);
    EXPECT_EQ(editor.primary(), (Selection{6, 0}));
    editor.controller.move(Motion::down, true);
    EXPECT_EQ(editor.primary(), (Selection{6, 3}));
    editor.controller.move(Motion::down, true);
    EXPECT_EQ(editor.primary(), (Selection{3, 6}));
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::lines);
}

TEST(EditControllerSelect, EverySelectionKeepsItsOwnWordUnderAMovement) {
    Editor editor("one two three four", {Selection::caret(0)});
    editor.controller.select_word_at(5);
    editor.controller.add_caret(15);
    editor.controller.move_word_to(15);
    editor.controller.move(Motion::line_start, true);
    EXPECT_EQ(editor.selections(), (Carets{Selection{18, 0}})) << "merged into one";

    editor.controller.select_word_at(5);
    editor.controller.add_caret(15);
    editor.controller.move_word_to(15);
    editor.controller.move(Motion::left, true);
    editor.controller.move(Motion::left, true);
    editor.controller.move(Motion::left, true);
    editor.controller.move(Motion::left, true);
    EXPECT_EQ(editor.selections(), (Carets{Selection{7, 3}, Selection{18, 14}}));
}

TEST(EditControllerSelect, AMovementByWordsOrWithoutExtendingEndsTheUnit) {
    Editor editor("one two", {Selection::caret(0)});
    editor.controller.select_word_at(5);
    editor.controller.move(Motion::word_right, true);
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::characters)
        << "also when nothing moves";
    editor.controller.select_word_at(5);
    editor.controller.move(Motion::line_end, true);
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::words)
        << "a movement that goes nowhere keeps it";

    Editor empty("a\n\nb", {Selection::caret(0)});
    empty.controller.select_word_at(2);
    empty.controller.move(Motion::line_start);
    EXPECT_EQ(empty.controller.selection_unit(), SelectionUnit::characters);
}

TEST(EditControllerSelect, ExtendingLinesCanKeepTheOtherSelections) {
    Editor editor("ab\ncd\nef\ngh", {Selection::caret(1)});
    editor.controller.add_caret(4);
    editor.controller.move_line_to(4);
    editor.controller.extend_lines_to(7, 6, 9, true);
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection{3, 9}}));
    EXPECT_EQ(editor.primary(), (Selection{3, 9}));
    editor.controller.extend_lines_to(7, 6, 9);
    EXPECT_EQ(editor.selections(), (Carets{Selection{3, 9}}));
}

TEST(EditControllerSelect, SelectRangesReplacesTheSelectionsAndPicksThePrimary) {
    Editor editor("abc\ndef\nghi", {Selection::caret(1)});
    EXPECT_TRUE(
        editor.controller.select_ranges({Selection{0, 2}, Selection{5, 7}, Selection{9, 11}}, 1)
            .changed_anything());
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 2}, Selection{5, 7}, Selection{9, 11}}));
    EXPECT_EQ(editor.primary(), (Selection{5, 7}));
    EXPECT_FALSE(
        editor.controller.select_ranges({Selection{0, 2}, Selection{5, 7}, Selection{9, 11}}, 1)
            .changed_anything());
}

TEST(EditControllerSelect, SelectRangesMovesOffsetsToCharacterBoundariesAndMergesOverlaps) {
    Editor editor(std::string("a") + eacute + "bc", {Selection::caret(0)});
    editor.controller.select_ranges({Selection{0, 2}});
    EXPECT_EQ(editor.primary(), (Selection{0, 1})) << "offset 2 is inside the two-byte letter";
    editor.controller.select_ranges({Selection{0, 3}, Selection{2, 4}});
    EXPECT_EQ(editor.selections().size(), 1u);
}

TEST(EditControllerSelect, KeepPrimarySelectionDropsTheOthers) {
    Editor editor("abcdef", {Selection::caret(1), Selection{3, 5}});
    editor.controller.add_caret(0);
    EXPECT_EQ(editor.selections().size(), 3u);
    editor.controller.keep_primary_selection();
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(0)}));
    EXPECT_FALSE(editor.controller.keep_primary_selection().changed_anything());
}

TEST(EditControllerSelect, SelectWordAtSelectsARunOfTheSameKind) {
    Editor editor("foo bar_baz  +-");
    editor.controller.select_word_at(5);
    EXPECT_EQ(editor.primary(), (Selection{4, 11}));
    editor.controller.select_word_at(12);
    EXPECT_EQ(editor.primary(), (Selection{11, 13}));
    editor.controller.select_word_at(14);
    EXPECT_EQ(editor.primary(), (Selection{13, 15}));
}

TEST(EditControllerSelect, SelectWordAtTheEndOfAWordSelectsThatWord) {
    Editor editor("one two, (x)");
    editor.controller.select_word_at(3);
    EXPECT_EQ(editor.primary(), (Selection{0, 3}));
    editor.controller.select_word_at(7);
    EXPECT_EQ(editor.primary(), (Selection{4, 7}));
    editor.controller.select_word_at(8);
    EXPECT_EQ(editor.primary(), (Selection{8, 9})) << "punctuation does not take the gap after it";
    editor.controller.select_word_at(12);
    EXPECT_EQ(editor.primary(), Selection::caret(12)) << "nothing after the punctuation";
}

// What VS Code selects at every place of random lines (scripts/generate-word-cases.mjs).
TEST(EditControllerSelect, SelectWordAtSelectsWhatVsCodeDoes) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/word_cases.json");
    ASSERT_TRUE(file.is_open());
    const auto recorded = nlohmann::json::parse(file);
    ASSERT_GT(recorded["cases"].size(), 1000u);
    for (const auto& example : recorded["cases"]) {
        // The line is between two others, which no word reaches into.
        const std::string line = example["line"].get<std::string>();
        Editor editor("ab\n" + line + "\ncd");
        const Text& text = editor.document.text();
        // VS Code counts the columns in UTF-16 units.
        const auto offset = [&text](std::size_t column) {
            std::size_t result = text.line_start(1);
            const std::size_t wanted = text.utf16_offset(result) + column - 1;
            while (text.utf16_offset(result) < wanted) {
                do {
                    ++result;
                } while (!text.is_char_boundary(result));
            }
            return result;
        };
        for (const auto& word : example["words"]) {
            editor.controller.select_word_at(offset(word[0].get<std::size_t>()));
            const Selection expected{offset(word[1].get<std::size_t>()),
                                     offset(word[2].get<std::size_t>())};
            ASSERT_EQ(editor.primary(), expected) << example.dump() << " at " << word[0];
        }
    }
}

namespace {

// The spans that the recorded tokens make, in the line they are of.
std::vector<HighlightSpan> spans_of(const nlohmann::json& tokens) {
    std::vector<HighlightSpan> spans;
    for (const auto& token : tokens) {
        const std::string kind = token[2];
        spans.push_back({token[0].get<std::size_t>(), token[1].get<std::size_t>(),
                         kind == "string"   ? "string.quoted.double"
                         : kind == "escape" ? "constant.character.escape"
                                            : "keyword.other"});
    }
    return spans;
}

} // namespace

// What a double click selects in VS Code just inside brackets and quotes, and elsewhere
// (scripts/generate-block-selection-cases.mjs).
TEST(EditControllerSelect, ADoubleClickSelectsWhatVsCodeDoesBesideBracketsAndQuotes) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/block_selection_cases.json");
    ASSERT_TRUE(file.is_open());
    const auto recorded = nlohmann::json::parse(file);
    ASSERT_GT(recorded["cases"].size(), 500u);
    std::size_t blocks = 0;
    for (const auto& example : recorded["cases"]) {
        const auto lines = example["lines"].get<std::vector<std::string>>();
        std::string content = lines.front();
        for (std::size_t line = 1; line < lines.size(); ++line) {
            content += "\n" + lines[line];
        }
        Editor editor(content);
        fixtures::LineSpans highlighter;
        for (std::size_t line = 0; line < lines.size(); ++line) {
            highlighter.lines[line] = spans_of(example["spans"][line]);
        }
        const Text& text = editor.document.text();
        // VS Code counts the columns in UTF-16 units.
        const auto offset = [&text](std::size_t line, std::size_t column) {
            std::size_t result = text.line_start(line - 1);
            const std::size_t wanted = text.utf16_offset(result) + column - 1;
            while (text.utf16_offset(result) < wanted) {
                do {
                    ++result;
                } while (!text.is_char_boundary(result));
            }
            return result;
        };
        for (const auto& click : example["clicks"]) {
            const std::size_t line = click["line"];
            const std::size_t at = offset(line, click["column"]);
            const auto block = editor.controller.block_at(at, &highlighter);
            if (block) {
                editor.controller.select_block(*block);
                ++blocks;
            } else {
                editor.controller.select_word_at(at);
            }
            const auto& s = click["selection"];
            const Selection expected{offset(s[0], s[1]), offset(s[2], s[3])};
            ASSERT_EQ(editor.primary(), expected) << example.dump() << " at " << click.dump();
        }
    }
    EXPECT_GT(blocks, 500u) << "the cases hold blocks of brackets and strings";
}

// Where Go to Bracket takes a caret in VS Code, with the brackets of strings left out
// (scripts/generate-bracket-cases.mjs).
TEST(EditControllerSelect, GoToBracketTakesTheCaretWhereVsCodeDoes) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/bracket_cases.json");
    ASSERT_TRUE(file.is_open());
    const auto recorded = nlohmann::json::parse(file);
    ASSERT_GT(recorded["cases"].size(), 300u);
    std::size_t moved = 0;
    for (const auto& example : recorded["cases"]) {
        const auto lines = example["lines"].get<std::vector<std::string>>();
        std::string content = lines.front();
        for (std::size_t line = 1; line < lines.size(); ++line) {
            content += "\n" + lines[line];
        }
        Editor editor(content);
        fixtures::LineSpans highlighter;
        for (std::size_t line = 0; line < lines.size(); ++line) {
            highlighter.lines[line] = spans_of(example["spans"][line]);
        }
        const Text& text = editor.document.text();
        // VS Code counts the columns in UTF-16 units.
        const auto offset = [&text](std::size_t line, std::size_t column) {
            std::size_t result = text.line_start(line - 1);
            const std::size_t wanted = text.utf16_offset(result) + column - 1;
            while (text.utf16_offset(result) < wanted) {
                do {
                    ++result;
                } while (!text.is_char_boundary(result));
            }
            return result;
        };
        for (const auto& jump : example["jumps"]) {
            const std::size_t from = offset(jump[0], jump[1]);
            ASSERT_TRUE(editor.document.set_selections(SelectionSet::from({Selection::caret(from)}))
                            .has_value());
            editor.controller.jump_to_bracket(&highlighter);
            moved += editor.primary() != Selection::caret(from) ? 1 : 0;
            ASSERT_EQ(editor.primary(), Selection::caret(offset(jump[2], jump[3])))
                << example.dump() << " from " << jump.dump();
        }
    }
    EXPECT_GT(moved, 3000u);
}

TEST(EditControllerSelect, BlockAtIsTheContentOfTheBracketsThatTheOffsetIsInsideOf) {
    Editor editor("f(alpha, [b]) {}");
    EXPECT_EQ(editor.controller.block_at(2, nullptr), (std::optional<Selection>{Selection{2, 12}}))
        << "after the opening one";
    EXPECT_EQ(editor.controller.block_at(12, nullptr), (std::optional<Selection>{Selection{2, 12}}))
        << "before the closing one";
    EXPECT_EQ(editor.controller.block_at(10, nullptr),
              (std::optional<Selection>{Selection{10, 11}}))
        << "the innermost, after its opening bracket";
    EXPECT_EQ(editor.controller.block_at(15, nullptr),
              (std::optional<Selection>{Selection{15, 15}}))
        << "none inside empty ones";
    EXPECT_EQ(editor.controller.block_at(4, nullptr), std::nullopt) << "inside a word";
    EXPECT_EQ(editor.controller.block_at(0, nullptr), std::nullopt);
    EXPECT_EQ(editor.controller.block_at(13, nullptr), std::nullopt) << "after a closing bracket";
    Editor open_only("f(alpha");
    EXPECT_EQ(open_only.controller.block_at(2, nullptr), std::nullopt) << "the bracket has no pair";
}

TEST(EditControllerSelect, BlockAtIsTheTextOfTheStringThatTheSpansShow) {
    Editor editor(R"(x = "a\nb" + 'c';)");
    fixtures::LineSpans spans;
    spans.lines[0] = {{0, 4, "keyword.other"},
                      {4, 6, "string.quoted.double"},
                      {6, 8, "constant.character.escape"},
                      {8, 10, "string.quoted.double"},
                      {10, 13, "keyword.other"},
                      {13, 16, "string.quoted.single"}};
    EXPECT_EQ(editor.controller.block_at(5, &spans), (std::optional<Selection>{Selection{5, 9}}))
        << "just inside the opening quote, over an escape sequence";
    EXPECT_EQ(editor.controller.block_at(9, &spans), (std::optional<Selection>{Selection{5, 9}}))
        << "just inside the closing quote";
    EXPECT_EQ(editor.controller.block_at(7, &spans), std::nullopt) << "in the middle";
    EXPECT_EQ(editor.controller.block_at(4, &spans), std::nullopt) << "before the opening quote";
    EXPECT_EQ(editor.controller.block_at(5, nullptr), std::nullopt) << "without a highlighter";
    EXPECT_EQ(editor.controller.block_at(14, &spans),
              (std::optional<Selection>{Selection{14, 15}}));
}

TEST(EditControllerSelect, SelectBlockStartsAtTheStartOfTheBlockAndDragsByWordsFromThere) {
    Editor editor("f(alpha beta) gamma");
    editor.controller.select_block({2, 12});
    EXPECT_EQ(editor.primary(), (Selection{2, 12}));
    EXPECT_EQ(editor.controller.selection_unit(), SelectionUnit::characters);
    editor.controller.extend_words_to(15);
    EXPECT_EQ(editor.primary(), (Selection{2, 19})) << "to the end of the word dragged to";
    editor.controller.extend_words_to(0);
    EXPECT_EQ(editor.primary(), (Selection{2, 0})) << "before it, from where it started";
}

// What VS Code's word movements do on random lines (scripts/generate-word-motion-cases.mjs).
TEST(EditControllerMove, ByWordsMovesAsVsCodeDoes) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/word_motion_cases.json");
    ASSERT_TRUE(file.is_open());
    const auto recorded = nlohmann::json::parse(file);
    ASSERT_GT(recorded["cases"].size(), 500u);
    for (const auto& example : recorded["cases"]) {
        const auto lines = example["lines"].get<std::vector<std::string>>();
        std::string content = lines.front();
        for (std::size_t line = 1; line < lines.size(); ++line) {
            content += "\n" + lines[line];
        }
        Editor editor(content);
        const Text& text = editor.document.text();
        // VS Code counts the columns in UTF-16 units.
        const auto offset = [&text](const nlohmann::json& line, const nlohmann::json& column) {
            std::size_t result = text.line_start(line.get<std::size_t>() - 1);
            const std::size_t wanted = text.utf16_offset(result) + column.get<std::size_t>() - 1;
            while (text.utf16_offset(result) < wanted) {
                do {
                    ++result;
                } while (!text.is_char_boundary(result));
            }
            return result;
        };
        const auto selections = [&offset](const nlohmann::json& recorded_selections) {
            std::vector<Selection> result;
            for (const auto& selection : recorded_selections) {
                result.push_back(
                    {offset(selection[0], selection[1]), offset(selection[2], selection[3])});
            }
            std::ranges::sort(result, {}, &Selection::start);
            return result;
        };
        for (const auto& step : example["steps"]) {
            const std::string command = step["command"];
            editor.controller.select_ranges(selections(step["before"]));
            editor.controller.move(command.find("Left") != std::string::npos ? Motion::word_left
                                                                             : Motion::word_right,
                                   command.ends_with("Select"));
            ASSERT_EQ(editor.selections(), selections(step["after"]))
                << example["lines"].dump() << " " << step.dump();
        }
    }
}

TEST(EditControllerMove, ByWordsGoesOnToTheNeighbouringLine) {
    Editor editor("alpha\n\n  beta", {Selection::caret(9)});
    editor.controller.move(Motion::word_left);
    EXPECT_EQ(editor.primary(), Selection::caret(7)) << "the start of the empty line before";
    editor.controller.move(Motion::word_left);
    EXPECT_EQ(editor.primary(), Selection::caret(6));
    editor.controller.move(Motion::word_left);
    EXPECT_EQ(editor.primary(), Selection::caret(0));
    editor.controller.set_caret(5);
    editor.controller.move(Motion::word_right);
    EXPECT_EQ(editor.primary(), Selection::caret(6));
    editor.controller.move(Motion::word_right);
    EXPECT_EQ(editor.primary(), Selection::caret(13));
}

TEST(EditControllerSelect, SelectWordAtDoesNotCrossLines) {
    Editor editor("ab\ncd");
    editor.controller.select_word_at(2);
    EXPECT_EQ(editor.primary(), (Selection{0, 2}));
    editor.controller.select_word_at(3);
    EXPECT_EQ(editor.primary(), (Selection{3, 5}));
}

TEST(EditControllerSelect, SelectLineAtIncludesTheLineBreak) {
    Editor editor("ab\ncd\nef");
    editor.controller.select_line_at(4);
    EXPECT_EQ(editor.primary(), (Selection{3, 6}));
    editor.controller.select_line_at(7);
    EXPECT_EQ(editor.primary(), (Selection{6, 8}));
}

TEST(EditControllerSelect, SelectedTextJoinsSelectionsWithLineBreaks) {
    Editor editor("abc def ghi", {Selection{0, 3}, Selection{8, 11}});
    EXPECT_EQ(editor.controller.selected_text(), "abc\nghi");
    Editor carets("abc", {Selection::caret(1)});
    EXPECT_EQ(carets.controller.selected_text(), "");
}

TEST(EditControllerHistory, UndoAndRedoReturnTheChangeAndRestoreSelections) {
    Editor editor("hello", {Selection{1, 3}});
    editor.controller.type("X");
    ASSERT_EQ(editor.primary(), Selection::caret(2));

    const EditOutcome undone = editor.controller.undo();
    EXPECT_EQ(editor.text(), "hello");
    ASSERT_TRUE(undone.change.has_value());
    EXPECT_EQ(undone.change->cause, ChangeCause::undo);
    EXPECT_TRUE(undone.selections_changed);
    EXPECT_EQ(editor.primary(), (Selection{1, 3}));

    const EditOutcome redone = editor.controller.redo();
    EXPECT_EQ(editor.text(), "hXlo");
    EXPECT_EQ(redone.change->cause, ChangeCause::redo);
}

TEST(EditControllerHistory, UndoWithNothingToUndoChangesNothing) {
    Editor editor("abc");
    EXPECT_FALSE(editor.controller.undo().changed_anything());
    EXPECT_FALSE(editor.controller.redo().changed_anything());
}

TEST(EditControllerHistory, TypingAfterUndoDoesNotJoinTheUndoneStep) {
    Editor editor("");
    editor.controller.type("a");
    editor.controller.undo();
    editor.controller.type("b");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "");
    EXPECT_FALSE(editor.document.can_undo());
}

TEST(EditControllerSelect, SelectMakesTheRangeTheOnlySelection) {
    Editor editor("abcdef", {Selection::caret(1), Selection{3, 5}});
    const EditOutcome outcome = editor.controller.select({2, 4});
    EXPECT_TRUE(outcome.selections_changed);
    EXPECT_FALSE(outcome.change.has_value());
    EXPECT_EQ(editor.selections(), (Carets{Selection{2, 4}}));
    EXPECT_FALSE(editor.controller.select({2, 4}).changed_anything());

    editor.controller.select({5, 1});
    EXPECT_EQ(editor.primary(), (Selection{5, 1}));
}

TEST(EditControllerSelect, SelectClampsToTheTextAndToCharacterBoundaries) {
    const std::string text = std::string("a") + eacute + "b";
    Editor editor(text);
    editor.controller.select({2, 100});
    EXPECT_EQ(editor.primary(), (Selection{1, 4}));
}

TEST(EditControllerSelect, SelectForgetsTheColumnVerticalMovementReturnsTo) {
    Editor editor("abcdef\nab\nabcdef", {Selection::caret(5)});
    editor.controller.move(Motion::down);
    editor.controller.select({0, 0});
    editor.controller.move(Motion::down);
    editor.controller.move(Motion::down);
    EXPECT_EQ(editor.primary(), Selection::caret(10));
}

TEST(EditControllerReplaceRanges, AppliesAllEditsAsOneUndoStep) {
    Editor editor("one two one", {Selection::caret(11)});
    const EditOutcome outcome = editor.controller.replace_ranges({{0, 3, "1"}, {8, 11, "111"}});
    EXPECT_EQ(editor.text(), "1 two 111");
    ASSERT_TRUE(outcome.change.has_value());
    EXPECT_EQ(editor.primary(), Selection::caret(9));

    editor.controller.undo();
    EXPECT_EQ(editor.text(), "one two one");
    EXPECT_FALSE(editor.document.can_undo());
}

TEST(EditControllerReplaceRanges, TheGivenSelectionReplacesTheOthers) {
    Editor editor("ab", {Selection::caret(0)});
    editor.controller.replace_ranges({{0, 1, "xyz"}}, Selection{1, 3});
    EXPECT_EQ(editor.text(), "xyzb");
    EXPECT_EQ(editor.selections(), (Carets{Selection{1, 3}}));
}

TEST(EditControllerReplaceRanges, DoesNotJoinTypingBeforeOrAfter) {
    Editor editor("");
    editor.controller.type("a");
    editor.controller.replace_ranges({{0, 1, "b"}});
    editor.controller.type("c");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "b");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a");
}

TEST(EditControllerReplaceRanges, NothingToReplaceChangesNothing) {
    Editor editor("abc");
    EXPECT_FALSE(editor.controller.replace_ranges({}).changed_anything());
}

TEST(EditControllerReplaceRanges, InvalidEditsChangeNothing) {
    Editor editor("abc");
    EXPECT_FALSE(editor.controller.replace_ranges({{2, 9, "x"}}).changed_anything());
    EXPECT_EQ(editor.text(), "abc");
}

TEST(EditControllerClipboard, CopiedTextOfASelectionIsTheSelection) {
    Editor editor("hello world", {Selection{6, 11}});
    const CopiedText copied = editor.controller.copied_text();
    EXPECT_EQ(copied.text, "world");
    EXPECT_FALSE(copied.whole_line);
}

TEST(EditControllerClipboard, CopiedTextOfALoneCaretIsItsLineWithABreak) {
    Editor editor("one\ntwo\nthree", {Selection::caret(5)});
    const CopiedText copied = editor.controller.copied_text();
    EXPECT_EQ(copied.text, "two\n");
    EXPECT_TRUE(copied.whole_line);
}

TEST(EditControllerClipboard, TheLastLineWithoutABreakStillGetsOne) {
    Editor editor("one\ntwo\nthree", {Selection::caret(10)});
    EXPECT_EQ(editor.controller.copied_text().text, "three\n");
}

TEST(EditControllerClipboard, AnEmptyLineAndAnEmptyDocumentCopyALineBreak) {
    Editor empty_line("a\n\nb", {Selection::caret(2)});
    EXPECT_EQ(empty_line.controller.copied_text().text, "\n");
    EXPECT_TRUE(empty_line.controller.copied_text().whole_line);
    Editor empty("", {Selection::caret(0)});
    EXPECT_EQ(empty.controller.copied_text().text, "\n");
}

TEST(EditControllerClipboard, ASingleLineDocumentCopiesItsLine) {
    Editor editor("abc", {Selection::caret(1)});
    EXPECT_EQ(editor.controller.copied_text().text, "abc\n");
}

TEST(EditControllerClipboard, LinesAreCopiedByByteNotByCharacterCount) {
    const std::string text = std::string("a\n") + eacute + astral + "\nb";
    Editor editor(text, {Selection::caret(4)});
    EXPECT_EQ(editor.controller.copied_text().text, std::string(eacute) + astral + "\n");
}

TEST(EditControllerClipboard, SeveralCaretsCopyTheirLinesOnePiecePerLine) {
    Editor editor("one\ntwo\nthree", {Selection::caret(1), Selection::caret(10)});
    const CopiedText copied = editor.controller.copied_text();
    EXPECT_EQ(copied.pieces, (std::vector<std::string>{"one\n", "three\n"}));
    EXPECT_EQ(copied.text, "one\n\nthree\n");
    EXPECT_FALSE(copied.whole_line);
}

TEST(EditControllerClipboard, CaretsOnOneLineCopyItOnce) {
    Editor editor("one\ntwo", {Selection::caret(0), Selection::caret(1), Selection::caret(3)});
    const CopiedText copied = editor.controller.copied_text();
    EXPECT_EQ(copied.text, "one\n");
    EXPECT_TRUE(copied.pieces.empty());
    EXPECT_FALSE(copied.whole_line);
}

TEST(EditControllerClipboard, SelectionsCopyTheirTextInDocumentOrder) {
    Editor editor("one two three", {Selection{8, 13}, Selection{0, 3}});
    const CopiedText copied = editor.controller.copied_text();
    EXPECT_EQ(copied.pieces, (std::vector<std::string>{"one", "three"}));
    EXPECT_EQ(copied.text, "one\nthree");
}

TEST(EditControllerClipboard, ACaretBesideASelectionCopiesItsLine) {
    Editor editor("one\ntwo\nthree", {Selection::caret(1), Selection{5, 7}});
    const CopiedText copied = editor.controller.copied_text();
    EXPECT_EQ(copied.pieces, (std::vector<std::string>{"one\n", "wo"}));
    EXPECT_FALSE(copied.whole_line);
}

TEST(EditControllerClipboard, ACaretOnTheLineWhereASelectionStartsAddsNothing) {
    Editor editor("one two\nthree", {Selection{0, 3}, Selection::caret(5)});
    const CopiedText copied = editor.controller.copied_text();
    EXPECT_EQ(copied.text, "one");
    EXPECT_TRUE(copied.pieces.empty());
}

TEST(EditControllerClipboard, SeveralCaretsCopyMultiByteLines) {
    const std::string text = std::string(eacute) + astral + "\nb\n" + astral;
    Editor editor(text, {Selection::caret(2), Selection::caret(9)});
    const CopiedText copied = editor.controller.copied_text();
    EXPECT_EQ(copied.pieces, (std::vector<std::string>{std::string(eacute) + astral + "\n",
                                                       std::string(astral) + "\n"}));
}

TEST(EditControllerClipboard, DeletingTheCaretLineRemovesItAndItsBreak) {
    Editor editor("one\ntwo\nthree", {Selection::caret(5)});
    const EditOutcome outcome = editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "one\nthree");
    EXPECT_EQ(editor.primary(), Selection::caret(4));
    ASSERT_TRUE(outcome.change.has_value());
    EXPECT_TRUE(outcome.selections_changed);
}

TEST(EditControllerClipboard, DeletingTheFirstLine) {
    Editor editor("one\ntwo\nthree", {Selection::caret(1)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "two\nthree");
    EXPECT_EQ(editor.primary(), Selection::caret(0));
}

TEST(EditControllerClipboard, DeletingTheLastLineRemovesTheBreakBeforeIt) {
    Editor editor("one\ntwo\nthree", {Selection::caret(10)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "one\ntwo");
    EXPECT_EQ(editor.primary(), Selection::caret(7));
}

TEST(EditControllerClipboard, DeletingTheEmptyLineAfterATrailingBreak) {
    Editor editor("a\n", {Selection::caret(2)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "a");
    EXPECT_EQ(editor.primary(), Selection::caret(1));
}

TEST(EditControllerClipboard, DeletingTheOnlyLineEmptiesTheDocument) {
    Editor editor("abc", {Selection::caret(1)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "");
    EXPECT_EQ(editor.primary(), Selection::caret(0));
    EXPECT_FALSE(editor.controller.delete_cut().changed_anything());
}

TEST(EditControllerClipboard, DeletingALineOfMultiByteText) {
    const std::string text = std::string(eacute) + "\n" + astral + "\nb";
    Editor editor(text, {Selection::caret(3)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), std::string(eacute) + "\nb");
}

TEST(EditControllerClipboard, CuttingASelectionDeletesIt) {
    Editor editor("hello world", {Selection{5, 11}});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "hello");
    EXPECT_EQ(editor.primary(), Selection::caret(5));
}

TEST(EditControllerClipboard, CuttingSeveralCaretsDeletesTheirLines) {
    Editor editor("a\nb\nc\nd\ne", {Selection::caret(0), Selection::caret(4), Selection::caret(8)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "b\nd");
    EXPECT_EQ(editor.selections(),
              (Carets{Selection::caret(0), Selection::caret(2), Selection::caret(3)}));
}

TEST(EditControllerClipboard, CutsOfTheLastTwoLinesLeaveTheBreakBeforeThemGoneOnce) {
    Editor editor("a\nb\nc", {Selection::caret(2), Selection::caret(4)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "a\n");
    EXPECT_EQ(editor.primary(), Selection::caret(2));
}

TEST(EditControllerClipboard, CaretsOnOneLineCutItOnce) {
    Editor editor("one\ntwo\nthree", {Selection::caret(4), Selection::caret(6)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "one\nthree");
    EXPECT_EQ(editor.primary(), Selection::caret(4));
}

TEST(EditControllerClipboard, CaretsOnTheLastLineCutItOnce) {
    Editor editor("one\ntwo", {Selection::caret(4), Selection::caret(6)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "one");
}

TEST(EditControllerClipboard, ASelectionAndACaretLineBothGo) {
    Editor editor("one\ntwo\nthree\nfour", {Selection{1, 3}, Selection::caret(9)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "o\ntwo\nfour");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection::caret(6)}));
}

TEST(EditControllerClipboard, OverlappingRangesAreDeletedAsOne) {
    Editor editor("one\ntwo\nthree\nfour", {Selection{2, 9}, Selection::caret(6)});
    editor.controller.delete_cut();
    EXPECT_EQ(editor.text(), "onhree\nfour");
    EXPECT_EQ(editor.primary(), Selection::caret(2));
}

TEST(EditControllerClipboard, CuttingEverythingCopiedIsOneUndoStep) {
    Editor editor("a\nb\nc\nd", {Selection::caret(0), Selection{4, 5}, Selection::caret(6)});
    editor.controller.delete_cut();
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a\nb\nc\nd");
    EXPECT_FALSE(editor.document.can_undo());
}

TEST(EditControllerClipboard, CuttingNothingChangesNothing) {
    Editor editor("", {Selection::caret(0)});
    EXPECT_FALSE(editor.controller.delete_cut().changed_anything());
}

TEST(EditControllerClipboard, DeletingALineIsOneUndoStep) {
    Editor editor("one\ntwo\nthree", {Selection::caret(5)});
    editor.controller.delete_cut();
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "one\ntwo\nthree");
    EXPECT_FALSE(editor.document.can_undo());
}

TEST(EditControllerClipboard, ALinePastesAboveTheCaretLineAndTheCaretKeepsItsColumn) {
    Editor editor("one\ntwo", {Selection::caret(5)});
    const EditOutcome outcome = editor.controller.paste("new\n", true);
    EXPECT_EQ(editor.text(), "one\nnew\ntwo");
    EXPECT_EQ(editor.primary(), Selection::caret(9));
    ASSERT_TRUE(outcome.change.has_value());
}

TEST(EditControllerClipboard, ALinePastesAboveAtColumnZeroAndOnTheLastLine) {
    Editor start("one\ntwo", {Selection::caret(4)});
    start.controller.paste("new\n", true);
    EXPECT_EQ(start.text(), "one\nnew\ntwo");
    EXPECT_EQ(start.primary(), Selection::caret(8));

    Editor last("one\ntwo", {Selection::caret(7)});
    last.controller.paste("new\n", true);
    EXPECT_EQ(last.text(), "one\nnew\ntwo");
    EXPECT_EQ(last.primary(), Selection::caret(11));
}

TEST(EditControllerClipboard, ALinePastesIntoAnEmptyDocument) {
    Editor editor("", {Selection::caret(0)});
    editor.controller.paste("x\n", true);
    EXPECT_EQ(editor.text(), "x\n");
    EXPECT_EQ(editor.primary(), Selection::caret(2));
}

TEST(EditControllerClipboard, ALinePastesAboveEachCaretLine) {
    Editor editor("a\nb\nc", {Selection::caret(0), Selection::caret(4)});
    editor.controller.paste("x\n", true);
    EXPECT_EQ(editor.text(), "x\na\nb\nx\nc");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(2), Selection::caret(8)}));
}

TEST(EditControllerClipboard, WindowsLineBreaksAreNormalizedBeforeTheCheck) {
    Editor editor("one\ntwo", {Selection::caret(5)});
    editor.controller.paste("new\r\n", true);
    EXPECT_EQ(editor.text(), "one\nnew\ntwo");
}

TEST(EditControllerClipboard, TextThatIsNotExactlyOneLinePastesAtTheCaret) {
    for (const char* text : {"new", "a\nb\n", "a\nb", "\n\n"}) {
        Editor editor("one\ntwo", {Selection::caret(5)});
        editor.controller.paste(text, true);
        std::string expected = "one\nt";
        expected += normalize_line_endings(text);
        expected += "wo";
        EXPECT_EQ(editor.text(), expected) << text;
    }
}

TEST(EditControllerClipboard, ALinePastesAtTheCaretWhenNotMarkedAsALine) {
    Editor editor("one\ntwo", {Selection::caret(5)});
    editor.controller.paste("new\n");
    EXPECT_EQ(editor.text(), "one\nt"
                             "new\n"
                             "wo");
}

TEST(EditControllerClipboard, ALineReplacesASelectionLikeOrdinaryText) {
    Editor selection("one\ntwo", {Selection{4, 7}});
    selection.controller.paste("new\n", true);
    EXPECT_EQ(selection.text(), "one\nnew\n");

    Editor mixed("one\ntwo", {Selection::caret(1), Selection{4, 7}});
    mixed.controller.paste("new\n", true);
    EXPECT_EQ(mixed.text(), "onew\nne\nnew\n");
}

TEST(EditControllerClipboard, APastedLineIsOneUndoStepThatDoesNotJoinTyping) {
    Editor editor("one\ntwo", {Selection::caret(7)});
    editor.controller.type("!");
    editor.controller.paste("new\n", true);
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "one\ntwo!");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "one\ntwo");
}

namespace {

std::optional<Selection> word_in(std::string_view text, std::size_t offset) {
    return word_at(*Text::from_utf8(text), offset);
}

} // namespace

TEST(WordAt, ACaretInsideAWordGivesTheWholeWord) {
    EXPECT_EQ(word_in("foo bar_1 baz", 6), (Selection{4, 9}));
    EXPECT_EQ(word_in("foo bar_1 baz", 4), (Selection{4, 9}));
    EXPECT_EQ(word_in("foo bar_1 baz", 9), (Selection{4, 9}));
}

TEST(WordAt, ACaretBesideAWordOnEitherSideGivesThatWord) {
    EXPECT_EQ(word_in("foo.bar", 3), (Selection{0, 3}));
    EXPECT_EQ(word_in("foo.bar", 4), (Selection{4, 7}));
    EXPECT_EQ(word_in("(foo)", 1), (Selection{1, 4}));
    EXPECT_EQ(word_in("(foo)", 4), (Selection{1, 4}));
}

TEST(WordAt, ACaretNotInOrBesideAWordGivesNothing) {
    EXPECT_EQ(word_in("foo  bar", 4), std::nullopt);
    EXPECT_EQ(word_in("a . b", 3), std::nullopt);
    EXPECT_EQ(word_in("", 0), std::nullopt);
    EXPECT_EQ(word_in("   ", 1), std::nullopt);
    EXPECT_EQ(word_in("\n\n", 1), std::nullopt);
}

TEST(WordAt, TheWordNeverCrossesALineBreak) {
    EXPECT_EQ(word_in("ab\ncd", 2), (Selection{0, 2}));
    EXPECT_EQ(word_in("ab\ncd", 3), (Selection{3, 5}));
    EXPECT_EQ(word_in("ab\n\ncd", 3), std::nullopt);
}

TEST(WordAt, NonAsciiCharactersAreWordCharacters) {
    const std::string text = std::string("x ") + eacute + "t\xE2\x82\xAC y";
    EXPECT_EQ(word_in(text, 4), (Selection{2, 8}));
    // An offset inside a character moves back to its start.
    EXPECT_EQ(word_in(text, 3), (Selection{2, 8}));
}

TEST(WordAt, AnOffsetPastTheEndIsTheEnd) {
    EXPECT_EQ(word_in("foo", 99), (Selection{0, 3}));
}

// Both find a run of one class around a character; they differ only in which character a caret
// at the edge of a word is taken to be on, so they agree wherever the character at the offset is
// a word character.
TEST(WordAt, AgreesWithSelectingAWordByDoubleClickOnAWordCharacter) {
    const std::string text = "foo bar_baz  +-  qux \xC3\xA9\xE2\x82\xAC end\nlast";
    Editor editor(text);
    for (std::size_t offset = 0; offset < text.size(); ++offset) {
        if (!editor.document.text().is_char_boundary(offset) ||
            !is_word_character(static_cast<unsigned char>(text[offset]) < 0x80
                                   ? static_cast<char32_t>(text[offset])
                                   : U'\u00e9')) {
            continue;
        }
        const auto word = word_at(editor.document.text(), offset);
        ASSERT_TRUE(word.has_value()) << offset;
        editor.controller.select_word_at(offset);
        EXPECT_EQ(editor.primary(), *word) << offset;
    }
}

namespace {

Search search_for(std::string pattern, bool match_case = true, bool whole_word = false,
                  bool regex = false) {
    auto search = Search::create({.pattern = std::move(pattern),
                                  .match_case = match_case,
                                  .whole_word = whole_word,
                                  .regex = regex});
    EXPECT_TRUE(search.has_value());
    return *search;
}

Search search_for(const OccurrenceQuery& occurrence) {
    auto search = Search::create(occurrence.query);
    EXPECT_TRUE(search.has_value());
    return *search;
}

} // namespace

TEST(EditControllerOccurrences, ALoneCaretTakesTheWordAtItAsAWholeCaseSensitiveSearch) {
    Editor editor("foo bar", {Selection::caret(5)});
    const auto occurrence = editor.controller.occurrence_query(false, false);
    ASSERT_TRUE(occurrence.has_value());
    EXPECT_EQ(occurrence->query.pattern, "bar");
    EXPECT_TRUE(occurrence->query.whole_word);
    EXPECT_TRUE(occurrence->query.match_case);
    EXPECT_FALSE(occurrence->query.regex);
    EXPECT_EQ(occurrence->first, (Selection{4, 7}));
}

TEST(EditControllerOccurrences, ACaretBetweenWordsHasNothingToSearchFor) {
    Editor editor("foo  bar", {Selection::caret(4)});
    EXPECT_FALSE(editor.controller.occurrence_query(false, false).has_value());
    Editor punctuation("a + b", {Selection::caret(2)});
    EXPECT_FALSE(punctuation.controller.occurrence_query(false, false).has_value());
}

TEST(EditControllerOccurrences, ASelectionSearchesItsTextWithTheGivenOptions) {
    Editor editor("foo Bar baz", {Selection{4, 7}});
    const auto plain = editor.controller.occurrence_query(false, false);
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(plain->query.pattern, "Bar");
    EXPECT_FALSE(plain->query.match_case);
    EXPECT_FALSE(plain->query.whole_word);
    EXPECT_FALSE(plain->first.has_value());

    const auto strict = editor.controller.occurrence_query(true, true);
    ASSERT_TRUE(strict.has_value());
    EXPECT_TRUE(strict->query.match_case);
    EXPECT_TRUE(strict->query.whole_word);
}

TEST(EditControllerOccurrences, AReversedMultiLineSelectionSearchesItsText) {
    Editor editor("ab\ncd ab\ncd", {Selection{5, 0}});
    const auto occurrence = editor.controller.occurrence_query(true, false);
    ASSERT_TRUE(occurrence.has_value());
    EXPECT_EQ(occurrence->query.pattern, "ab\ncd");
    Editor target("ab\ncd ab\ncd", {Selection{0, 5}});
    EXPECT_TRUE(target.controller.add_next_occurrence(search_for(*occurrence)).changed_anything());
    EXPECT_EQ(target.primary(), (Selection{6, 11}));
}

TEST(EditControllerOccurrences, ACaretThatIsNotAloneUsesTheOptionsForTheWordAtIt) {
    Editor editor("foo foo", {Selection::caret(1), Selection::caret(5)});
    const auto occurrence = editor.controller.occurrence_query(false, false);
    ASSERT_TRUE(occurrence.has_value());
    EXPECT_EQ(occurrence->query.pattern, "foo");
    EXPECT_FALSE(occurrence->query.whole_word);
    EXPECT_FALSE(occurrence->query.match_case);
}

TEST(EditControllerOccurrences, AddsTheNextMatchAfterThePrimarySelectionAndMakesItPrimary) {
    Editor editor("foo bar foo baz foo", {Selection{0, 3}});
    const Search search = search_for("foo");
    const EditOutcome first = editor.controller.add_next_occurrence(search);
    EXPECT_TRUE(first.selections_changed);
    EXPECT_FALSE(first.change.has_value());
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 3}, Selection{8, 11}}));
    EXPECT_EQ(editor.primary(), (Selection{8, 11}));

    editor.controller.add_next_occurrence(search);
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 3}, Selection{8, 11}, Selection{16, 19}}));
    EXPECT_EQ(editor.primary(), (Selection{16, 19}));
}

TEST(EditControllerOccurrences, WrapsAroundTheDocumentAndStopsWhenEveryMatchIsTaken) {
    Editor editor("foo bar foo", {Selection{8, 11}});
    const Search search = search_for("foo");
    editor.controller.add_next_occurrence(search);
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 3}, Selection{8, 11}}));
    EXPECT_EQ(editor.primary(), (Selection{0, 3}));

    const EditOutcome none = editor.controller.add_next_occurrence(search);
    EXPECT_FALSE(none.changed_anything());
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 3}, Selection{8, 11}}));
}

TEST(EditControllerOccurrences, DoesNothingWhenTheOnlyMatchIsTheSelection) {
    Editor editor("foo bar", {Selection{0, 3}});
    EXPECT_FALSE(editor.controller.add_next_occurrence(search_for("foo")).changed_anything());
    EXPECT_FALSE(editor.controller.add_next_occurrence(search_for("zzz")).changed_anything());
}

TEST(EditControllerOccurrences, SkipsMatchesThatOverlapASelection) {
    // "aa" matches at 0, 3 and 6; the second selection covers the last two.
    Editor editor("aa aa aa aa", {Selection{0, 2}, Selection{3, 8}});
    editor.controller.add_next_occurrence(search_for("aa"));
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 2}, Selection{3, 8}, Selection{9, 11}}));
    EXPECT_EQ(editor.primary(), (Selection{9, 11}));

    // With every match overlapped or taken, nothing is added.
    EXPECT_FALSE(editor.controller.add_next_occurrence(search_for("aa")).changed_anything());
}

TEST(EditControllerOccurrences, AMatchTouchingASelectionIsStillAdded) {
    Editor editor("aaaa", {Selection{0, 2}});
    editor.controller.add_next_occurrence(search_for("aa"));
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 2}, Selection{2, 4}}));
}

TEST(EditControllerOccurrences, AMatchTouchingACaretIsNotAdded) {
    Editor editor("aa aa", {Selection{0, 2}, Selection::caret(3)});
    // The caret at 3 is the start of the second match.
    EXPECT_FALSE(editor.controller.add_next_occurrence(search_for("aa")).changed_anything());
}

TEST(EditControllerOccurrences, WholeWordMatchingSkipsMatchesInsideWords) {
    Editor editor("foo foobar foo", {Selection{0, 3}});
    const auto occurrence = editor.controller.occurrence_query(true, true);
    ASSERT_TRUE(occurrence.has_value());
    editor.controller.add_next_occurrence(search_for(*occurrence));
    EXPECT_EQ(editor.primary(), (Selection{11, 14}));

    Editor loose("foo foobar foo", {Selection{0, 3}});
    loose.controller.add_next_occurrence(search_for("foo", true, false));
    EXPECT_EQ(loose.primary(), (Selection{4, 7}));
}

TEST(EditControllerOccurrences, CaseSensitivityFollowsTheSearch) {
    Editor sensitive("foo Foo foo", {Selection{0, 3}});
    sensitive.controller.add_next_occurrence(search_for("foo", true));
    EXPECT_EQ(sensitive.primary(), (Selection{8, 11}));

    Editor insensitive("foo Foo foo", {Selection{0, 3}});
    insensitive.controller.add_next_occurrence(search_for("foo", false));
    EXPECT_EQ(insensitive.primary(), (Selection{4, 7}));
}

TEST(EditControllerOccurrences, WorksOnMultiByteText) {
    const std::string text =
        std::string(eacute) + "x " + eacute + "x " + astral + " " + eacute + "x";
    Editor editor(text, {Selection{0, 3}});
    const Search search = search_for(std::string(eacute) + "x");
    editor.controller.add_next_occurrence(search);
    EXPECT_EQ(editor.primary(), (Selection{4, 7}));
    editor.controller.add_next_occurrence(search);
    EXPECT_EQ(editor.primary(), (Selection{13, 16}));
}

TEST(EditControllerOccurrences, AddSelectionMakesTheNewSelectionPrimaryAndMergesOverlaps) {
    Editor editor("foo bar", {Selection::caret(1)});
    editor.controller.add_selection(Selection{0, 3});
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 3}}));
    editor.controller.add_selection(Selection{4, 7});
    EXPECT_EQ(editor.primary(), (Selection{4, 7}));
    EXPECT_EQ(editor.selections().size(), 2U);
}

TEST(EditControllerOccurrences, SelectsEveryMatchAndKeepsTheOneAtThePrimarySelectionPrimary) {
    Editor editor("foo bar foo baz foo", {Selection::caret(9)});
    const auto result = editor.controller.select_all_occurrences(search_for("foo"), 100);
    EXPECT_TRUE(result.outcome.selections_changed);
    EXPECT_FALSE(result.outcome.change.has_value());
    EXPECT_FALSE(result.truncated);
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 3}, Selection{8, 11}, Selection{16, 19}}));
    EXPECT_EQ(editor.primary(), (Selection{8, 11}));
}

TEST(EditControllerOccurrences, SelectingAllMatchesIgnoresTheCurrentSelectionsAndHonorsTheLimit) {
    Editor editor("a a a a a", {Selection::caret(0), Selection::caret(4)});
    const auto result = editor.controller.select_all_occurrences(search_for("a"), 3);
    EXPECT_TRUE(result.truncated);
    EXPECT_EQ(editor.selections(), (Carets{Selection{0, 1}, Selection{2, 3}, Selection{4, 5}}));
}

TEST(EditControllerOccurrences, SelectingAllMatchesWithinARangeLeavesTheOthers) {
    Editor editor("foo foo foo foo", {Selection::caret(0)});
    editor.controller.select_all_occurrences(search_for("foo"), 100, Match{4, 11});
    EXPECT_EQ(editor.selections(), (Carets{Selection{4, 7}, Selection{8, 11}}));
}

TEST(EditControllerOccurrences, SelectingAllMatchesTakesARegularExpression) {
    Editor editor("a1 b22 c333", {Selection::caret(0)});
    editor.controller.select_all_occurrences(search_for("\\d+", true, false, true), 100);
    EXPECT_EQ(editor.selections(), (Carets{Selection{1, 2}, Selection{4, 6}, Selection{8, 11}}));
}

TEST(EditControllerOccurrences, SelectingAllMatchesDoesNothingWithoutAMatch) {
    Editor editor("abc", {Selection::caret(1), Selection::caret(2)});
    const auto result = editor.controller.select_all_occurrences(search_for("zzz"), 100);
    EXPECT_FALSE(result.outcome.changed_anything());
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1), Selection::caret(2)}));
}

TEST(EditControllerOccurrences, SelectionsShareTextWhenEachHasTheTextOfTheFirst) {
    Editor same("foo bar foo", {Selection{0, 3}, Selection{8, 11}});
    EXPECT_TRUE(same.controller.selections_share_text(true));
    Editor different("foo bar foo", {Selection{0, 3}, Selection{4, 7}});
    EXPECT_FALSE(different.controller.selections_share_text(true));
    Editor cased("foo Foo", {Selection{0, 3}, Selection{4, 7}});
    EXPECT_FALSE(cased.controller.selections_share_text(true));
    EXPECT_TRUE(cased.controller.selections_share_text(false));
    Editor with_caret("foo foo", {Selection{0, 3}, Selection::caret(5)});
    EXPECT_FALSE(with_caret.controller.selections_share_text(false));
    Editor alone("foo", {Selection::caret(1)});
    EXPECT_TRUE(alone.controller.selections_share_text(true));
}

TEST(EditControllerOccurrences, CaretsGrowToTheirWordsAndOtherSelectionsStay) {
    Editor editor("foo bar  baz", {Selection::caret(1), Selection::caret(8), Selection{9, 11}});
    editor.controller.expand_carets_to_words();
    EXPECT_EQ(editor.selections(),
              (Carets{Selection{0, 3}, Selection::caret(8), Selection{9, 11}}));
}

TEST(EditControllerOccurrences, NoCommandChangesTheText) {
    Editor editor("foo foo foo", {Selection{0, 3}});
    editor.controller.add_next_occurrence(search_for("foo"));
    editor.controller.select_all_occurrences(search_for("foo"), 10);
    EXPECT_EQ(editor.text(), "foo foo foo");
    EXPECT_FALSE(editor.controller.undo().changed_anything());
}

TEST(EditControllerPasteSeveral, EachCursorGetsItsOwnPieceWhenThereAreAsManyPiecesAsCursors) {
    Editor editor("a b c", {Selection::caret(1), Selection{2, 3}, Selection::caret(5)});
    const EditOutcome outcome = editor.controller.paste("x\ny\nz", false, {"X", "Y\nY", "Z"});
    EXPECT_EQ(editor.text(), "aX Y\nY cZ");
    ASSERT_TRUE(outcome.change.has_value());
    EXPECT_EQ(editor.selections(),
              (Carets{Selection::caret(2), Selection::caret(6), Selection::caret(9)}));
}

TEST(EditControllerPasteSeveral, ThePiecesAreGivenInDocumentOrder) {
    Editor editor("ab", {Selection::caret(2), Selection::caret(0)});
    editor.controller.paste("1\n2", false, {"1", "2"});
    EXPECT_EQ(editor.text(), "1ab2");
}

TEST(EditControllerPasteSeveral, PiecesThatDoNotMatchTheCursorsFallBackToTheText) {
    Editor editor("a b c", {Selection::caret(1), Selection::caret(3), Selection::caret(5)});
    editor.controller.paste("one line", false, {"x", "y"});
    EXPECT_EQ(editor.text(), "aone line bone line cone line");
}

TEST(EditControllerPasteSeveral, OneLinePerCursorWhenTheLineCountMatches) {
    Editor editor("a b c", {Selection::caret(1), Selection::caret(3), Selection::caret(5)});
    editor.controller.paste("1\n2\n3");
    EXPECT_EQ(editor.text(), "a1 b2 c3");
}

TEST(EditControllerPasteSeveral, OneTrailingLineBreakIsIgnoredWhenCountingLines) {
    Editor editor("a b", {Selection::caret(1), Selection::caret(3)});
    editor.controller.paste("1\n2\n");
    EXPECT_EQ(editor.text(), "a1 b2");

    Editor crlf("a b", {Selection::caret(1), Selection::caret(3)});
    crlf.controller.paste("1\r\n2\r\n");
    EXPECT_EQ(crlf.text(), "a1 b2");
}

TEST(EditControllerPasteSeveral, TwoTrailingLineBreaksAreAnEmptyLastLine) {
    Editor editor("a b c", {Selection::caret(1), Selection::caret(3), Selection::caret(5)});
    editor.controller.paste("1\n2\n\n");
    EXPECT_EQ(editor.text(), "a1 b2 c");
}

TEST(EditControllerPasteSeveral, ALineCountThatDoesNotMatchGoesToEveryCursor) {
    Editor editor("a b", {Selection::caret(1), Selection::caret(3)});
    editor.controller.paste("1\n2\n3");
    EXPECT_EQ(editor.text(), "a1\n2\n3 b1\n2\n3");
}

TEST(EditControllerPasteSeveral, SelectionsAreReplacedByTheirLines) {
    Editor editor("one two", {Selection{0, 3}, Selection{4, 7}});
    editor.controller.paste("A\nB");
    EXPECT_EQ(editor.text(), "A B");
}

TEST(EditControllerPasteSeveral, AWholeLineGoesAboveEveryCaretWithoutBeingSpread) {
    Editor editor("a\nb", {Selection::caret(0), Selection::caret(2)});
    editor.controller.paste("new\n", true);
    EXPECT_EQ(editor.text(), "new\na\nnew\nb");
}

TEST(EditControllerPasteSeveral, AMarkedWholeLineWithSeveralLinesIsNotSpreadOverTheCursors) {
    Editor editor("a b", {Selection::caret(1), Selection::caret(3)});
    editor.controller.paste("1\n2\n", true);
    EXPECT_EQ(editor.text(), "a1\n2\n b1\n2\n");
}

TEST(EditControllerPasteSeveral, ALoneCursorIgnoresPiecesAndLines) {
    Editor editor("ab", {Selection::caret(1)});
    editor.controller.paste("1\n2", false, {"x"});
    EXPECT_EQ(editor.text(), "a1\n2b");
}

TEST(EditControllerPasteSeveral, DistributedPastingIsOneUndoStep) {
    Editor editor("a b", {Selection::caret(1), Selection::caret(3)});
    editor.controller.paste("1\n2");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a b");
    EXPECT_FALSE(editor.document.can_undo());
}

TEST(EditControllerPasteSeveral, MultiByteTextIsDistributed) {
    Editor editor("a b", {Selection::caret(1), Selection::caret(3)});
    editor.controller.paste(std::string(eacute) + "\n" + astral);
    EXPECT_EQ(editor.text(), "a" + std::string(eacute) + " b" + astral);
}

TEST(EditControllerPasteSeveral, WhatSeveralCaretsCopyPastesBackOnTheSameCaretsOnTheirLines) {
    Editor editor("one\ntwo\nthree", {Selection::caret(1), Selection::caret(10)});
    const CopiedText copied = editor.controller.copied_text();
    editor.controller.paste(copied.text, copied.whole_line, copied.pieces);
    // Each copied line goes in at its own caret.
    EXPECT_EQ(editor.text(), "oone\nne\ntwo\nththree\nree");
}

TEST(EditControllerDelete, BackspaceInIndentationGoesToThePreviousTabStop) {
    Editor editor("          x", {Selection::caret(10)});
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "        x");
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "    x");
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "x");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "          x");
}

TEST(EditControllerDelete, BackspaceAfterTextOrWithoutTabStopsDeletesOneCharacter) {
    Editor text("    x   ", {Selection::caret(8)});
    text.controller.delete_backward();
    EXPECT_EQ(text.text(), "    x  ");

    Editor off("        x", {Selection::caret(8)});
    off.controller.set_use_tab_stops(false);
    off.controller.delete_backward();
    EXPECT_EQ(off.text(), "       x");
}

TEST(EditControllerDelete, BackspaceByTabStopsGoesByTheTabSize) {
    Editor editor("\t      x", {Selection::caret(7)});
    editor.controller.set_tab_size(2);
    editor.controller.delete_backward();
    EXPECT_EQ(editor.text(), "\t    x");
}

namespace {

Completion completion(std::string text, std::size_t before, std::size_t after = 0) {
    Completion result;
    result.text = std::move(text);
    result.overwrite_before = before;
    result.overwrite_after = after;
    return result;
}

} // namespace

TEST(EditControllerComplete, ReplacesTheTypedPartOfTheWordAndLeavesTheCaretAfterTheText) {
    Editor editor("foo.co", {Selection::caret(6)});
    const EditOutcome outcome = editor.controller.complete(completion("console", 2));
    EXPECT_EQ(editor.text(), "foo.console");
    EXPECT_EQ(editor.primary(), Selection::caret(11));
    EXPECT_TRUE(outcome.change.has_value());
}

TEST(EditControllerComplete, ReplacesWhatIsAfterTheCaretToo) {
    Editor editor("foo.cxxle();", {Selection::caret(5)});
    editor.controller.complete(completion("console", 1, 4));
    EXPECT_EQ(editor.text(), "foo.console();");
}

TEST(EditControllerComplete, ReplacesWhatThereIsWhenTheLineIsShorterThanAsked) {
    Editor editor("ab\ncd", {Selection::caret(4)});
    editor.controller.complete(completion("X", 10, 10));
    EXPECT_EQ(editor.text(), "ab\nX");
}

TEST(EditControllerComplete, CountsUtf16UnitsOfTheLine) {
    const std::string text = std::string(astral) + "co";
    Editor editor(text, {Selection::caret(text.size())});
    editor.controller.complete(completion("console", 2));
    EXPECT_EQ(editor.text(), std::string(astral) + "console");
}

TEST(EditControllerComplete, DoesTheSameAtEveryCursorAsOneUndoStep) {
    Editor editor("a.co\nb.co\nc.co",
                  {Selection::caret(4), Selection::caret(9), Selection::caret(14)});
    editor.controller.complete(completion("console", 2));
    EXPECT_EQ(editor.text(), "a.console\nb.console\nc.console");
    EXPECT_EQ(editor.selections(),
              (Carets{Selection::caret(9), Selection::caret(19), Selection::caret(29)}));
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a.co\nb.co\nc.co");
    EXPECT_FALSE(editor.document.can_undo());
}

TEST(EditControllerComplete, SelectsWhereTheUserStartsAtEveryCursor) {
    Editor editor("a.f\nb.f", {Selection::caret(3), Selection::caret(7)});
    Completion item = completion("foo(${1:arg})", 1);
    item.snippet = true;
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "a.foo(arg)\nb.foo(arg)");
    EXPECT_EQ(editor.selections(), (Carets{Selection{6, 9}, Selection{17, 20}}));
}

TEST(EditControllerComplete, TheLinesAfterTheFirstTakeTheIndentationOfTheLine) {
    const std::string text = "    if (x) {\n    fo";
    Editor editor(text, {Selection::caret(text.size())});
    Completion item = completion("foo(\n\t$1arg\n)", 2);
    item.snippet = true;
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "    if (x) {\n    foo(\n        arg\n    )");
    // The tab stop has moved with the indentation.
    EXPECT_EQ(editor.primary(), Selection::caret(editor.text().find("arg")));
}

TEST(EditControllerComplete, KeepsTheWhitespaceOfTheTextWhenAsked) {
    Editor editor("  fo", {Selection::caret(4)});
    Completion item = completion("foo(\n\targ)", 2);
    item.keep_indentation = false;
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "  foo(\n\targ)");
}

TEST(EditControllerComplete, DoesNotJoinTypingBeforeOrAfter) {
    Editor editor("");
    editor.controller.type("c");
    editor.controller.complete(completion("console", 1));
    editor.controller.type("!");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "console");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "c");
}

TEST(EditControllerComplete, CursorsThatShareWhatTheyReplaceDoNotOverlap) {
    Editor editor("aaad", {Selection::caret(2), Selection::caret(3)});
    editor.controller.complete(completion("X", 2, 0));
    EXPECT_EQ(editor.text(), "XXd");
}

TEST(EditControllerComplete, VariablesResolveAtEachOriginalSelectionWithThePrimaryCursorFirst) {
    Editor editor("alpha\nbeta", {{0, 5}, {6, 10}});
    ASSERT_TRUE(editor.document.set_selections(SelectionSet::from({{0, 5}, {6, 10}}, 1)));
    Completion item;
    item.snippet = true;
    item.keep_indentation = false;
    item.text = "$CURSOR_INDEX:$TM_LINE_NUMBER:$TM_SELECTED_TEXT:$CLIPBOARD:${1:stop}";
    item.variables.clipboard = "first\n \nsecond\n";
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "1:1:alpha:second:stop\n0:2:beta:first:stop");
    EXPECT_EQ(editor.document.selections().primary().start(), editor.text().rfind("stop"));
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "alpha\nbeta");
}

TEST(EditControllerComplete, ResolvedMultilineValuesKeepTheirWhitespaceWhileSnippetTextIsIndented) {
    Editor editor("  one\n  two", {{2, 11}});
    Completion item;
    item.snippet = true;
    item.text = "start\n\t$TM_SELECTED_TEXT\n$0";
    editor.controller.set_tab_size(4);
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "  start\n    one\n    two\n  ");
}

TEST(EditControllerComplete, EmptyResolvedValueRemovesDefaultTabStopsButKeepsTheFinalStop) {
    Editor editor("");
    Completion item;
    item.snippet = true;
    item.text = "${TM_CURRENT_LINE:${1:default}}";
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "");
    EXPECT_FALSE(editor.controller.in_snippet());
}

TEST(EditControllerComplete, ClipboardLineEndingsAreNormalizedBeforePlacingTabStops) {
    Editor editor("co\nco", {Selection::caret(2), Selection::caret(5)});
    Completion item;
    item.overwrite_before = 2;
    item.snippet = true;
    item.text = "$CLIPBOARD${1:stop}";
    item.variables.clipboard = "one\r\ntwo\rthree";
    item.variables.spread_clipboard = false;
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "one\ntwo\nthreestop\none\ntwo\nthreestop");
    ASSERT_EQ(editor.selections().size(), 2u);
    for (const auto& selection : editor.selections()) {
        EXPECT_EQ(editor.text().substr(selection.start(), selection.end() - selection.start()),
                  "stop");
    }
}

TEST(EditControllerComplete, SecondaryCursorVariablesFollowCreationOrder) {
    Editor editor("a\nb\nc");
    ASSERT_TRUE(editor.document.set_selections(SelectionSet::from(
        {Selection::caret(3), Selection::caret(5), Selection::caret(1)}, 0, {0, 1, 2})));
    Completion item;
    item.snippet = true;
    item.text = "-$CURSOR_NUMBER:$CLIPBOARD${1:stop}$0";
    item.variables.clipboard = "first\nsecond\nthird";
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "a-3:thirdstop\nb-1:firststop\nc-2:secondstop");

    item.text = "[$CURSOR_NUMBER:$CLIPBOARD]";
    editor.controller.complete(item);
    EXPECT_EQ(editor.text(), "a-3:third[3:third]\nb-1:first[1:first]\nc-2:second[2:second]");
}
