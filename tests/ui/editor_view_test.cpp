#include "anvil/core/drag_scroll.hpp"
#include "anvil/core/log.hpp"
#include "anvil/core/smooth_scroll.hpp"
#include "anvil/core/visible_column.hpp"
#include "anvil/ui/chunked_line.hpp"
#include "anvil/ui/editor_view.hpp"
#include "anvil/ui/line_layout.hpp"
#include "anvil/ui/resources.hpp"
#include "anvil/ui/scroll_bar.hpp"
#include "anvil/ui/theme_store.hpp"
#include "anvil/ui/wheel_input.hpp"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTest>
#include <QToolTip>
#include <QWheelEvent>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>

using namespace anvil;
using anvil::ui::EditorView;
using anvil::ui::WorkbenchColors;

namespace {

std::shared_ptr<core::Document> make_document(std::string_view text) {
    return std::make_shared<core::Document>(*core::Text::from_utf8(text));
}

class EditorViewTest : public ::testing::Test {
protected:
    void set_selections(std::vector<core::Selection> selections) {
        ASSERT_TRUE(
            document_->set_selections(core::SelectionSet::from(std::move(selections))).has_value());
        view_.document_changed_elsewhere();
    }

    void open(std::string_view text) {
        document_ = make_document(text);
        view_.resize(640, 320);
        view_.set_document(document_);
        view_.show();
        view_.activateWindow();
        view_.setFocus();
        QApplication::processEvents();
    }

    void key(int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier, const QString& text = {}) {
        QKeyEvent press(QEvent::KeyPress, key, modifiers, text);
        QApplication::sendEvent(&view_, &press);
        QKeyEvent release(QEvent::KeyRelease, key, modifiers, text);
        QApplication::sendEvent(&view_, &release);
    }

    void type(const QString& text) {
        for (const QChar c : text) {
            key(c.unicode(), Qt::NoModifier, QString(c));
        }
    }

    void mouse(QEvent::Type type, const QPoint& position,
               Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QMouseEvent event(type, QPointF(position), view_.viewport()->mapToGlobal(QPointF(position)),
                          Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          modifiers);
        QApplication::sendEvent(view_.viewport(), &event);
    }

    void click(std::size_t offset, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        const QPoint point = view_.cursor_rect(offset).center();
        mouse(QEvent::MouseButtonPress, point, modifiers);
        mouse(QEvent::MouseButtonRelease, point, modifiers);
    }

    std::string text() const {
        return document_->text().to_string();
    }
    core::Selection primary() const {
        return document_->selections().primary();
    }

    EditorView view_;
    std::shared_ptr<core::Document> document_;
};

} // namespace

TEST_F(EditorViewTest, TypingInsertsTextAndReportsTheChange) {
    open("");
    QSignalSpy changes(&view_, &EditorView::text_changed);
    type("hi");
    EXPECT_EQ(text(), "hi");
    EXPECT_EQ(primary(), core::Selection::caret(2));
    EXPECT_EQ(changes.count(), 2);
}

TEST_F(EditorViewTest, EnterBackspaceDeleteAndTab) {
    open("    ab");
    key(Qt::Key_End);
    key(Qt::Key_Return);
    EXPECT_EQ(text(), "    ab\n    ");
    key(Qt::Key_Backspace);
    EXPECT_EQ(text(), "    ab\n");
    key(Qt::Key_Tab); // a blank line short of a level of indentation becomes one level
    EXPECT_EQ(text(), "    ab\n    ");
    key(Qt::Key_Up);
    key(Qt::Key_Delete);
    // The indentation that Tab left alone on its line goes with the next edit.
    EXPECT_EQ(text(), "    b\n");
}

// Without the window's key bindings, which take these keys first.
TEST_F(EditorViewTest, TabIndentsASelectionAndBacktabOutdentsIt) {
    open("one\ntwo");
    key(Qt::Key_End, Qt::ControlModifier | Qt::ShiftModifier);
    key(Qt::Key_Tab);
    EXPECT_EQ(text(), "    one\n    two");
    key(Qt::Key_Backtab, Qt::ShiftModifier);
    EXPECT_EQ(text(), "one\ntwo");
}

TEST_F(EditorViewTest, ArrowKeysMoveAndShiftArrowsSelect) {
    open("abc\ndef");
    key(Qt::Key_Right);
    key(Qt::Key_Right);
    EXPECT_EQ(primary(), core::Selection::caret(2));
    key(Qt::Key_Down);
    EXPECT_EQ(primary(), core::Selection::caret(6));
    key(Qt::Key_Left, Qt::ShiftModifier);
    key(Qt::Key_Left, Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{6, 4}));
    key(Qt::Key_End, Qt::ControlModifier);
    EXPECT_EQ(primary(), core::Selection::caret(7));
}

TEST_F(EditorViewTest, UndoAndRedoShortcuts) {
    open("");
    type("abc");
    key(Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(text(), "");
    key(Qt::Key_Y, Qt::ControlModifier);
    EXPECT_EQ(text(), "abc");
}

TEST_F(EditorViewTest, SelectAllAndTypingReplacesEverything) {
    open("old text");
    key(Qt::Key_A, Qt::ControlModifier);
    EXPECT_EQ(primary(), (core::Selection{0, 8}));
    type("x");
    EXPECT_EQ(text(), "x");
}

TEST_F(EditorViewTest, NonAsciiTextIsTypedAndEditedByWholeCharacters) {
    open("");
    key(0, Qt::NoModifier, QString::fromUtf8("\xC3\xA9"));
    key(0, Qt::NoModifier, QString::fromUtf8("\xF0\x9F\x98\x80"));
    EXPECT_EQ(text(), "\xC3\xA9\xF0\x9F\x98\x80");
    key(Qt::Key_Left);
    EXPECT_EQ(primary(), core::Selection::caret(2));
    key(Qt::Key_Backspace);
    EXPECT_EQ(text(), "\xF0\x9F\x98\x80");
}

TEST_F(EditorViewTest, ClicksPlaceTheCaretWhereTheTextIs) {
    open("hello world\nsecond line");
    click(5);
    EXPECT_EQ(primary(), core::Selection::caret(5));
    click(18);
    EXPECT_EQ(primary(), core::Selection::caret(18));
    click(23);
    EXPECT_EQ(primary(), core::Selection::caret(23));
}

TEST_F(EditorViewTest, ShiftClickExtendsAndAltClickAddsACaret) {
    open("hello world");
    click(2);
    click(7, Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{2, 7}));
    click(10, Qt::AltModifier);
    EXPECT_EQ(document_->selections().all().size(), 2u);
    type("!");
    EXPECT_EQ(text(), "he!orl!d");
}

TEST_F(EditorViewTest, DraggingSelectsAndDoubleClickSelectsAWord) {
    open("alpha beta gamma");
    const QPoint start = view_.cursor_rect(2).center();
    const QPoint end = view_.cursor_rect(9).center();
    mouse(QEvent::MouseButtonPress, start);
    mouse(QEvent::MouseMove, end);
    mouse(QEvent::MouseButtonRelease, end);
    EXPECT_EQ(primary(), (core::Selection{2, 9}));

    const QPoint inside_beta = view_.cursor_rect(7).center();
    mouse(QEvent::MouseButtonDblClick, inside_beta);
    EXPECT_EQ(primary(), (core::Selection{6, 10}));
}

TEST_F(EditorViewTest, TheEmptySpaceBelowTheTextStandsForItsEnd) {
    open("alpha beta\ngamma");
    const std::size_t end = 16;
    const int under = 2 * view_.line_height();
    const int column = view_.cursor_rect(2).center().x();
    const auto press_and_release = [this](const QPoint& at, Qt::KeyboardModifiers held) {
        mouse(QEvent::MouseButtonPress, at, held);
        mouse(QEvent::MouseButtonRelease, at, held);
    };
    // The last row of pixels of the last line is still the line's.
    press_and_release({column, under - 1}, Qt::NoModifier);
    EXPECT_EQ(primary(), core::Selection::caret(13));

    for (const QPoint at : {QPoint(column, under), QPoint(40, under + 40), QPoint(600, 300)}) {
        click(2);
        press_and_release(at, Qt::NoModifier);
        EXPECT_EQ(primary(), core::Selection::caret(end)) << at.x() << "," << at.y();
    }

    click(2);
    press_and_release({column, under + 40}, Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{2, end}));

    mouse(QEvent::MouseButtonPress, view_.cursor_rect(2).center());
    mouse(QEvent::MouseMove, {column, under + 40});
    mouse(QEvent::MouseButtonRelease, {column, under + 40});
    EXPECT_EQ(primary(), (core::Selection{2, end}));

    click(2);
    press_and_release({column, under + 40}, Qt::AltModifier);
    EXPECT_EQ(document_->selections().all(), (std::vector<core::Selection>{{2, 2}, {end, end}}));

    mouse(QEvent::MouseButtonDblClick, {column, under + 40});
    EXPECT_EQ(primary(), (core::Selection{11, end}));
}

TEST_F(EditorViewTest, TheLineNumbersBelowTheTextStandForItsLastLine) {
    open("alpha beta\ngamma");
    const QPoint at(2, 2 * view_.line_height() + 40);
    mouse(QEvent::MouseButtonPress, at);
    mouse(QEvent::MouseButtonRelease, at);
    EXPECT_EQ(primary(), (core::Selection{11, 16}));
}

TEST_F(EditorViewTest, BelowTheTextIsItsEndAlsoWhenScrolledPastTheLastLine) {
    std::string lines;
    for (int i = 0; i < 100; ++i) {
        lines += "line\n";
    }
    lines += "the last one";
    open(lines);
    view_.verticalScrollBar()->setValue(view_.verticalScrollBar()->maximum());
    const QPoint below(view_.cursor_rect(0).x() + 5, 3 * view_.line_height());
    mouse(QEvent::MouseButtonPress, below);
    mouse(QEvent::MouseButtonRelease, below);
    EXPECT_EQ(primary(), core::Selection::caret(lines.size()));
}

TEST_F(EditorViewTest, TheViewScrollsToKeepTheCaretVisible) {
    std::string lines;
    for (int i = 0; i < 2000; ++i) {
        lines += "line " + std::to_string(i) + "\n";
    }
    open(lines);
    EXPECT_EQ(view_.verticalScrollBar()->value(), 0);
    key(Qt::Key_End, Qt::ControlModifier);
    EXPECT_GT(view_.verticalScrollBar()->value(), 0);
    const QRect caret = view_.cursor_rect(primary().active);
    EXPECT_GE(caret.top(), 0);
    EXPECT_LE(caret.bottom(), view_.viewport()->height());

    key(Qt::Key_Home, Qt::ControlModifier);
    EXPECT_EQ(view_.verticalScrollBar()->value(), 0);
    key(Qt::Key_PageDown);
    EXPECT_GT(primary().active, 10u);
}

TEST_F(EditorViewTest, HomeGoesToTheFirstCharacterThenToTheStartOfTheLine) {
    open("a\n    bc");
    key(Qt::Key_Down);
    key(Qt::Key_End);
    ASSERT_EQ(primary(), core::Selection::caret(8));
    key(Qt::Key_Home);
    EXPECT_EQ(primary(), core::Selection::caret(6));
    key(Qt::Key_Home);
    EXPECT_EQ(primary(), core::Selection::caret(2));
    key(Qt::Key_Home);
    EXPECT_EQ(primary(), core::Selection::caret(6));
}

TEST_F(EditorViewTest, ShiftHomeSelectsToTheFirstCharacterAndControlHomeToTheDocumentStart) {
    open("a\n    bc");
    key(Qt::Key_Down);
    key(Qt::Key_End);
    key(Qt::Key_Home, Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{8, 6}));
    key(Qt::Key_Home, Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{8, 2}));
    key(Qt::Key_Home, Qt::ControlModifier);
    EXPECT_EQ(primary(), core::Selection::caret(0));
}

TEST_F(EditorViewTest, SignalsAreEmittedOnlyForRealChanges) {
    open("ab");
    QSignalSpy selections(&view_, &EditorView::selections_changed);
    QSignalSpy changes(&view_, &EditorView::text_changed);
    key(Qt::Key_Left); // already at the start
    EXPECT_EQ(selections.count(), 0);
    key(Qt::Key_Right);
    EXPECT_EQ(selections.count(), 1);
    EXPECT_EQ(changes.count(), 0);
    type("x");
    EXPECT_EQ(changes.count(), 1);
    EXPECT_GE(selections.count(), 2);
}

TEST_F(EditorViewTest, EscapeKeepsOnlyThePrimaryCursor) {
    open("abc abc");
    click(1);
    click(5, Qt::AltModifier);
    ASSERT_EQ(document_->selections().all().size(), 2u);
    key(Qt::Key_Escape);
    EXPECT_EQ(document_->selections().all().size(), 1u);
}

TEST_F(EditorViewTest, ChangesMadeElsewhereAreShownAfterNotifying) {
    open("short");
    std::string lines;
    for (int i = 0; i < 500; ++i) {
        lines += "x\n";
    }
    ASSERT_TRUE(document_->apply_edits(std::vector<core::Edit>{{5, 5, lines}}).has_value());
    view_.document_changed_elsewhere();
    EXPECT_GT(view_.verticalScrollBar()->maximum(), 0);
}

TEST_F(EditorViewTest, WithoutADocumentKeysAndClicksDoNothing) {
    view_.resize(200, 100);
    view_.show();
    key(Qt::Key_A, Qt::NoModifier, "a");
    EXPECT_EQ(view_.offset_at(QPoint(10, 10)), 0u);
    view_.undo();
    SUCCEED();
}

// --- painting ---

TEST_F(EditorViewTest, PaintsTextLineNumbersAndSelections) {
    open("first line\nsecond line\nthird");
    key(Qt::Key_Right, Qt::ShiftModifier);
    key(Qt::Key_Right, Qt::ShiftModifier);
    key(Qt::Key_Right, Qt::ShiftModifier);
    QApplication::processEvents();

    const QImage image = view_.viewport()->grab().toImage();
    ASSERT_FALSE(image.isNull());
    const QColor background = view_.palette().color(QPalette::Base);
    const QColor highlight = view_.palette().color(QPalette::Highlight);

    // The selected characters have the highlight color behind them.
    const QRect selected = view_.cursor_rect(1);
    EXPECT_EQ(image.pixelColor(selected.x() + 2, selected.y() + 1), highlight);

    // Unselected text areas keep the background, and the text itself leaves ink.
    const QRect later = view_.cursor_rect(8);
    EXPECT_EQ(image.pixelColor(later.x() + 2, later.y() + 1), background);
    bool ink = false;
    for (int x = view_.cursor_rect(0).x(); x < view_.cursor_rect(10).x() && !ink; ++x) {
        for (int y = 0; y < view_.line_height() && !ink; ++y) {
            ink = image.pixelColor(x, y) != background && image.pixelColor(x, y) != highlight;
        }
    }
    EXPECT_TRUE(ink);

    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/editor_view.png");
    }
}

TEST_F(EditorViewTest, HighlightsAreShadedInAColorDifferentFromTheSelection) {
    open("find me, find me\nsecond line");
    const QColor background = view_.palette().color(QPalette::Base);
    // The line with the caret has its own shade.
    const QColor caret_line = view_.palette().color(QPalette::AlternateBase);
    const QColor selection = view_.palette().color(QPalette::Highlight);
    view_.set_highlights({{0, 4}, {9, 13}});
    QApplication::processEvents();

    QImage image = view_.viewport()->grab().toImage();
    const auto color_at = [&](std::size_t offset) {
        const QRect rect = view_.cursor_rect(offset);
        return image.pixelColor(rect.x() + 2, rect.y() + 1);
    };
    EXPECT_NE(color_at(1), caret_line);
    EXPECT_NE(color_at(1), selection);
    EXPECT_EQ(color_at(10), color_at(1));
    EXPECT_EQ(color_at(6), caret_line);
    EXPECT_EQ(color_at(20), background);

    // A selection over a highlighted match is drawn as a selection.
    view_.select_range({9, 13});
    QApplication::processEvents();
    image = view_.viewport()->grab().toImage();
    EXPECT_EQ(color_at(10), selection);
    EXPECT_NE(color_at(1), background);
    EXPECT_NE(color_at(1), caret_line);

    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/editor_view_highlights.png");
    }
}

TEST_F(EditorViewTest, HighlightsAcrossLineBreaksAndEmptyRangesArePainted) {
    open("ab\ncd");
    const QColor background = view_.palette().color(QPalette::Base);
    const QColor caret_line = view_.palette().color(QPalette::AlternateBase);
    view_.set_highlights({{1, 1}, {1, 5}});
    QApplication::processEvents();
    const QImage image = view_.viewport()->grab().toImage();
    const auto color_at = [&](std::size_t offset) {
        const QRect rect = view_.cursor_rect(offset);
        return image.pixelColor(rect.x() + 2, rect.y() + 1);
    };
    EXPECT_NE(color_at(1), caret_line);
    EXPECT_NE(color_at(3), background);
    EXPECT_NE(color_at(4), background);
    EXPECT_EQ(color_at(0), caret_line);
}

TEST_F(EditorViewTest, ShowingAnotherDocumentRemovesTheHighlights) {
    open("abc");
    view_.set_highlights({{0, 3}});
    view_.set_document(make_document("abc"));
    QApplication::processEvents();
    const QImage image = view_.viewport()->grab().toImage();
    const QRect rect = view_.cursor_rect(1);
    EXPECT_EQ(image.pixelColor(rect.x() + 2, rect.y() + 1),
              view_.palette().color(QPalette::AlternateBase));
}

TEST_F(EditorViewTest, SelectRangeSelectsAndScrollsToShowIt) {
    std::string lines;
    for (int i = 0; i < 500; ++i) {
        lines += "line " + std::to_string(i) + "\n";
    }
    open(lines);
    QSignalSpy selections(&view_, &EditorView::selections_changed);
    const std::size_t begin = text().find("line 400");
    view_.select_range({begin, begin + 8});
    EXPECT_EQ(primary(), (core::Selection{begin, begin + 8}));
    EXPECT_EQ(selections.count(), 1);
    const QRect rect = view_.cursor_rect(begin);
    EXPECT_GE(rect.y(), 0);
    EXPECT_LT(rect.y(), view_.viewport()->height());
}

TEST_F(EditorViewTest, ReplaceRangesReportsOneChangeAndUndoesAsOneStep) {
    open("one two one");
    QSignalSpy changes(&view_, &EditorView::text_changed);
    QSignalSpy content(&view_, &EditorView::content_changed);
    view_.replace_ranges({{0, 3, "1"}, {8, 11, "1"}});
    EXPECT_EQ(text(), "1 two 1");
    EXPECT_EQ(changes.count(), 1);
    EXPECT_EQ(content.count(), 1);
    view_.undo();
    EXPECT_EQ(text(), "one two one");
}

TEST_F(EditorViewTest, ContentChangedIsReportedForEditsAndForOtherDocuments) {
    open("abc");
    QSignalSpy content(&view_, &EditorView::content_changed);
    type("x");
    EXPECT_EQ(content.count(), 1);
    key(Qt::Key_Left);
    EXPECT_EQ(content.count(), 1);
    view_.document_changed_elsewhere();
    EXPECT_EQ(content.count(), 2);
    view_.set_document(make_document("other"));
    EXPECT_EQ(content.count(), 3);
}

TEST_F(EditorViewTest, TheGutterWidensForLongDocuments) {
    open("a\nb");
    const int narrow = view_.cursor_rect(0).x();
    std::string lines;
    for (int i = 0; i < 20000; ++i) {
        lines += "x\n";
    }
    open(lines);
    EXPECT_GT(view_.cursor_rect(0).x(), narrow);
}

// --- copying, cutting and pasting lines ---

namespace {

constexpr const char* line_marker_format = "application/x-anvil-editor-data";

QString clipboard_text() {
    return QGuiApplication::clipboard()->text();
}

bool clipboard_marks_a_line() {
    return QGuiApplication::clipboard()->mimeData()->hasFormat(line_marker_format);
}

} // namespace

TEST_F(EditorViewTest, CopyWithACaretPutsItsLineOnTheClipboardMarkedAsALine) {
    open("one\ntwo\nthree");
    view_.select_range({5, 5});
    view_.copy();
    EXPECT_EQ(clipboard_text(), "two\n");
    EXPECT_TRUE(clipboard_marks_a_line());
    EXPECT_EQ(text(), "one\ntwo\nthree");
}

TEST_F(EditorViewTest, CopyOfASelectionIsPlainTextWithoutTheMarker) {
    open("one\ntwo\nthree");
    view_.select_range({4, 7});
    view_.copy();
    EXPECT_EQ(clipboard_text(), "two");
    EXPECT_FALSE(clipboard_marks_a_line());
}

TEST_F(EditorViewTest, CopyWithSeveralCaretsPutsTheirLinesOnTheClipboardWithTheSeparatePieces) {
    open("one\ntwo\nthree");
    click(1);
    click(10, Qt::AltModifier);
    ASSERT_EQ(document_->selections().all().size(), 2u);
    view_.copy();
    EXPECT_EQ(clipboard_text(), "one\n\nthree\n");
    ASSERT_TRUE(clipboard_marks_a_line());
    const QJsonObject metadata =
        QJsonDocument::fromJson(QGuiApplication::clipboard()->mimeData()->data(line_marker_format))
            .object();
    EXPECT_FALSE(metadata.value("isFromEmptySelection").toBool());
    EXPECT_EQ(metadata.value("multicursorText").toArray(),
              (QJsonArray{QStringLiteral("one\n"), QStringLiteral("three\n")}));
    EXPECT_EQ(text(), "one\ntwo\nthree");
}

TEST_F(EditorViewTest, CopyOfSeveralSelectionsPastesOnePieceIntoEachCursor) {
    open("aa bb cc");
    set_selections({{0, 2}, {6, 8}});
    view_.copy();
    EXPECT_EQ(clipboard_text(), "aa\ncc");
    set_selections({core::Selection::caret(2), core::Selection{3, 5}});
    view_.paste();
    EXPECT_EQ(text(), "aaaa cc cc");
}

TEST_F(EditorViewTest, PiecesThatSpanLinesStillGoOneToEachCursor) {
    open("a\nb c d\ne");
    set_selections({core::Selection{0, 3}, core::Selection{8, 9}});
    view_.copy();
    EXPECT_EQ(clipboard_text(), "a\nb\ne");
    set_selections({core::Selection::caret(4), core::Selection::caret(9)});
    view_.paste();
    EXPECT_EQ(text(), "a\nb a\nbc d\nee");
}

TEST_F(EditorViewTest, CutWithSeveralCaretsRemovesTheirLinesAndCopiesThem) {
    open("one\ntwo\nthree\nfour");
    set_selections({core::Selection::caret(1), core::Selection::caret(9)});
    QSignalSpy changes(&view_, &EditorView::text_changed);
    view_.cut();
    EXPECT_EQ(text(), "two\nfour");
    EXPECT_EQ(clipboard_text(), "one\n\nthree\n");
    EXPECT_EQ(changes.count(), 1);
    view_.undo();
    EXPECT_EQ(text(), "one\ntwo\nthree\nfour");
}

TEST_F(EditorViewTest, CutWithASelectionAndACaretRemovesBoth) {
    open("one\ntwo\nthree");
    set_selections({core::Selection{0, 2}, core::Selection::caret(9)});
    view_.cut();
    EXPECT_EQ(text(), "e\ntwo");
    EXPECT_EQ(clipboard_text(), "on\nthree\n");
}

TEST_F(EditorViewTest, TextFromAnotherProgramWithAsManyLinesAsCursorsGoesOneLineToEach) {
    open("a b c");
    set_selections(
        {core::Selection::caret(1), core::Selection::caret(3), core::Selection::caret(5)});
    QGuiApplication::clipboard()->setText("1\n2\n3\n");
    view_.paste();
    EXPECT_EQ(text(), "a1 b2 c3");
}

TEST_F(EditorViewTest, TextWithAnotherNumberOfLinesGoesToEveryCursor) {
    open("a b");
    set_selections({core::Selection::caret(1), core::Selection::caret(3)});
    QGuiApplication::clipboard()->setText("x\ny\nz");
    view_.paste();
    EXPECT_EQ(text(), "ax\ny\nz bx\ny\nz");
}

TEST_F(EditorViewTest, ALoneCaretsLineStillPastesAboveEveryCaretLine) {
    open("one\ntwo\nthree");
    view_.select_range({9, 9});
    view_.copy();
    set_selections({core::Selection::caret(1), core::Selection::caret(5)});
    view_.paste();
    EXPECT_EQ(text(), "three\none\nthree\ntwo\nthree");
}

TEST_F(EditorViewTest, CutWithACaretRemovesTheLineAndCopiesIt) {
    open("one\ntwo\nthree");
    view_.select_range({5, 5});
    QSignalSpy changes(&view_, &EditorView::text_changed);
    view_.cut();
    EXPECT_EQ(text(), "one\nthree");
    EXPECT_EQ(clipboard_text(), "two\n");
    EXPECT_TRUE(clipboard_marks_a_line());
    EXPECT_EQ(changes.count(), 1);
    view_.undo();
    EXPECT_EQ(text(), "one\ntwo\nthree");
}

TEST_F(EditorViewTest, CutOfTheLastLineLeavesNoEmptyLineBehind) {
    open("one\ntwo");
    view_.select_range({6, 6});
    view_.cut();
    EXPECT_EQ(text(), "one");
    EXPECT_EQ(clipboard_text(), "two\n");
}

TEST_F(EditorViewTest, CutOfASelectionStillCutsTheSelection) {
    open("one\ntwo");
    view_.select_range({4, 7});
    view_.cut();
    EXPECT_EQ(text(), "one\n");
    EXPECT_EQ(clipboard_text(), "two");
    EXPECT_FALSE(clipboard_marks_a_line());
}

TEST_F(EditorViewTest, ALineCopiedFromACaretPastesAboveTheLineOfTheCaret) {
    open("one\ntwo\nthree");
    view_.select_range({9, 9});
    view_.copy();
    view_.select_range({5, 5});
    view_.paste();
    EXPECT_EQ(text(), "one\nthree\ntwo\nthree");
    EXPECT_EQ(primary(), core::Selection::caret(11));
}

TEST_F(EditorViewTest, CutAndPasteMoveALineInTwoUndoSteps) {
    open("one\ntwo\nthree");
    view_.select_range({1, 1});
    view_.cut();
    ASSERT_EQ(text(), "two\nthree");
    view_.select_range({5, 5});
    view_.paste();
    EXPECT_EQ(text(), "two\none\nthree");
    view_.undo();
    EXPECT_EQ(text(), "two\nthree");
    view_.undo();
    EXPECT_EQ(text(), "one\ntwo\nthree");
}

TEST_F(EditorViewTest, TheSameTextWithoutTheMarkerPastesAtTheCaret) {
    open("one\ntwo");
    QGuiApplication::clipboard()->setText("new\n");
    view_.select_range({5, 5});
    view_.paste();
    EXPECT_EQ(text(), "one\nt"
                      "new\n"
                      "wo");
}

TEST_F(EditorViewTest, CopyingSomethingElseDropsTheLineMarker) {
    open("one\ntwo");
    view_.select_range({1, 1});
    view_.copy();
    ASSERT_TRUE(clipboard_marks_a_line());
    view_.select_range({4, 7});
    view_.copy();
    view_.select_range({1, 1});
    view_.paste();
    EXPECT_EQ(text(), "otwone\ntwo");
}

TEST_F(EditorViewTest, ALineCopiedFromACaretPastesIntoAnEmptyDocument) {
    open("only");
    view_.select_range({2, 2});
    view_.copy();
    view_.select_all();
    key(Qt::Key_Backspace);
    ASSERT_EQ(text(), "");
    view_.paste();
    EXPECT_EQ(text(), "only\n");
}

namespace {

core::EditorSettings settings(int font_size = 14, int tab_size = 4, bool insert_spaces = true,
                              std::string font_family = "") {
    core::EditorSettings result;
    result.font_size = font_size;
    result.tab_size = tab_size;
    result.insert_spaces = insert_spaces;
    result.font_family = std::move(font_family);
    return result;
}

} // namespace

TEST_F(EditorViewTest, TheFontSizeSetsTheLineHeightAndTheCharacterWidth) {
    open("abc");
    view_.apply_settings(settings(12));
    const int small_height = view_.line_height();
    const int small_width = view_.char_width();
    EXPECT_EQ(view_.font().pixelSize(), 12);

    view_.apply_settings(settings(30));
    EXPECT_EQ(view_.font().pixelSize(), 30);
    EXPECT_GT(view_.line_height(), small_height);
    EXPECT_GT(view_.char_width(), small_width);
}

TEST_F(EditorViewTest, ChangingTheFontKeepsTheCaretSelectionAndTopLine) {
    std::string lines;
    for (int i = 0; i < 300; ++i) {
        lines += "line " + std::to_string(i) + (i < 299 ? "\n" : "");
    }
    open(lines);
    view_.apply_settings(settings(14));
    view_.select_range({20, 30});
    view_.verticalScrollBar()->setValue(100 * view_.line_height());
    const auto selections = document_->selections();
    const int top_line_before = view_.verticalScrollBar()->value() / view_.line_height();

    view_.apply_settings(settings(28));
    EXPECT_EQ(document_->selections(), selections);
    EXPECT_EQ(view_.verticalScrollBar()->value() / view_.line_height(), top_line_before);
    EXPECT_EQ(view_.verticalScrollBar()->value() % view_.line_height(), 0);
    EXPECT_EQ(view_.verticalScrollBar()->singleStep(), view_.line_height());
}

TEST_F(EditorViewTest, ChangingTheFontKeepsTheHorizontalScrollPosition) {
    open(std::string(400, 'x'));
    view_.apply_settings(settings(14));
    view_.horizontalScrollBar()->setValue(50 * view_.char_width());
    view_.apply_settings(settings(28));
    EXPECT_EQ(view_.horizontalScrollBar()->value() / view_.char_width(), 50);
}

TEST_F(EditorViewTest, TheScrollRangeFollowsTheLineHeight) {
    open(std::string(200, '\n'));
    view_.apply_settings(settings(14));
    const int before = view_.verticalScrollBar()->maximum();
    view_.apply_settings(settings(40));
    EXPECT_GT(view_.verticalScrollBar()->maximum(), before);
}

TEST_F(EditorViewTest, AFontFamilyThatIsNotInstalledFallsBackToTheFixedFont) {
    open("abc");
    view_.apply_settings(settings(14, 4, true, "No Such Family Anvil, 'Neither This One'"));
    EXPECT_EQ(view_.font().family(), QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
}

TEST_F(EditorViewTest, AnInstalledFamilyInTheListIsUsedInstead) {
    const QStringList installed = QFontDatabase::families();
    if (installed.isEmpty()) {
        GTEST_SKIP() << "no fonts are installed";
    }
    open("abc");
    const std::string list =
        "'No Such Family Anvil', \"" + installed.first().toLower().toStdString() + "\", monospace";
    view_.apply_settings(settings(14, 4, true, list));
    EXPECT_EQ(view_.font().family(), installed.first());
}

TEST_F(EditorViewTest, MonospaceStandsForTheFixedFont) {
    const QStringList installed = QFontDatabase::families();
    if (installed.isEmpty()) {
        GTEST_SKIP() << "no fonts are installed";
    }
    open("abc");
    view_.apply_settings(
        settings(14, 4, true, "monospace, '" + installed.first().toStdString() + "'"));
    EXPECT_EQ(view_.font().family(), QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
}

TEST_F(EditorViewTest, TheTabSizeSetsTheWidthOfATabCharacter) {
    open("\tx");
    for (const int tab_size : {4, 8}) {
        view_.apply_settings(settings(14, tab_size));
        const qreal space = QFontMetricsF(view_.font()).horizontalAdvance(QLatin1Char(' '));
        EXPECT_NEAR(view_.cursor_rect(1).x() - view_.cursor_rect(0).x(), tab_size * space, 1)
            << tab_size;
    }
}

// A line long enough to be laid out in parts keeps the stops of its start.
TEST_F(EditorViewTest, TextAfterTabsFarAlongALineIsWhereSpacesWouldPutIt) {
    core::EditorSettings with = settings(14, 4);
    with.detect_indentation = false;
    view_.apply_settings(with);
    std::string tabbed;
    for (int i = 0; i < 1500; ++i) {
        tabbed += "ab\t";
    }
    open(tabbed + "x\n" + std::string(6000, ' ') + "x");
    const auto x_of = [&](std::size_t line) {
        return view_.cursor_rect(document_->text().line_end(line) - 1).x();
    };
    EXPECT_NEAR(x_of(0), x_of(1), 1);
}

// A wrapped row goes on with the stops of its line: a character after a tab is as many spaces from
// the start of its row as there are columns between them.
TEST_F(EditorViewTest, TabStopsOfAWrappedRowAreThoseOfItsLine) {
    core::EditorSettings with = settings(14, 8);
    with.detect_indentation = false;
    view_.apply_settings(with);
    std::string line;
    for (int i = 0; i < 12; ++i) {
        line += "abc\tde ";
    }
    open(line);
    view_.set_wrapping(EditorView::Wrapping::column, 21);
    QApplication::processEvents();
    const core::RowMap* rows = view_.rows();
    ASSERT_NE(rows, nullptr);
    ASSERT_GT(rows->row_count(), 3u);
    const qreal space = QFontMetricsF(view_.font()).horizontalAdvance(QLatin1Char(' '));
    std::size_t checked = 0;
    for (std::size_t row = 1; row < rows->row_count(); ++row) {
        const core::RowMap::Row part = rows->row(document_->text(), row);
        const std::size_t first = core::visible_column(line, part.begin, 8);
        for (std::size_t offset = part.begin + 1; offset < part.end; ++offset) {
            if (line[offset - 1] != '\t') {
                continue;
            }
            const std::size_t columns = core::visible_column(line, offset, 8) - first;
            EXPECT_NEAR(view_.cursor_rect(offset).x() - view_.cursor_rect(part.begin).x(),
                        static_cast<qreal>(columns) * space, 1)
                << "row " << row << " offset " << offset << " from column " << first;
            ++checked;
        }
    }
    EXPECT_GT(checked, 5u);
}

// A tab stop is a whole number of spaces from the start of the line, however many stops come
// before it and whatever text does.
TEST_F(EditorViewTest, TextAfterTabsIsWhereSpacesWouldPutIt) {
    for (const int tab_size : {2, 4, 8}) {
        for (const int size : {11, 13, 14, 17}) {
            core::EditorSettings with = settings(size, tab_size);
            with.detect_indentation = false;
            view_.apply_settings(with);
            const auto tab = static_cast<std::size_t>(tab_size);
            for (const std::size_t stops : {1u, 2u, 4u, 13u, 40u}) {
                const std::size_t columns = stops * tab;
                // Tabs alone, text that ends on a stop before a tab, and text short of one.
                const std::string tabs(stops, '\t');
                const std::string filled = std::string(columns - tab, 'a') + "\t";
                const std::string short_of_it = std::string(columns - 1, 'a') + "\t";
                const std::string spaces(columns, ' ');
                open(tabs + "x\n" + filled + "x\n" + short_of_it + "x\n" + spaces + "x");
                const auto x_of = [&](std::size_t line) {
                    return view_.cursor_rect(document_->text().line_end(line) - 1).x();
                };
                for (std::size_t line = 0; line < 3; ++line) {
                    EXPECT_NEAR(x_of(line), x_of(3), 1)
                        << "tab size " << tab_size << ", font " << size << ", " << stops
                        << " stops, line " << line;
                }
            }
        }
    }
}

TEST_F(EditorViewTest, TabInsertsSpacesUpToTheNextMultipleOfTheTabSize) {
    struct Case {
        int tab_size;
        std::string line;
        std::size_t caret;
        std::string expected;
    };
    for (const Case& c : std::vector<Case>{
             {4, "", 0, "    "},
             {4, "a", 1, "a   "},
             {4, "ab", 2, "ab  "},
             {4, "abc", 3, "abc "},
             {4, "abcd", 4, "abcd    "},
             {4, "abcde", 5, "abcde   "},
             {2, "a", 1, "a "},
             {2, "ab", 2, "ab  "},
             {8, "abc", 3, "abc     "},
             {1, "abc", 3, "abc "},
             {4, "\xC3\xA9", 2, "\xC3\xA9   "},
         }) {
        open(c.line);
        view_.apply_settings(settings(14, c.tab_size, true));
        view_.select_range(core::Selection::caret(c.caret));
        key(Qt::Key_Tab);
        EXPECT_EQ(text(), c.expected) << "tab size " << c.tab_size << ", line '" << c.line << "'";
    }
}

TEST_F(EditorViewTest, TabCountsATabCharacterAsAdvancingToTheNextTabStop) {
    open("\tab");
    core::EditorSettings spaces = settings(14, 4, true);
    // The text is indented with a tab, which detection would follow.
    spaces.detect_indentation = false;
    view_.apply_settings(spaces);
    view_.select_range(core::Selection::caret(3));
    key(Qt::Key_Tab);
    EXPECT_EQ(text(), "\tab  ");
}

TEST_F(EditorViewTest, TabCountsAWideCharacterAsTwoColumns) {
    open("\xE4\xB8\xAD");
    view_.apply_settings(settings(14, 4, true));
    view_.select_range(core::Selection::caret(3));
    key(Qt::Key_Tab);
    EXPECT_EQ(text(), "\xE4\xB8\xAD  ");
}

TEST_F(EditorViewTest, UpAndDownKeepTheVisibleColumnWithTheTabSizeOfTheSettings) {
    open("\ta\nabcdefghij");
    view_.apply_settings(settings(14, 8));
    view_.select_range(core::Selection::caret(1));
    key(Qt::Key_Down);
    EXPECT_EQ(primary(), core::Selection::caret(11));
    // A document shown after the settings were applied gets the tab size too.
    open("\ta\nabcdefghij");
    view_.select_range(core::Selection::caret(1));
    key(Qt::Key_Down);
    EXPECT_EQ(primary(), core::Selection::caret(11));
    view_.apply_settings(settings(14, 2));
    view_.select_range(core::Selection::caret(1));
    key(Qt::Key_Down);
    EXPECT_EQ(primary(), core::Selection::caret(5));
}

TEST_F(EditorViewTest, TabInsertsATabCharacterWhenSpacesAreTurnedOff) {
    for (const std::size_t caret : {0u, 1u, 2u, 3u}) {
        open("abc");
        view_.apply_settings(settings(14, 4, false));
        view_.select_range(core::Selection::caret(caret));
        key(Qt::Key_Tab);
        std::string expected = "abc";
        expected.insert(caret, "\t");
        EXPECT_EQ(text(), expected);
    }
}

TEST_F(EditorViewTest, TabFollowsTheLatestSettings) {
    open("");
    view_.apply_settings(settings(14, 2, false));
    view_.apply_settings(settings(14, 3, true));
    key(Qt::Key_Tab);
    EXPECT_EQ(text(), "   ");
}

TEST_F(EditorViewTest, ApplyingTheSameSettingsAgainKeepsTheExactScrollPosition) {
    std::string many;
    for (int i = 0; i < 200; ++i) {
        many += "line " + std::to_string(i) + "\n";
    }
    open(many);
    core::EditorSettings settings;
    settings.font_family = "monospace";
    settings.font_size = 14;
    view_.apply_settings(settings);
    view_.verticalScrollBar()->setValue(301);
    ASSERT_EQ(view_.verticalScrollBar()->value(), 301);

    view_.apply_settings(settings);
    EXPECT_EQ(view_.verticalScrollBar()->value(), 301);

    settings.font_size = 20;
    view_.apply_settings(settings);
    EXPECT_EQ(view_.verticalScrollBar()->value() % view_.line_height(), 0);
}

namespace {

// How far the pixel of the image nearest to the color is from it, the largest difference of a
// channel. Antialiased text may not contain the exact color.
int nearest(const QImage& image, const QRect& area, const QColor& color) {
    int best = 255;
    for (int y = std::max(0, area.top()); y <= std::min(image.height() - 1, area.bottom()); ++y) {
        for (int x = std::max(0, area.left()); x <= std::min(image.width() - 1, area.right());
             ++x) {
            const QColor pixel = image.pixelColor(x, y);
            best = std::min(best, std::max({std::abs(pixel.red() - color.red()),
                                            std::abs(pixel.green() - color.green()),
                                            std::abs(pixel.blue() - color.blue())}));
        }
    }
    return best;
}

QColor blended(const QColor& over, const QColor& under) {
    const double a = over.alphaF();
    return QColor(static_cast<int>(std::lround(over.red() * a + under.red() * (1 - a))),
                  static_cast<int>(std::lround(over.green() * a + under.green() * (1 - a))),
                  static_cast<int>(std::lround(over.blue() * a + under.blue() * (1 - a))));
}

bool close(const QColor& a, const QColor& b, int tolerance = 2) {
    return std::abs(a.red() - b.red()) <= tolerance &&
           std::abs(a.green() - b.green()) <= tolerance &&
           std::abs(a.blue() - b.blue()) <= tolerance;
}

} // namespace

TEST_F(EditorViewTest, PaintsWithTheColorsOfTheWorkbench) {
    WorkbenchColors colors(QApplication::palette());
    colors.set_colors({{"editor.background", QColor("#102030")},
                       {"editor.foreground", QColor("#ffffff")},
                       {"editorGutter.background", QColor("#0a0a0a")},
                       {"editor.lineHighlightBackground", QColor("#203040")},
                       {"editorLineNumber.foreground", QColor("#ff0000")},
                       {"editorLineNumber.activeForeground", QColor("#00ff00")},
                       {"editorCursor.foreground", QColor("#ffff00")}});
    view_.set_colors(&colors);
    open("one\ntwo\nthree");
    QApplication::processEvents();
    const QImage image = view_.viewport()->grab().toImage();

    const int right = image.width() - 5;
    const int line = view_.line_height();
    EXPECT_EQ(image.pixelColor(right, line * 2 + 2), QColor("#102030"));
    EXPECT_EQ(image.pixelColor(right, 2), QColor("#203040"));
    EXPECT_EQ(image.pixelColor(2, line + 2), QColor("#0a0a0a"));

    // The caret is drawn while the view has the focus.
    if (view_.hasFocus()) {
        EXPECT_EQ(image.pixelColor(view_.cursor_rect(0).x(), line / 2), QColor("#ffff00"));
    }

    const QRect gutter(0, 0, view_.cursor_rect(0).x() - 4, line * 3);
    EXPECT_LE(nearest(image, QRect(0, 0, gutter.width(), line), QColor("#00ff00")), 40);
    EXPECT_LE(nearest(image, QRect(0, line, gutter.width(), line), QColor("#ff0000")), 40);
    EXPECT_GT(nearest(image, QRect(0, line, gutter.width(), line), QColor("#00ff00")), 100);
    EXPECT_LE(
        nearest(image, QRect(view_.cursor_rect(0).x(), line * 2, 60, line), QColor("#ffffff")), 40);
}

TEST_F(EditorViewTest, ASelectionOfTheThemeIsDrawnWithItsAlpha) {
    WorkbenchColors colors(QApplication::palette());
    colors.set_colors({{"editor.background", QColor("#102030")},
                       {"editor.selectionBackground", QColor(0, 255, 0, 128)}});
    view_.set_colors(&colors);
    open("one\ntwo\nthree");
    key(Qt::Key_Right, Qt::ShiftModifier);
    key(Qt::Key_Right, Qt::ShiftModifier);
    key(Qt::Key_Right, Qt::ShiftModifier);
    QApplication::processEvents();
    const QImage image = view_.viewport()->grab().toImage();

    const QRect selected = view_.cursor_rect(1);
    const QColor shown = image.pixelColor(selected.x() + 2, selected.y() + 1);
    const QColor expected = blended(QColor(0, 255, 0, 128), QColor("#102030"));
    EXPECT_TRUE(close(shown, expected))
        << shown.name().toStdString() << " vs " << expected.name().toStdString();
    EXPECT_NE(shown, QColor(0, 255, 0));
}

TEST_F(
    EditorViewTest,
    TextUnderAThemedSelectionKeepsItsColorButUnderAPaletteSelectionTakesTheHighlightedTextColor) {
    QPalette palette = view_.palette();
    palette.setColor(QPalette::HighlightedText, QColor("#00ff00"));
    palette.setColor(QPalette::Highlight, QColor("#000000"));
    view_.setPalette(palette);
    WorkbenchColors colors(view_.palette());
    view_.set_colors(&colors);
    open("one two three");
    key(Qt::Key_Right, Qt::ShiftModifier);
    key(Qt::Key_Right, Qt::ShiftModifier);
    key(Qt::Key_Right, Qt::ShiftModifier);
    QApplication::processEvents();
    const QRect selected(view_.cursor_rect(0).x(), 0,
                         view_.cursor_rect(3).x() - view_.cursor_rect(0).x(), view_.line_height());

    // No theme sets the selection: the palette's highlighted text color is used.
    QImage image = view_.viewport()->grab().toImage();
    EXPECT_LE(nearest(image, selected, QColor("#00ff00")), 40);

    colors.set_colors({{"editor.foreground", QColor("#ffffff")},
                       {"editor.selectionBackground", QColor("#000000")}});
    QApplication::processEvents();
    image = view_.viewport()->grab().toImage();
    EXPECT_LE(nearest(image, selected, QColor("#ffffff")), 40);
    EXPECT_GT(nearest(image, selected, QColor("#00ff00")), 100);
}

TEST_F(EditorViewTest, FindMatchesAreDrawnWithTheThemesFindColorsAndTheCurrentOneStandsOut) {
    WorkbenchColors colors(QApplication::palette());
    colors.set_colors({{"editor.background", QColor("#102030")},
                       {"editor.selectionBackground", QColor(0, 0, 0, 0)},
                       {"editor.findMatchBackground", QColor("#ff0000")},
                       {"editor.findMatchHighlightBackground", QColor("#0000ff")}});
    view_.set_colors(&colors);
    open("aa bbb cc ddd");
    view_.set_highlights({{3, 6}, {10, 13}});
    view_.select_range({3, 6});
    QApplication::processEvents();
    const QImage image = view_.viewport()->grab().toImage();

    const QRect current = view_.cursor_rect(4);
    const QRect other = view_.cursor_rect(11);
    EXPECT_EQ(image.pixelColor(current.x() + 2, current.y() + 1), QColor("#ff0000"));
    EXPECT_EQ(image.pixelColor(other.x() + 2, other.y() + 1), QColor("#0000ff"));
}

namespace {

class PaintCounter : public QObject {
public:
    int paints = 0;
    // The area that the paints asked to redraw, together.
    QRegion painted;

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Paint) {
            ++paints;
            painted += static_cast<QPaintEvent*>(event)->region();
        }
        return false;
    }
};

} // namespace

TEST_F(EditorViewTest, ChangingTheColorsSchedulesARepaint) {
    WorkbenchColors colors(QApplication::palette());
    view_.set_colors(&colors);
    open("text");
    QApplication::processEvents();
    PaintCounter counter;
    view_.viewport()->installEventFilter(&counter);

    colors.set_colors({{"editor.background", QColor("#334455")}});
    QApplication::processEvents();
    EXPECT_GE(counter.paints, 1);

    view_.set_colors(nullptr);
    QApplication::processEvents();
    counter.paints = 0;
    colors.set_colors({{"editor.background", QColor("#554433")}});
    QApplication::processEvents();
    EXPECT_EQ(counter.paints, 0);
}

TEST_F(EditorViewTest, ChangingTheColorsRepaintsAndTakingThemAwayReturnsToThePalette) {
    WorkbenchColors colors(QApplication::palette());
    view_.set_colors(&colors);
    open("text");
    colors.set_colors({{"editor.background", QColor("#334455")}});
    QApplication::processEvents();
    QImage image = view_.viewport()->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() - 5, image.height() - 5), QColor("#334455"));

    colors.set_colors({{"editor.background", QColor("#554433")}});
    QApplication::processEvents();
    image = view_.viewport()->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() - 5, image.height() - 5), QColor("#554433"));

    view_.set_colors(nullptr);
    QApplication::processEvents();
    image = view_.viewport()->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() - 5, image.height() - 5),
              view_.palette().color(QPalette::Base));
}

namespace {

class RenderWhitespaceTest : public EditorViewTest {
protected:
    static constexpr const char* mark_color = "#00ff00";

    void SetUp() override {
        colors_.set_colors({{"editor.background", QColor("#000000")},
                            {"editor.foreground", QColor("#ffffff")},
                            {"editor.selectionBackground", QColor("#000080")},
                            {"editor.lineHighlightBackground", QColor("#000000")},
                            {"editorGutter.background", QColor("#000000")},
                            {"editorLineNumber.foreground", QColor("#888888")},
                            {"editorLineNumber.activeForeground", QColor("#888888")},
                            {"editorCursor.foreground", QColor("#ffffff")},
                            {"editorWhitespace.foreground", QColor(mark_color)}});
        view_.set_colors(&colors_);
        core::EditorSettings settings;
        settings.font_family = "monospace";
        settings.font_size = 14;
        view_.apply_settings(settings);
    }

    void use(core::RenderWhitespace mode, bool control_characters = true) {
        core::EditorSettings settings;
        settings.font_family = "monospace";
        settings.font_size = 14;
        settings.render_whitespace = mode;
        settings.render_control_characters = control_characters;
        view_.apply_settings(settings);
        QApplication::processEvents();
    }

    // The columns of the first line that have a green mark inside their cell.
    std::vector<std::size_t> marked_columns(std::size_t columns, std::size_t first = 0) {
        const QImage image = view_.viewport()->grab().toImage();
        std::vector<std::size_t> marked;
        for (std::size_t column = first; column < columns; ++column) {
            const QRect from = view_.cursor_rect(column);
            const QRect to = view_.cursor_rect(column + 1);
            if (count_pixels(
                    image, QRect(from.x(), 0, std::max(to.x() - from.x(), 1), view_.line_height()),
                    [](const QColor& c) {
                        return c.green() > 150 && c.red() < 100 && c.blue() < 100;
                    }) > 0) {
                marked.push_back(column);
            }
        }
        return marked;
    }

    template <class Match>
    static int count_pixels(const QImage& image, const QRect& area, Match match) {
        int count = 0;
        for (int y = area.top(); y <= area.bottom() && y < image.height(); ++y) {
            for (int x = area.left(); x <= area.right() && x < image.width(); ++x) {
                count += match(image.pixelColor(x, y)) ? 1 : 0;
            }
        }
        return count;
    }

    WorkbenchColors colors_{QApplication::palette()};
};

using Columns = std::vector<std::size_t>;

TEST_F(RenderWhitespaceTest, EachModeMarksTheSpacesAndTabsThatVSCodeMarks) {
    open("a b  c\t");
    set_selections({core::Selection{0, 5}});
    use(core::RenderWhitespace::none);
    EXPECT_EQ(marked_columns(7), Columns{});
    use(core::RenderWhitespace::all);
    EXPECT_EQ(marked_columns(7), (Columns{1, 3, 4, 6}));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        view_.viewport()->grab().save(QString::fromUtf8(directory) + "/render_whitespace.png");
    }
    use(core::RenderWhitespace::boundary);
    EXPECT_EQ(marked_columns(7), (Columns{3, 4, 6}));
    use(core::RenderWhitespace::trailing);
    EXPECT_EQ(marked_columns(7), (Columns{6}));
    use(core::RenderWhitespace::selection);
    EXPECT_EQ(marked_columns(7), (Columns{1, 3, 4}));
}

TEST_F(RenderWhitespaceTest, SelectionMarksFollowTheSelection) {
    open("a b c d");
    use(core::RenderWhitespace::selection);
    set_selections({core::Selection{3, 3}});
    EXPECT_EQ(marked_columns(7), Columns{});
    set_selections({core::Selection{0, 4}});
    EXPECT_EQ(marked_columns(7), (Columns{1, 3}));
    set_selections({core::Selection{0, 2}, core::Selection{4, 7}});
    EXPECT_EQ(marked_columns(7), (Columns{1, 5}));
}

TEST_F(RenderWhitespaceTest, TheMarksTakeTheColorOfTheWhitespaceKey) {
    open("a b");
    use(core::RenderWhitespace::all);
    ASSERT_EQ(marked_columns(3), Columns{1});
    colors_.set_colors({{"editorWhitespace.foreground", QColor("#ff00ff")}});
    QApplication::processEvents();
    EXPECT_EQ(marked_columns(3), Columns{});
}

TEST_F(RenderWhitespaceTest, MarksAreDrawnFarToTheRightOfALongLine) {
    open(std::string(300, 'x') + "  " + std::string(300, 'y'));
    use(core::RenderWhitespace::all);
    const int character = view_.cursor_rect(1).x() - view_.cursor_rect(0).x();
    view_.horizontalScrollBar()->setValue(character * 300 - 100);
    QApplication::processEvents();
    EXPECT_EQ(marked_columns(304, 296), (Columns{300, 301}));
}

TEST_F(RenderWhitespaceTest, ControlCharactersAreDrawnAsSymbolsOnRed) {
    open(std::string("a\x01") + "b\x7f" + "\tc");
    const auto red_cells = [&] {
        const QImage image = view_.viewport()->grab().toImage();
        Columns cells;
        for (std::size_t column = 0; column < 6; ++column) {
            const QRect from = view_.cursor_rect(column);
            const QRect to = view_.cursor_rect(column + 1);
            if (count_pixels(
                    image,
                    QRect(from.x() + 2, 0, std::max(to.x() - from.x() - 4, 1), view_.line_height()),
                    [](const QColor& c) {
                        return c.red() > 120 && c.red() < 180 && c.green() < 30;
                    }) > 0) {
                cells.push_back(column);
            }
        }
        return cells;
    };
    use(core::RenderWhitespace::none, true);
    EXPECT_EQ(red_cells(), (Columns{1, 3}));
    use(core::RenderWhitespace::none, false);
    EXPECT_EQ(red_cells(), Columns{});
}

// Marking only the columns in view costs a few times what painting the text does. Marking every
// column of the line, in view or not, costs tens of times as much, so the limit sits between the
// two with room for the speed of the machine. The time is the CPU time of the process, which a
// busy machine does not stretch the way it stretches the time of a clock.
TEST_F(RenderWhitespaceTest, MarkingEveryCharacterOfLongLinesStaysCheap) {
    std::string text;
    for (int line = 0; line < 60; ++line) {
        text += std::string(4000, ' ') + "x\n";
    }
    open(text);
    view_.resize(1000, 900);
    const auto paint = [&](core::RenderWhitespace mode) {
        use(mode);
        auto best = std::numeric_limits<std::clock_t>::max();
        for (int round = 0; round < 7; ++round) {
            const std::clock_t start = std::clock();
            view_.viewport()->grab();
            best = std::min(best, std::clock() - start);
        }
        return static_cast<double>(best) / CLOCKS_PER_SEC;
    };
    view_.horizontalScrollBar()->setValue(view_.horizontalScrollBar()->maximum());
    const double without = paint(core::RenderWhitespace::none);
    const double with = paint(core::RenderWhitespace::all);
    EXPECT_LT(with, without * 12 + 0.02)
        << "CPU time without marks: " << without * 1e6 << " us, with: " << with * 1e6 << " us";
}

} // namespace

namespace {

// Gives the words of a document the scopes of a table, as a highlighter that is not a parser.
class FakeHighlighter : public core::Highlighter {
public:
    FakeHighlighter(std::shared_ptr<core::Document> document,
                    std::map<std::string, std::string> scopes)
        : document_(std::move(document)), scopes_(std::move(scopes)) {}

    std::vector<core::HighlightSpan> spans(std::size_t line) const override {
        asked_.push_back(line);
        std::vector<core::HighlightSpan> spans;
        const std::string text = document_->text().line(line);
        for (const auto& [word, scope] : scopes_) {
            for (std::size_t at = text.find(word); at != std::string::npos;
                 at = text.find(word, at + word.size())) {
                spans.push_back({at, at + word.size(), scope});
            }
        }
        std::ranges::sort(spans, {}, &core::HighlightSpan::begin);
        return spans;
    }
    std::string_view root_scope() const override {
        return "source.fake";
    }
    std::uint64_t version() const override {
        return version_;
    }
    void bump() {
        ++version_;
    }
    void set_scopes(std::map<std::string, std::string> scopes) {
        scopes_ = std::move(scopes);
    }
    // The lines that were asked for since the last `clear_asked`.
    mutable std::vector<std::size_t> asked_;
    void clear_asked() const {
        asked_.clear();
    }

private:
    std::shared_ptr<core::Document> document_;
    std::map<std::string, std::string> scopes_;
    std::uint64_t version_ = 1;
};

const char* const syntax_rules = R"j([
    {"settings": {"foreground": "#d4d4d4"}},
    {"scope": "keyword.control", "settings": {"foreground": "#ff0000"}},
    {"scope": "string", "settings": {"foreground": "#00ff00", "fontStyle": "italic"}},
    {"scope": "markup.underline", "settings": {"foreground": "#0000ff", "fontStyle": "underline"}},
    {"scope": "invalid", "settings": {"foreground": "#ffff00", "background": "#303030"}}
])j";

std::shared_ptr<const core::TokenTheme> token_theme_of(const char* rules) {
    return std::make_shared<const core::TokenTheme>(
        core::TokenTheme::from_json(nlohmann::json::parse(rules)));
}

class SyntaxHighlightingTest : public EditorViewTest {
protected:
    void SetUp() override {
        colors_.set_colors({{"editor.background", QColor("#000000")},
                            {"editor.foreground", QColor("#ffffff")},
                            {"editor.selectionBackground", QColor("#000080")},
                            {"editor.lineHighlightBackground", QColor("#000000")},
                            {"editorGutter.background", QColor("#000000")},
                            {"editorLineNumber.foreground", QColor("#888888")},
                            {"editorLineNumber.activeForeground", QColor("#888888")},
                            {"editorCursor.foreground", QColor("#000000")}});
        colors_.set_token_theme(token_theme_of(syntax_rules));
        view_.set_colors(&colors_);
        core::EditorSettings settings;
        settings.font_family = "monospace";
        settings.font_size = 14;
        view_.apply_settings(settings);
    }

    void highlight(std::map<std::string, std::string> scopes) {
        highlighter_ = std::make_shared<FakeHighlighter>(document_, std::move(scopes));
        view_.set_highlighter(highlighter_);
        QApplication::processEvents();
    }

    QImage painted() {
        QApplication::processEvents();
        return view_.viewport()->grab().toImage();
    }

    // The pixels in the cells of the columns [from, to) of the first line that match.
    template <class Match>
    int count_in(const QImage& image, std::size_t from, std::size_t to, Match match) {
        const QRect begin = view_.cursor_rect(from);
        const QRect end = view_.cursor_rect(to);
        int count = 0;
        for (int y = 0; y < view_.line_height() && y < image.height(); ++y) {
            for (int x = begin.x(); x < end.x() && x < image.width(); ++x) {
                count += match(image.pixelColor(x, y)) ? 1 : 0;
            }
        }
        return count;
    }

    static bool is_red(const QColor& c) {
        return c.red() > 200 && c.green() < 80 && c.blue() < 80;
    }
    static bool is_green(const QColor& c) {
        return c.green() > 200 && c.red() < 80 && c.blue() < 80;
    }
    static bool is_white(const QColor& c) {
        return c.red() > 200 && c.green() > 200 && c.blue() > 200;
    }

    WorkbenchColors colors_{QApplication::palette()};
    std::shared_ptr<FakeHighlighter> highlighter_;
};

} // namespace

TEST_F(SyntaxHighlightingTest, TheTextOfAScopeTakesItsColorAndTheRestKeepsTheEditorsForeground) {
    open("let name = 'hi';");
    highlight({{"let", "keyword.control.fake"}, {"'hi'", "string.quoted.fake"}});
    const QImage image = painted();
    EXPECT_GT(count_in(image, 0, 3, is_red), 10) << "the keyword";
    EXPECT_EQ(count_in(image, 0, 3, is_white), 0);
    EXPECT_GT(count_in(image, 11, 15, is_green), 10) << "the string";
    EXPECT_GT(count_in(image, 4, 8, is_white), 10) << "a word with no scope";
    EXPECT_EQ(count_in(image, 4, 8, is_red), 0);
}

TEST_F(SyntaxHighlightingTest, RendersAHighlightedSample) {
    colors_.set_token_theme(token_theme_of(R"j([
        {"settings": {"foreground": "#d4d4d4"}},
        {"scope": "keyword.control", "settings": {"foreground": "#c586c0"}},
        {"scope": "storage.type", "settings": {"foreground": "#569cd6"}},
        {"scope": "entity.name.function", "settings": {"foreground": "#dcdcaa"}},
        {"scope": "string", "settings": {"foreground": "#ce9178", "fontStyle": "italic"}},
        {"scope": "constant.numeric", "settings": {"foreground": "#b5cea8"}},
        {"scope": "markup.underline", "settings": {"foreground": "#3794ff", "fontStyle": "underline"}}])j"));
    open("int main() {\n    if (argc > 1) return 42;\n    puts(\"hello\");\n    // see docs\n}\n");
    highlight({{"int", "storage.type.fake"},
               {"main", "entity.name.function.fake"},
               {"puts", "entity.name.function.fake"},
               {"if", "keyword.control.fake"},
               {"return", "keyword.control.fake"},
               {"\"hello\"", "string.quoted.fake"},
               {"42", "constant.numeric.fake"},
               {"docs", "markup.underline.fake"}});
    const QImage image = painted();
    EXPECT_GT(image.width(), 100);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/editor_view_syntax.png");
    }
}

TEST_F(SyntaxHighlightingTest, NoHighlighterShowsPlainText) {
    open("let name = 'hi';");
    const QImage image = painted();
    EXPECT_EQ(count_in(image, 0, 3, is_red), 0);
    EXPECT_GT(count_in(image, 0, 3, is_white), 10);
}

TEST_F(SyntaxHighlightingTest, ARuleThatHasNoColorForAScopeLeavesTheEditorsForeground) {
    open("let");
    highlight({{"let", "storage.type.fake"}});
    EXPECT_GT(count_in(painted(), 0, 3, is_white), 10);
}

TEST_F(SyntaxHighlightingTest, ItalicUnderlineAndABackgroundComeFromTheFontStyleAndTheRule) {
    open("see link and bad");
    highlight({{"link", "markup.underline.fake"}, {"bad", "invalid.fake"}});
    const QImage image = painted();
    const auto blue = [](const QColor& c) { return c.blue() > 200 && c.red() < 80; };
    // Under the text of the underlined word there is a line of its color, which plain words lack.
    int underline_rows = 0;
    for (int y = view_.line_height() / 2; y < view_.line_height(); ++y) {
        int blue_in_row = 0;
        for (int x = view_.cursor_rect(4).x(); x < view_.cursor_rect(8).x(); ++x) {
            blue_in_row += blue(image.pixelColor(x, y)) ? 1 : 0;
        }
        underline_rows +=
            blue_in_row >= 3 * (view_.cursor_rect(8).x() - view_.cursor_rect(4).x()) / 4;
    }
    EXPECT_GE(underline_rows, 1);
    // The background of a rule fills the cells of its word.
    const QRect cell = view_.cursor_rect(13);
    EXPECT_EQ(image.pixelColor(cell.x() + 1, 1), QColor("#303030"));
    EXPECT_EQ(image.pixelColor(view_.cursor_rect(9).x() + 1, 1), QColor("#000000"));
}

TEST_F(SyntaxHighlightingTest, ItalicChangesHowTheTextIsDrawn) {
    open("'hi hi hi'");
    highlight({{"'hi hi hi'", "string.quoted.fake"}});
    const QImage italic = painted();
    colors_.set_token_theme(token_theme_of(R"j([
        {"settings": {"foreground": "#d4d4d4"}},
        {"scope": "string", "settings": {"foreground": "#00ff00"}}])j"));
    const QImage upright = painted();
    EXPECT_NE(italic, upright);
    EXPECT_GT(count_in(upright, 0, 10, is_green), 10);
}

TEST_F(SyntaxHighlightingTest, ASelectionChangesTheBackgroundAndKeepsTheSyntaxColor) {
    open("let name = 'hi';");
    highlight({{"let", "keyword.control.fake"}});
    set_selections({{0, 3}});
    const QImage image = painted();
    const auto selection = [](const QColor& c) { return c.blue() > 100 && c.red() < 30; };
    EXPECT_GT(count_in(image, 0, 3, selection), 100) << "the selection background";
    EXPECT_GT(count_in(image, 0, 3, is_red), 10) << "the keyword keeps its color";
    EXPECT_EQ(count_in(image, 0, 3, is_white), 0);
}

TEST_F(SyntaxHighlightingTest, ASelectionForegroundColorsSelectedTextOverItsSyntaxColor) {
    colors_.set_colors({{"editor.background", QColor("#000000")},
                        {"editor.foreground", QColor("#ffffff")},
                        {"editor.selectionBackground", QColor("#ffffff")},
                        {"editor.selectionForeground", QColor("#000000")},
                        {"editor.lineHighlightBackground", QColor("#000000")},
                        {"editorCursor.foreground", QColor("#000000")}});
    colors_.set_token_theme(token_theme_of(syntax_rules));
    open("MMMM MMMM");
    highlight({{"MMMM", "keyword.control"}});
    view_.select_range({0, 4});
    QApplication::processEvents();
    const QImage image = view_.viewport()->grab().toImage();
    const auto area = [&](std::size_t from, std::size_t to) {
        const QRect first = view_.cursor_rect(from);
        return QRect(first.x() + 2, first.y(), view_.cursor_rect(to).x() - first.x() - 4,
                     view_.line_height());
    };
    // The selected word is black on white, with nothing of the red of its scope.
    EXPECT_LE(nearest(image, area(0, 4), QColor("#000000")), 40);
    // Not 0, since smoothing by subpixel gives the edges of black on white colors of their own.
    EXPECT_GT(nearest(image, area(0, 4), QColor("#ff0000")), 60);
    // The word beside it keeps its color.
    EXPECT_LE(nearest(image, area(5, 9), QColor("#ff0000")), 60);
}

TEST_F(SyntaxHighlightingTest, ANewTokenThemePaintsOnceAndTheNewColorShows) {
    open("let");
    highlight({{"let", "keyword.control.fake"}});
    painted();
    PaintCounter counter;
    view_.viewport()->installEventFilter(&counter);
    colors_.set_token_theme(token_theme_of(R"j([
        {"settings": {"foreground": "#d4d4d4"}},
        {"scope": "keyword.control", "settings": {"foreground": "#00ff00"}}])j"));
    QApplication::processEvents();
    EXPECT_EQ(counter.paints, 1);
    const QImage image = painted();
    EXPECT_GT(count_in(image, 0, 3, is_green), 10);
    EXPECT_EQ(count_in(image, 0, 3, is_red), 0);
}

TEST_F(SyntaxHighlightingTest, RefreshingPaintsOnlyWhenTheHighlighterHasNewSpans) {
    open("let");
    highlight({{"let", "keyword.control.fake"}});
    painted();
    PaintCounter counter;
    view_.viewport()->installEventFilter(&counter);
    view_.refresh_highlighting();
    QApplication::processEvents();
    EXPECT_EQ(counter.paints, 0);

    highlighter_->set_scopes({{"let", "string.fake"}});
    highlighter_->bump();
    view_.refresh_highlighting();
    view_.refresh_highlighting();
    QApplication::processEvents();
    EXPECT_EQ(counter.paints, 1);
}

TEST_F(SyntaxHighlightingTest, ANewVersionWithTheSameSpansPaintsNothing) {
    open("let x");
    highlight({{"let", "keyword.control.fake"}});
    painted();
    PaintCounter counter;
    view_.viewport()->installEventFilter(&counter);
    highlighter_->bump();
    view_.refresh_highlighting();
    QApplication::processEvents();
    EXPECT_EQ(counter.paints, 0);
}

TEST_F(SyntaxHighlightingTest, RefreshingPaintsOnlyTheLinesWhoseSpansChanged) {
    open("let a\nif b\nlet c\nlet d");
    highlight({{"let", "keyword.control.fake"}, {"if", "string.fake"}});
    painted();
    PaintCounter counter;
    view_.viewport()->installEventFilter(&counter);

    highlighter_->set_scopes({{"let", "keyword.control.fake"}, {"if", "invalid.fake"}});
    highlighter_->bump();
    view_.refresh_highlighting();
    QApplication::processEvents();

    ASSERT_EQ(counter.paints, 1);
    const QRect changed = counter.painted.boundingRect();
    EXPECT_EQ(changed.top(), view_.line_height());
    EXPECT_EQ(changed.height(), view_.line_height());
}

TEST_F(SyntaxHighlightingTest, TheLinesThatChangedAreThoseOfTheSpansLastLaidOut) {
    open("let a\nlet b\nlet c");
    highlight({{"let", "keyword.control.fake"}});
    painted();
    PaintCounter counter;
    view_.viewport()->installEventFilter(&counter);

    highlighter_->set_scopes({{"let", "string.fake"}});
    highlighter_->bump();
    view_.refresh_highlighting();
    QApplication::processEvents();
    EXPECT_EQ(counter.painted.boundingRect().height(), 3 * view_.line_height());
}

TEST_F(SyntaxHighlightingTest, OnlyTheLinesInViewAreAskedForSpans) {
    std::string text;
    for (int line = 0; line < 50000; ++line) {
        text += "let x = 1;\n";
    }
    open(text);
    highlight({{"let", "keyword.control.fake"}});
    painted();
    ASSERT_FALSE(highlighter_->asked_.empty());
    const std::size_t visible =
        static_cast<std::size_t>(view_.viewport()->height() / view_.line_height()) + 2;
    EXPECT_LE(*std::ranges::max_element(highlighter_->asked_), visible);
    highlighter_->clear_asked();
    view_.verticalScrollBar()->setValue(view_.line_height() * 30000);
    painted();
    EXPECT_GE(*std::ranges::min_element(highlighter_->asked_), 29999U);
    EXPECT_LE(*std::ranges::max_element(highlighter_->asked_), 30000U + visible);
}

TEST_F(SyntaxHighlightingTest,
       APaintAsksForTheSpansOfEachLineInViewAtMostTwiceWhateverTheDocument) {
    // The cost of highlighting is the spans of the lines in view, so what is counted is the lines
    // that are asked for, not the time, which depends on the machine.
    const auto asked_while_painting = [&](const std::string& text) {
        open(text);
        highlight({{"let", "keyword.control.fake"}});
        highlighter_->clear_asked();
        view_.set_highlighter(highlighter_); // drops the layouts, so the paint asks for the spans
        view_.viewport()->grab();
        std::map<std::size_t, int> times;
        for (const std::size_t line : highlighter_->asked_) {
            ++times[line];
        }
        return times;
    };

    std::string many_lines;
    for (int line = 0; line < 50000; ++line) {
        many_lines += "let x = 1;\n";
    }
    const auto lines = asked_while_painting(many_lines);
    const std::size_t visible =
        static_cast<std::size_t>(view_.viewport()->height() / view_.line_height()) + 2;
    EXPECT_LE(lines.size(), visible);
    for (const auto& [line, times] : lines) {
        EXPECT_LE(times, 2) << "line " << line;
    }

    std::string one_long_line;
    for (int word = 0; word < 12000; ++word) {
        one_long_line += "let x ";
    }
    const auto long_line = asked_while_painting(one_long_line);
    EXPECT_EQ(long_line.size(), 1U);
    EXPECT_LE(long_line.at(0), 2);
}

TEST_F(SyntaxHighlightingTest, SpansThatChangeOnOneLineLayThatLineOutAgain) {
    open("let a\nlet b\nlet c");
    highlight({{"let", "keyword.control.fake"}});
    painted();
    const std::size_t before = view_.layouts_built();

    highlighter_->set_scopes({{"let", "keyword.control.fake"}, {"b", "string.quoted.fake"}});
    highlighter_->bump();
    view_.refresh_highlighting();
    const QImage image = painted();

    EXPECT_EQ(view_.layouts_built() - before, 1U);
    const std::size_t b = document_->text().offset_at({1, 4});
    const QRect cell = view_.cursor_rect(b);
    int green = 0;
    for (int y = cell.y(); y < cell.y() + view_.line_height(); ++y) {
        for (int x = cell.x(); x < cell.x() + view_.char_width(); ++x) {
            green += is_green(image.pixelColor(x, y)) ? 1 : 0;
        }
    }
    EXPECT_GT(green, 3);
}

TEST_F(SyntaxHighlightingTest, LayoutsOutOfViewAreMadeAgainFromTheNewSpans) {
    std::string text;
    for (int line = 0; line < 100; ++line) {
        text += "let a\n";
    }
    open(text);
    highlight({{"let", "keyword.control.fake"}});
    painted();
    view_.verticalScrollBar()->setValue(view_.verticalScrollBar()->maximum());
    painted();

    highlighter_->set_scopes({{"let", "string.quoted.fake"}});
    highlighter_->bump();
    view_.refresh_highlighting();
    view_.verticalScrollBar()->setValue(0);
    const QImage image = painted();
    EXPECT_GT(count_in(image, 0, 3, is_green), 10);
    EXPECT_EQ(count_in(image, 0, 3, is_red), 0);
}

TEST_F(SyntaxHighlightingTest, ANewHighlighterColorsTheCachedLayoutsAgain) {
    open("let name = 'hi';");
    highlight({{"let", "keyword.control.fake"}});
    EXPECT_GT(count_in(painted(), 0, 3, is_red), 10);

    highlight({{"let", "string.quoted.fake"}});
    const QImage image = painted();
    EXPECT_GT(count_in(image, 0, 3, is_green), 10);
    EXPECT_EQ(count_in(image, 0, 3, is_red), 0);
}

TEST_F(SyntaxHighlightingTest, OtherColorsAreShownInsteadOfTheCachedLayouts) {
    open("let name = 'hi';");
    highlight({{"let", "keyword.control.fake"}});
    EXPECT_GT(count_in(painted(), 0, 3, is_red), 10);

    WorkbenchColors other(QApplication::palette());
    other.set_token_theme(token_theme_of(R"j([
        {"settings": {"foreground": "#d4d4d4"}},
        {"scope": "keyword.control", "settings": {"foreground": "#00ff00"}}])j"));
    view_.set_colors(&other);
    EXPECT_GT(count_in(painted(), 0, 3, is_green), 10);
    view_.set_colors(&colors_);
}

TEST_F(SyntaxHighlightingTest, ANewTokenThemeColorsTheCachedLayoutsAgain) {
    open("let name = 'hi';");
    highlight({{"let", "keyword.control.fake"}});
    EXPECT_GT(count_in(painted(), 0, 3, is_red), 10);

    colors_.set_token_theme(token_theme_of(R"j([
        {"settings": {"foreground": "#d4d4d4"}},
        {"scope": "keyword.control", "settings": {"foreground": "#00ff00"}}])j"));
    const QImage image = painted();
    EXPECT_GT(count_in(image, 0, 3, is_green), 10);
    EXPECT_EQ(count_in(image, 0, 3, is_red), 0);
}

namespace {

class MouseSelectionTest : public EditorViewTest {
protected:
    static constexpr const char* text_ = "abcdefgh\nab\nabcdefgh\nabcdefgh";

    void use(core::MultiCursorModifier modifier, bool column_selection = false) {
        core::EditorSettings settings;
        settings.font_family = "monospace";
        settings.font_size = 14;
        settings.multi_cursor_modifier = modifier;
        settings.column_selection = column_selection;
        view_.apply_settings(settings);
    }

    // The center of the cell of `column` on `line`, taking the width from the first line, which is
    // longer than any column used.
    QPoint at(int line, int column) const {
        const QRect cell = view_.cursor_rect(static_cast<std::size_t>(column));
        return {cell.x() + 1, line * view_.line_height() + view_.line_height() / 2 -
                                  view_.verticalScrollBar()->value()};
    }

    void drag(QPoint from, QPoint to, Qt::KeyboardModifiers modifiers) {
        mouse(QEvent::MouseButtonPress, from, modifiers);
        mouse(QEvent::MouseMove, to, modifiers);
        mouse(QEvent::MouseButtonRelease, to, modifiers);
    }

    std::vector<core::Selection> selections() const {
        return document_->selections().all();
    }
};

using Selections = std::vector<core::Selection>;

TEST_F(MouseSelectionTest, ShiftAltDragSelectsARectangleOneSelectionPerLine) {
    open(text_);
    use(core::MultiCursorModifier::alt);
    click(2);
    drag(at(0, 2), at(3, 5), Qt::AltModifier | Qt::ShiftModifier);
    // The line "ab" ends before the rectangle, so its selection is clamped to the end of the line.
    EXPECT_EQ(selections(), (Selections{{2, 5}, {11, 11}, {14, 17}, {23, 26}}));
    EXPECT_EQ(document_->selections().primary_index(), 3u) << "the line of the pointer";
}

TEST_F(MouseSelectionTest, TheRectangleFollowsThePointerUpAndToTheLeft) {
    open(text_);
    use(core::MultiCursorModifier::alt);
    click(18);
    drag(at(2, 6), at(0, 3), Qt::AltModifier | Qt::ShiftModifier);
    EXPECT_EQ(selections(), (Selections{{6, 3}, {11, 11}, {18, 15}}));
    EXPECT_EQ(document_->selections().primary_index(), 0u);
}

TEST_F(MouseSelectionTest, ShiftAltClickGrowsTheRectangleFromTheCaret) {
    open(text_);
    use(core::MultiCursorModifier::alt);
    click(2);
    mouse(QEvent::MouseButtonPress, at(2, 4), Qt::AltModifier | Qt::ShiftModifier);
    mouse(QEvent::MouseButtonRelease, at(2, 4), Qt::AltModifier | Qt::ShiftModifier);
    EXPECT_EQ(selections(), (Selections{{2, 4}, {11, 11}, {14, 16}}));
}

TEST_F(MouseSelectionTest, AltClickAddsACursorAndDraggingExtendsIt) {
    open(text_);
    use(core::MultiCursorModifier::alt);
    click(1);
    drag(at(2, 1), at(2, 4), Qt::AltModifier);
    EXPECT_EQ(selections(), (Selections{{1, 1}, {13, 16}}));
}

TEST_F(MouseSelectionTest, WithCtrlCmdAsTheModifierCtrlClickAddsACursorAndAltClickDoesNot) {
    open(text_);
    use(core::MultiCursorModifier::ctrl_cmd);
    click(1);
    click(14, Qt::ControlModifier);
    EXPECT_EQ(selections(), (Selections{{1, 1}, {14, 14}}));
    click(5, Qt::AltModifier);
    EXPECT_EQ(selections(), (Selections{{5, 5}})) << "a plain click";
}

TEST_F(MouseSelectionTest, WithCtrlCmdAsTheModifierAltDragSelectsARectangle) {
    open(text_);
    use(core::MultiCursorModifier::ctrl_cmd);
    drag(at(0, 2), at(2, 4), Qt::AltModifier);
    EXPECT_EQ(selections(), (Selections{{2, 4}, {11, 11}, {14, 16}}));
}

TEST_F(MouseSelectionTest, WithCtrlCmdAsTheModifierShiftAltDragSelectsARectangleToo) {
    open(text_);
    use(core::MultiCursorModifier::ctrl_cmd);
    click(2);
    drag(at(0, 2), at(2, 4), Qt::AltModifier | Qt::ShiftModifier);
    EXPECT_EQ(selections(), (Selections{{2, 4}, {11, 11}, {14, 16}}));
}

TEST_F(MouseSelectionTest, TheModifierAndAnotherModifierTogetherDoNothing) {
    open(text_);
    use(core::MultiCursorModifier::alt);
    click(3);
    click(14, Qt::AltModifier | Qt::ControlModifier);
    EXPECT_EQ(selections(), (Selections{{3, 3}}));
}

TEST_F(MouseSelectionTest, InColumnSelectionModeAPlainDragSelectsARectangle) {
    open(text_);
    use(core::MultiCursorModifier::alt, true);
    drag(at(0, 1), at(3, 4), Qt::NoModifier);
    EXPECT_EQ(selections(), (Selections{{1, 4}, {10, 11}, {13, 16}, {22, 25}}));
}

TEST_F(MouseSelectionTest, InColumnSelectionModeAClickPlacesACaretAndShiftClickGrowsTheRectangle) {
    open(text_);
    use(core::MultiCursorModifier::alt, true);
    click(2);
    EXPECT_EQ(selections(), (Selections{{2, 2}}));
    mouse(QEvent::MouseButtonPress, at(2, 5), Qt::ShiftModifier);
    mouse(QEvent::MouseButtonRelease, at(2, 5), Qt::ShiftModifier);
    EXPECT_EQ(selections(), (Selections{{2, 5}, {11, 11}, {14, 17}}));
}

TEST_F(MouseSelectionTest, ARectangleBelowTheTextKeepsToTheColumnOfThePointer) {
    open(text_);
    use(core::MultiCursorModifier::alt);
    click(1);
    drag(at(0, 1), at(8, 4), Qt::AltModifier | Qt::ShiftModifier);
    EXPECT_EQ(selections(), (Selections{{1, 4}, {10, 11}, {13, 16}, {22, 25}}));
}

TEST_F(MouseSelectionTest, ARectangleDraggedPastTheEdgeScrollsAndKeepsToThePointersColumn) {
    std::string lines;
    for (int line = 0; line < 100; ++line) {
        lines += "abcdefgh\n";
    }
    open(lines);
    use(core::MultiCursorModifier::alt);
    const QPoint below(at(0, 4).x(), view_.viewport()->height() + 5);
    click(1);
    mouse(QEvent::MouseButtonPress, at(0, 1), Qt::AltModifier | Qt::ShiftModifier);
    mouse(QEvent::MouseMove, below, Qt::AltModifier | Qt::ShiftModifier);
    ASSERT_TRUE(view_.drag_scrolling());
    view_.step_drag_scroll(std::chrono::seconds(1));
    EXPECT_GT(view_.verticalScrollBar()->value(), 0);
    const std::size_t rows = selections().size();
    EXPECT_GT(rows, static_cast<std::size_t>(view_.viewport()->height() / view_.line_height()));
    for (std::size_t row = 0; row < rows; ++row) {
        EXPECT_EQ(selections()[row], (core::Selection{row * 9 + 1, row * 9 + 4})) << row;
    }
    mouse(QEvent::MouseButtonRelease, below);
}

TEST_F(MouseSelectionTest, WithoutColumnSelectionAPlainDragSelectsAStreamOfText) {
    open(text_);
    use(core::MultiCursorModifier::alt, false);
    drag(at(0, 2), at(2, 4), Qt::NoModifier);
    EXPECT_EQ(selections(), (Selections{{2, 16}}));
}

} // namespace

namespace {

class LayoutCacheTest : public EditorViewTest {
protected:
    void SetUp() override {
        flash_time_ = QApplication::cursorFlashTime();
        QApplication::setCursorFlashTime(0);
        settings_.font_family = "monospace";
        settings_.font_size = 14;
        view_.apply_settings(settings_);
    }
    void TearDown() override {
        QApplication::setCursorFlashTime(flash_time_);
    }

    static std::string numbered(int count) {
        std::string text;
        for (int line = 0; line < count; ++line) {
            text += std::to_string(line) + "\tend of the line\n";
        }
        return text;
    }

    QImage paint() {
        return view_.viewport()->grab().toImage();
    }
    // The view painted with nothing cached, which applying the settings again causes.
    QImage painted_afresh() {
        view_.apply_settings(settings_);
        return paint();
    }
    std::size_t built_by(const std::function<void()>& action) {
        const std::size_t before = view_.layouts_built();
        action();
        return view_.layouts_built() - before;
    }
    std::size_t offset_of_line(std::size_t line, std::size_t column = 0) {
        return document_->text().offset_at({line, column});
    }
    void caret_at(std::size_t offset) {
        set_selections({core::Selection::caret(offset)});
    }
    std::size_t lines_in_view() {
        return static_cast<std::size_t>(view_.viewport()->height() / view_.line_height()) + 1;
    }

    int flash_time_ = 0;
    core::EditorSettings settings_;
};

} // namespace

TEST_F(LayoutCacheTest, TheFirstPaintLaysOutTheLinesInViewAndAnotherPaintNoMore) {
    open(numbered(1000));
    EXPECT_GE(view_.layouts_built(), lines_in_view() - 1);
    EXPECT_LE(view_.layouts_built(), lines_in_view() + 1);
    EXPECT_EQ(built_by([&] { paint(); }), 0U);
}

TEST_F(LayoutCacheTest, TheCaretAndTheMouseUseTheLayoutsOfThePaintedLines) {
    open(numbered(1000));
    paint();
    EXPECT_EQ(built_by([&] {
                  view_.cursor_rect(offset_of_line(3, 5));
                  click(offset_of_line(5, 2));
                  view_.offset_at(QPoint(60, 3 * view_.line_height()));
              }),
              0U);
}

TEST_F(LayoutCacheTest, ScrollingByOneLineLaysOutOneLine) {
    open(numbered(1000));
    paint();
    EXPECT_EQ(built_by([&] {
                  view_.verticalScrollBar()->setValue(view_.line_height());
                  paint();
              }),
              1U);
}

TEST_F(LayoutCacheTest, TypingLaysOutTheLineTypedOnAndNoOther) {
    open(numbered(100));
    caret_at(offset_of_line(10, 4));
    paint();
    EXPECT_EQ(built_by([&] {
                  type("x");
                  paint();
              }),
              1U);
}

TEST_F(LayoutCacheTest, ALineBreakAndAJoinMoveTheLayoutsBelowTheEdit) {
    open(numbered(100));
    caret_at(offset_of_line(10, 4));
    paint();

    EXPECT_EQ(built_by([&] {
                  key(Qt::Key_Return);
                  paint();
              }),
              2U);
    EXPECT_EQ(paint(), painted_afresh());

    // The joined line, and the line that comes into view at the bottom.
    EXPECT_EQ(built_by([&] {
                  key(Qt::Key_Backspace);
                  paint();
              }),
              2U);
    EXPECT_EQ(paint(), painted_afresh());
}

TEST_F(LayoutCacheTest, CachedLayoutsPaintWhatNewOnesWould) {
    open(numbered(100));
    paint();
    const auto expect_same = [&](const char* what) {
        EXPECT_EQ(paint(), painted_afresh()) << what;
    };

    set_selections({core::Selection::caret(offset_of_line(2, 3)),
                    core::Selection::caret(offset_of_line(5, 3)),
                    core::Selection::caret(offset_of_line(9, 3))});
    paint();
    type("ab");
    expect_same("typing with several carets");

    view_.replace_ranges({{offset_of_line(4, 2), offset_of_line(4, 2), "one\ntwo\nthree"}});
    expect_same("a replacement that adds lines");

    view_.replace_ranges({{offset_of_line(1, 2), offset_of_line(6, 2), ""}});
    expect_same("a replacement that joins lines");

    view_.replace_ranges({{offset_of_line(8, 1), offset_of_line(9, 1), "x"},
                          {offset_of_line(2, 0), offset_of_line(2, 0), "a\nb\n"}});
    expect_same("two replacements");

    view_.undo();
    expect_same("undo");
    view_.undo();
    expect_same("undo again");
    view_.redo();
    expect_same("redo");
}

TEST_F(LayoutCacheTest, AnEditThroughAnotherViewOfTheDocumentIsShown) {
    open(numbered(100));
    paint();
    EditorView other;
    other.resize(640, 320);
    other.set_document(document_);
    other.replace_ranges({{offset_of_line(3, 0), offset_of_line(3, 0), "inserted\n"}});

    EXPECT_EQ(paint(), painted_afresh());
}

TEST_F(LayoutCacheTest, TheLayoutsAreMadeAgainWhenTheTabSizeOrTheFontChanges) {
    open(numbered(100));
    settings_.font_size = 12;
    view_.apply_settings(settings_);
    const QImage narrow = paint();

    settings_.tab_size = 8;
    view_.apply_settings(settings_);
    const QImage wide = paint();
    EXPECT_NE(wide, narrow);

    settings_.font_size = 16;
    view_.apply_settings(settings_);
    EXPECT_NE(paint(), wide);
    EXPECT_GE(built_by([&] {
                  view_.setFont(QFont("monospace", 9));
                  paint();
              }),
              lines_in_view() - 1);
}

TEST_F(LayoutCacheTest, TheControlCharacterSettingLaysTheLinesOutAgain) {
    open("a\x01"
         "b\nsecond");
    core::EditorSettings settings = settings_;
    settings.render_control_characters = true;
    view_.apply_settings(settings);
    const QImage shown = paint();
    settings.render_control_characters = false;
    view_.apply_settings(settings);
    EXPECT_NE(paint(), shown);
}

TEST_F(LayoutCacheTest, OnlyTheMostRecentlyUsedLayoutsAreKept) {
    open(numbered(3000));
    paint();
    for (std::size_t line = 0; line < 3000; ++line) {
        view_.cursor_rect(offset_of_line(line));
    }
    EXPECT_EQ(built_by([&] { view_.cursor_rect(offset_of_line(2999)); }), 0U);
    EXPECT_EQ(built_by([&] { view_.cursor_rect(offset_of_line(0)); }), 1U);
}

TEST_F(LayoutCacheTest, ALayoutThatIsUsedAgainOutlivesOnesThatAreNot) {
    open(numbered(3000));
    const std::size_t before = view_.layouts_built();
    for (std::size_t line = 0; line < 3000; ++line) {
        view_.cursor_rect(offset_of_line(line));
        view_.cursor_rect(offset_of_line(0));
    }
    // Each line is laid out once, the first of them included.
    EXPECT_EQ(view_.layouts_built() - before, 3000U - before);
}

TEST_F(LayoutCacheTest, AViewTallerThanTheCacheKeepsEveryLineInView) {
    open(numbered(1000));
    view_.resize(640, 400 * view_.line_height());
    paint();
    EXPECT_GT(lines_in_view(), 300U);
    EXPECT_EQ(built_by([&] { paint(); }), 0U);
}

TEST_F(LayoutCacheTest, AnotherDocumentIsShownEvenWhenItsVersionIsTheSame) {
    open(numbered(20));
    paint();
    document_ = make_document("something\nelse\nentirely");
    view_.set_document(document_);
    EXPECT_EQ(paint(), painted_afresh());
}

TEST_F(LayoutCacheTest, AnEditAfterAnEditThroughAnotherViewIsShown) {
    open(numbered(100));
    paint();
    EditorView other;
    other.resize(640, 320);
    other.set_document(document_);
    other.replace_ranges({{offset_of_line(3, 0), offset_of_line(3, 0), "inserted\n"}});
    caret_at(offset_of_line(10, 2));
    type("z");
    EXPECT_EQ(paint(), painted_afresh());
}

namespace {

class LongLineTest : public LayoutCacheTest {
protected:
    // Words, tabs and wide characters, well past the length that one layout would be made for.
    static std::string mixed_line(std::size_t words) {
        std::string line;
        for (std::size_t word = 0; word < words; ++word) {
            line += word % 7 == 3 ? "\xe4\xb8\xad\xe6\x96\x87\t" : "word ";
        }
        return line;
    }
    // `e` with a combining accent, `pairs` times: two code units each, one glyph wide, so that the
    // text measures half of what is estimated for it, whatever the fonts of the machine are.
    static std::string narrow_line(std::size_t pairs) {
        std::string line;
        for (std::size_t pair = 0; pair < pairs; ++pair) {
            line += "e\xcc\x81";
        }
        return line;
    }

    void caret_to(std::size_t offset) {
        view_.select_range(core::Selection::caret(offset));
    }
    bool shows(std::size_t offset) {
        const QRect rect = view_.cursor_rect(offset);
        return rect.left() >= 0 && rect.right() <= view_.viewport()->width();
    }
    // The pixels that differ between two images in the cells of the columns [from, to) of the first
    // line.
    int changed_in(const QImage& before, const QImage& after, std::size_t from, std::size_t to) {
        const int left = std::max(view_.cursor_rect(from).left(), 0);
        const int right = std::min(view_.cursor_rect(to).left(), after.width());
        int changed = 0;
        for (int y = 0; y < view_.line_height(); ++y) {
            for (int x = left; x < right; ++x) {
                changed += before.pixel(x, y) != after.pixel(x, y) ? 1 : 0;
            }
        }
        return changed;
    }
    // Paints the line from its start to `offset`, so that every part up to there is measured.
    void paint_up_to(std::size_t offset) {
        for (std::size_t column = 0; column < offset; column += 20) {
            caret_to(column);
            paint();
        }
        caret_to(offset);
        paint();
    }
};

} // namespace

TEST_F(LongLineTest, ALineOfAMillionCharactersScrollsToItsEnd) {
    constexpr std::size_t length = 1'000'000;
    open(std::string(length, 'a'));
    key(Qt::Key_End);
    EXPECT_EQ(primary(), core::Selection::caret(length));
    EXPECT_TRUE(shows(length));
    paint();
    const double expected = static_cast<double>(length) *
                            QFontMetricsF(view_.font()).horizontalAdvance(QLatin1Char('a'));
    EXPECT_NEAR(view_.horizontalScrollBar()->maximum(), expected, 0.001 * expected);

    key(Qt::Key_Home);
    EXPECT_EQ(primary(), core::Selection::caret(0));
    EXPECT_EQ(view_.horizontalScrollBar()->value(), 0);
    key(Qt::Key_End, Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{0, length}));
    EXPECT_TRUE(shows(length));
}

TEST_F(LongLineTest, TypingMovingAndScrollingInALongLineLayOutAFewParts) {
    open(std::string(1'000'000, 'a'));
    caret_to(500'000);
    paint();

    EXPECT_LE(built_by([&] {
                  type("x");
                  paint();
              }),
              2U);
    EXPECT_EQ(built_by([&] {
                  key(Qt::Key_Right);
                  paint();
              }),
              0U);
    EXPECT_LE(built_by([&] {
                  view_.horizontalScrollBar()->setValue(view_.horizontalScrollBar()->value() + 300);
                  paint();
              }),
              1U);
    EXPECT_LE(built_by([&] {
                  view_.horizontalScrollBar()->setValue(view_.horizontalScrollBar()->maximum() / 4);
                  paint();
              }),
              2U);
}

TEST_F(LongLineTest, ClickingFarAlongALinePutsTheCaretWhereClicked) {
    open(mixed_line(4000));
    for (const std::size_t column : {2047U, 2048U, 2049U, 4096U, 6000U, 12000U, 19000U}) {
        // A column inside a surrogate pair or a character is not a place for a caret.
        const std::size_t offset = offset_of_line(0, column);
        caret_to(offset);
        paint();
        ASSERT_TRUE(shows(offset)) << column;
        caret_to(offset > 40 ? offset_of_line(0, column - 5) : 0);
        paint();
        const QRect rect = view_.cursor_rect(offset);
        mouse(QEvent::MouseButtonPress, QPoint(rect.left() + 1, rect.center().y()));
        mouse(QEvent::MouseButtonRelease, QPoint(rect.left() + 1, rect.center().y()));
        EXPECT_EQ(primary(), core::Selection::caret(offset)) << column;
    }
}

TEST_F(LongLineTest, AJumpToTheEndOfALongLineThatWasNeverPaintedShowsTheCaret) {
    std::string text;
    for (int line = 0; line < 100; ++line) {
        text += "short\n";
    }
    text += std::string(50'000, 'a');
    open(text);
    paint();
    const std::size_t end = document_->text().size();
    caret_to(end);
    EXPECT_TRUE(shows(end));
}

TEST_F(LongLineTest, ALineNarrowerThanEstimatedKeepsTheCaretInViewAtItsEnd) {
    open(narrow_line(10'000));
    key(Qt::Key_End);
    paint();
    EXPECT_TRUE(shows(document_->text().size()));
}

TEST_F(LongLineTest, ACaretJustPastTheEndOfAPartStaysInViewWhenThePartBeforeItIsMeasured) {
    open(narrow_line(4'000));
    // The jump lands past two parts that nothing has measured, with one of them left of the caret.
    const std::size_t offset = offset_of_line(0, 2 * anvil::ui::ChunkedLine::chunk_length + 6);
    caret_to(offset);
    paint();
    EXPECT_TRUE(shows(offset));
}

TEST_F(LongLineTest, TypingInALineNarrowerThanEstimatedDoesNotMoveTheTextBeforeTheCaret) {
    open(narrow_line(3'000));
    const std::size_t offset = offset_of_line(0, 5'000);
    paint_up_to(offset);
    const QRect before = view_.cursor_rect(offset);
    const int scrolled = view_.horizontalScrollBar()->value();

    type("a");
    paint();
    // The view can scroll to keep the caret in view; the text stays where it was in the line.
    EXPECT_EQ(view_.cursor_rect(offset).left() + view_.horizontalScrollBar()->value(),
              before.left() + scrolled);
}

TEST_F(LongLineTest, SelectionsHighlightsAndMarksPaintFarAlongALine) {
    std::string line(10'000, 'a');
    line[6'000] = ' ';
    line[6'010] = '\x01';
    open(line);
    settings_.render_whitespace = core::RenderWhitespace::all;
    view_.apply_settings(settings_);

    // A selection across the end of a part.
    caret_to(4'096);
    const QImage plain = paint();
    set_selections({core::Selection{4'090, 4'102}});
    const QImage selected = paint();
    EXPECT_GT(changed_in(plain, selected, 4'090, 4'096), 50);
    EXPECT_GT(changed_in(plain, selected, 4'096, 4'102), 50);

    caret_to(8'192);
    const QImage unmarked = paint();
    view_.set_highlights({{8'186, 8'198}});
    const QImage marked = paint();
    EXPECT_GT(changed_in(unmarked, marked, 8'186, 8'192), 50);
    EXPECT_GT(changed_in(unmarked, marked, 8'192, 8'198), 50);
    view_.set_highlights({});

    // Scrolling back to the caret puts it at the left edge, with the marks to its right.
    caret_to(5'990);
    const QImage with_marks = paint();
    settings_.render_whitespace = core::RenderWhitespace::none;
    settings_.render_control_characters = false;
    view_.apply_settings(settings_);
    const QImage without = paint();
    EXPECT_GT(changed_in(without, with_marks, 6'000, 6'001), 0) << "the mark of the space";
    EXPECT_GT(changed_in(without, with_marks, 6'010, 6'011), 20) << "the control character";
}

TEST_F(SyntaxHighlightingTest, ATokenAcrossTheEndOfAPartOfALongLineIsColoredOnBothSides) {
    open(std::string(4'094, 'a') + "let" + std::string(3'000, 'a'));
    highlight({{"let", "keyword.control.fake"}});
    view_.select_range(core::Selection::caret(4'096));
    const QImage image = painted();
    EXPECT_GT(count_in(image, 4'094, 4'096, is_red), 5);
    EXPECT_GT(count_in(image, 4'096, 4'097, is_red), 3);
    EXPECT_EQ(count_in(image, 4'080, 4'094, is_red), 0);
}

TEST_F(SyntaxHighlightingTest, NewSpansKeepTheTextOfALongLineInPlace) {
    // The pairs of `e` and a combining accent measure half of what is estimated for them.
    std::string line = "let ";
    for (int pair = 0; pair < 3'000; ++pair) {
        line += "e\xcc\x81";
    }
    open(line);
    highlight({{"let", "keyword.control.fake"}});
    for (std::size_t column = 0; column < 5'000; column += 20) {
        view_.select_range(core::Selection::caret(document_->text().offset_at({0, column})));
        painted();
    }
    const std::size_t offset = document_->text().offset_at({0, 4'990});
    const QRect before = view_.cursor_rect(offset);

    highlighter_->set_scopes({{"let", "string.quoted.fake"}});
    highlighter_->bump();
    view_.refresh_highlighting();
    painted();
    EXPECT_EQ(view_.cursor_rect(offset), before);
}

namespace {

class WrapTest : public LayoutCacheTest {
protected:
    using Wrapping = EditorView::Wrapping;

    // Words of four letters, each followed by a space: "w000 w001 ...".
    static std::string words(int count) {
        std::string line;
        for (int word = 0; word < count; ++word) {
            const std::string number = std::to_string(1000 + word % 1000);
            line += "w" + number.substr(1) + " ";
        }
        return line;
    }
    static std::string long_lines(int count) {
        std::string text;
        for (int line = 0; line < count; ++line) {
            text += std::to_string(line) + " " + words(30) + "\n";
        }
        return text;
    }

    void open_wrapped(const std::string& text, std::size_t column = 20) {
        open(text);
        view_.set_wrapping(Wrapping::column, column);
        QApplication::processEvents();
    }
    // The rows that the view should be showing the document in.
    std::size_t expected_rows() const {
        std::size_t rows = 0;
        for (std::size_t line = 0; line < document_->text().line_count(); ++line) {
            rows += core::count_rows(document_->text().line(line), view_.rows()->options());
        }
        return rows;
    }
    // The row of the viewport that the caret of `offset` is on.
    int row_of(std::size_t offset) {
        return view_.cursor_rect(offset).top() / view_.line_height();
    }
    int left_of(std::size_t offset) {
        return view_.cursor_rect(offset).left();
    }
    double advance() const {
        return QFontMetricsF(view_.font()).horizontalAdvance(QLatin1Char('M'));
    }
    int fitting_columns() {
        const int gutter = left_of(0) - view_.text_padding() + view_.horizontalScrollBar()->value();
        const int width = view_.viewport()->width() - gutter - 2 * view_.text_padding();
        return static_cast<int>((width - 2) / advance());
    }
    // The rows of the viewport in which the two images differ.
    std::set<int> changed_rows(const QImage& before, const QImage& after) const {
        std::set<int> rows;
        for (int y = 0; y < before.height(); ++y) {
            for (int x = 0; x < before.width(); ++x) {
                if (before.pixel(x, y) != after.pixel(x, y)) {
                    rows.insert(y / view_.line_height());
                    break;
                }
            }
        }
        return rows;
    }
    void double_click(const QPoint& point) {
        mouse(QEvent::MouseButtonDblClick, point);
        mouse(QEvent::MouseButtonRelease, point);
    }
};

} // namespace

TEST_F(WrapTest, ALongLineIsShownAsTheRowsOfTheRowMap) {
    open_wrapped(words(12) + "\nlast");
    ASSERT_NE(view_.rows(), nullptr);
    EXPECT_EQ(view_.rows()->row_count(), 4U); // three of four words each, and one
    // Every row starts at the left edge of the text, one line height below the one before.
    for (const std::size_t offset : {0U, 20U, 40U}) {
        EXPECT_EQ(left_of(offset), left_of(0)) << offset;
        EXPECT_EQ(row_of(offset), static_cast<int>(offset / 20)) << offset;
    }
    EXPECT_EQ(row_of(19), 0);
    EXPECT_GT(left_of(19), left_of(0));
    EXPECT_EQ(row_of(61), 3) << "the line after the wrapped one";
}

TEST_F(WrapTest, TheWidthOfTheViewIsTheWidthOfTheRows) {
    open(std::string(500, 'a'));
    view_.set_wrapping(Wrapping::view);
    const int fits = fitting_columns();
    ASSERT_GT(fits, 40);
    EXPECT_EQ(view_.rows()->options().column, static_cast<std::size_t>(fits));
    const auto last_of_first_row = static_cast<std::size_t>(fits);
    EXPECT_EQ(row_of(last_of_first_row), 1);
    // The caret after the last character of a full row is still in sight.
    view_.select_range(core::Selection::caret(500));
    EXPECT_LE(view_.cursor_rect(500).right(), view_.viewport()->width());
    EXPECT_EQ(view_.horizontalScrollBar()->maximum(), 0);

    view_.resize(400, 320);
    QApplication::processEvents();
    EXPECT_EQ(view_.rows()->options().column, static_cast<std::size_t>(fitting_columns()));
    EXPECT_LT(fitting_columns(), fits);
    EXPECT_EQ(view_.rows()->row_count(), expected_rows());
}

TEST_F(WrapTest, AColumnAndTheSmallerOfAColumnAndTheView) {
    open(std::string(500, 'a'));
    view_.set_wrapping(Wrapping::view);
    const auto fits = static_cast<std::size_t>(fitting_columns());
    view_.set_wrapping(Wrapping::bounded, 30);
    EXPECT_EQ(view_.rows()->options().column, 30U);
    view_.set_wrapping(Wrapping::bounded, 3000);
    EXPECT_EQ(view_.rows()->options().column, fits);
    view_.set_wrapping(Wrapping::column, 3000);
    EXPECT_EQ(view_.rows()->options().column, 3000U);
}

TEST_F(WrapTest, RowsWiderThanTheViewCanBeScrolledTo) {
    open_wrapped(std::string(500, 'a'), 200);
    paint();
    EXPECT_GT(view_.horizontalScrollBar()->maximum(), 0);
    view_.select_range(core::Selection::caret(199));
    EXPECT_GT(view_.horizontalScrollBar()->value(), 0);
    view_.set_wrapping(Wrapping::column, 20);
    paint();
    EXPECT_EQ(view_.horizontalScrollBar()->maximum(), 0);
    EXPECT_EQ(view_.horizontalScrollBar()->value(), 0);
}

TEST_F(WrapTest, TheVerticalScrollRangeCoversEveryRow) {
    open_wrapped(long_lines(40));
    const int rows = static_cast<int>(expected_rows());
    ASSERT_GT(rows, 200);
    EXPECT_EQ(view_.verticalScrollBar()->maximum(), (rows - 1) * view_.line_height());
    EXPECT_EQ(view_.verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOn);
}

TEST_F(WrapTest, TheRowsAfterTheFirstAreIndentedLikeTheLine) {
    open_wrapped("      " + words(12));
    const std::size_t second = view_.rows()->row(document_->text(), 1).begin;
    EXPECT_EQ(row_of(second), 1);
    EXPECT_EQ(left_of(second), left_of(6));
    EXPECT_GT(left_of(second), left_of(0));
    // A click on the indent goes to the start of the row.
    const QPoint indent(left_of(0) + 1, view_.line_height() * 3 / 2);
    EXPECT_EQ(view_.offset_at(indent), second);
}

TEST_F(WrapTest, TabStopsOnARowAreThoseOfTheLine) {
    // The second row begins at column 9 of the line, one column past a tab stop.
    open_wrapped("abcdefgh ij\tk", 10);
    ASSERT_EQ(row_of(9), 1);
    // The tab ends three columns into the row, where the stop of the line is.
    const qreal space = QFontMetricsF(view_.font()).horizontalAdvance(QLatin1Char(' '));
    EXPECT_NEAR(left_of(12) - left_of(9), 3 * space, 1);
}

TEST_F(WrapTest, ClicksActOnTheRowUnderThePointer) {
    open_wrapped(words(12));
    click(27);
    EXPECT_EQ(primary(), core::Selection::caret(27));
    // Past the end of a row that goes on, the caret is at the end of that row.
    const QPoint past(view_.viewport()->width() - 5, view_.line_height() / 2);
    EXPECT_EQ(view_.offset_at(past), 20U);
    mouse(QEvent::MouseButtonPress, past);
    mouse(QEvent::MouseButtonRelease, past);
    EXPECT_EQ(primary(), core::Selection::caret(20));
    EXPECT_EQ(row_of(20), 0);
    EXPECT_GT(left_of(20), left_of(19));
    QTest::qWait(QApplication::doubleClickInterval() + 20);
    // Past the end of the last row, it goes to the end of the line.
    EXPECT_EQ(view_.offset_at(QPoint(past.x(), 2 * view_.line_height() + 3)), 60U);

    double_click(view_.cursor_rect(26).center());
    EXPECT_EQ(primary(), (core::Selection{25, 29}));

    // Past the triple click's time, so that the drag starts afresh.
    QTest::qWait(QApplication::doubleClickInterval() + 20);
    mouse(QEvent::MouseButtonPress, view_.cursor_rect(7).center());
    mouse(QEvent::MouseMove, view_.cursor_rect(47).center());
    mouse(QEvent::MouseButtonRelease, view_.cursor_rect(47).center());
    EXPECT_EQ(primary(), (core::Selection{7, 47}));
}

TEST_F(WrapTest, AColumnSelectionTakesTheRowsOfTheRectangle) {
    open_wrapped(words(12));
    settings_.column_selection = true;
    view_.apply_settings(settings_);
    mouse(QEvent::MouseButtonPress, view_.cursor_rect(1).center());
    mouse(QEvent::MouseMove, view_.cursor_rect(43).center());
    mouse(QEvent::MouseButtonRelease, view_.cursor_rect(43).center());
    EXPECT_EQ(document_->selections().all(),
              (std::vector<core::Selection>{{1, 3}, {21, 23}, {41, 43}}));
}

TEST_F(WrapTest, ShowingTheCaretScrollsToItsRow) {
    open_wrapped(words(600));
    ASSERT_EQ(view_.verticalScrollBar()->value(), 0);
    view_.select_range(core::Selection::caret(2500));
    EXPECT_GT(view_.verticalScrollBar()->value(), 0);
    const QRect caret = view_.cursor_rect(2500);
    EXPECT_GE(caret.top(), 0);
    EXPECT_LE(caret.bottom(), view_.viewport()->height());
}

TEST_F(WrapTest, LineNumbersShowOnTheFirstRowOfALine) {
    open_wrapped(words(12) + "\nlast");
    const QImage image = paint();
    const int gutter = left_of(0) - view_.text_padding();
    const auto marks = [&](int row) {
        const QRgb background = image.pixel(1, row * view_.line_height() + 1);
        int count = 0;
        for (int y = row * view_.line_height(); y < (row + 1) * view_.line_height(); ++y) {
            for (int x = 0; x < gutter; ++x) {
                count += image.pixel(x, y) != background ? 1 : 0;
            }
        }
        return count;
    };
    EXPECT_GT(marks(0), 0);
    EXPECT_EQ(marks(1), 0);
    EXPECT_EQ(marks(2), 0);
    EXPECT_GT(marks(3), 0);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/editor_view_wrapped_numbers.png");
    }
}

TEST_F(WrapTest, TheCurrentLineHighlightCoversEveryRowOfTheLine) {
    open_wrapped(words(8) + "\nlast");
    view_.select_range(core::Selection::caret(25));
    const QImage image = paint();
    const auto right_edge = [&](int row) {
        return image.pixel(view_.viewport()->width() - 3, row * view_.line_height() + 2);
    };
    EXPECT_EQ(right_edge(0), right_edge(1));
    EXPECT_NE(right_edge(1), right_edge(2));
}

TEST_F(WrapTest, SelectionsHighlightsAndTheCompositionShowOnTheirRows) {
    open_wrapped(words(16));
    // A caret in the last row, so that the marks are the only differences.
    view_.select_range(core::Selection::caret(79));
    paint();
    const QImage plain = paint();

    view_.set_highlights({{22, 24}});
    EXPECT_EQ(changed_rows(plain, paint()), (std::set<int>{1}));
    view_.set_highlights({});

    // Two carets in both pictures, as a second selection takes away the current line highlight.
    set_selections({core::Selection::caret(0), core::Selection::caret(79)});
    const QImage carets = paint();
    set_selections(
        {core::Selection::caret(0), core::Selection{27, 44}, core::Selection::caret(79)});
    // The background of a selection can reach a pixel into the row below.
    const std::set<int> selected = changed_rows(carets, paint());
    EXPECT_TRUE(selected.contains(1));
    EXPECT_TRUE(selected.contains(2));
    EXPECT_FALSE(selected.contains(0));

    view_.select_range(core::Selection::caret(45));
    const QImage before_composing = paint();
    QInputMethodEvent composing(QStringLiteral("xyz"), {});
    QApplication::sendEvent(&view_, &composing);
    EXPECT_EQ(changed_rows(before_composing, paint()), (std::set<int>{2}));
}

TEST_F(WrapTest, WhitespaceMarksAndControlCharactersShowOnTheRowsAfterTheFirst) {
    const std::string line = words(4) + "ab  cd \x01"
                                        " end";
    settings_.render_whitespace = core::RenderWhitespace::none;
    settings_.render_control_characters = false;
    view_.apply_settings(settings_);
    open_wrapped(line);
    view_.select_range(core::Selection::caret(0));
    const QImage plain = paint();
    settings_.render_whitespace = core::RenderWhitespace::all;
    view_.apply_settings(settings_);
    EXPECT_TRUE(changed_rows(plain, paint()).contains(1));
    settings_.render_whitespace = core::RenderWhitespace::none;
    settings_.render_control_characters = true;
    view_.apply_settings(settings_);
    // The symbol of a control character can be taller than the line, by a pixel of the row below.
    const std::set<int> controls = changed_rows(plain, paint());
    EXPECT_TRUE(controls.contains(1));
    EXPECT_FALSE(controls.contains(0));
}

TEST_F(WrapTest, TypingComputesTheRowsOfTheLineTypedOn) {
    open_wrapped(long_lines(2000));
    view_.select_range(core::Selection::caret(offset_of_line(1000, 3)));
    paint();
    const std::size_t computed = view_.rows()->lines_computed();
    const std::size_t laid_out = built_by([&] {
        type("typed ");
        paint();
    });
    EXPECT_EQ(view_.rows()->lines_computed(), computed + 6);
    // The rows of the line typed on, at most, are laid out again for each keystroke.
    EXPECT_LE(laid_out, 6 * (view_.rows()->rows_of(1000) + 1));
    EXPECT_EQ(view_.rows()->row_count(), expected_rows());
}

TEST_F(WrapTest, AnEditFromElsewhereComputesTheRowsOfTheLinesItChanged) {
    open_wrapped(long_lines(200));
    const std::size_t computed = view_.rows()->lines_computed();
    const core::Edit edit{offset_of_line(100), offset_of_line(100), words(10)};
    const core::DocumentChange change = document_->apply_edits(std::span(&edit, 1)).value();
    view_.document_changed_elsewhere(change);
    EXPECT_EQ(view_.rows()->lines_computed(), computed + 1);
    EXPECT_EQ(view_.rows()->row_count(), expected_rows());
    const QImage updated = paint();
    EXPECT_EQ(updated, painted_afresh());

    // Without the change, the rows are computed anew and are as right.
    ASSERT_TRUE(document_->apply_edits(std::span(&edit, 1)).has_value());
    view_.document_changed_elsewhere();
    EXPECT_EQ(view_.rows()->row_count(), expected_rows());
}

TEST_F(WrapTest, MoreDigitsInTheLineNumbersWrapTheLinesAgain) {
    std::string text;
    for (int line = 0; line < 998; ++line) {
        text += "x\n";
    }
    open(text);
    view_.set_wrapping(Wrapping::view);
    const std::size_t column = view_.rows()->options().column;
    view_.select_range(core::Selection::caret(0));
    key(Qt::Key_Return);
    ASSERT_EQ(document_->text().line_count(), 1000U);
    EXPECT_LT(view_.rows()->options().column, column);
    EXPECT_EQ(view_.rows()->row_count(), expected_rows());
}

TEST_F(WrapTest, TheTextAtTheTopStaysThereWhenTheRowsChange) {
    open(long_lines(100));
    view_.set_wrapping(Wrapping::view);
    const std::size_t line = offset_of_line(50);
    view_.verticalScrollBar()->setValue(view_.cursor_rect(line).top());
    ASSERT_EQ(view_.cursor_rect(line).top(), 0);
    view_.resize(420, 320);
    QApplication::processEvents();
    EXPECT_EQ(view_.cursor_rect(line).top(), 0) << "a narrower view";
    view_.set_wrapping(Wrapping::column, 20);
    EXPECT_EQ(view_.cursor_rect(line).top(), 0) << "a column";
    settings_.font_size = 20;
    view_.apply_settings(settings_);
    EXPECT_EQ(view_.cursor_rect(line).top(), 0) << "a larger font";
    settings_.tab_size = 8;
    view_.apply_settings(settings_);
    EXPECT_EQ(view_.cursor_rect(line).top(), 0) << "a tab size";
    view_.set_wrapping(Wrapping::off);
    EXPECT_EQ(view_.cursor_rect(line).top(), 0) << "no wrapping";
}

TEST_F(WrapTest, TurningWrappingOffShowsTheLinesAsBefore) {
    open(long_lines(100));
    view_.select_range(core::Selection::caret(0));
    const QImage plain = paint();
    EXPECT_EQ(view_.rows(), nullptr);
    view_.set_wrapping(Wrapping::view);
    EXPECT_NE(paint(), plain);
    view_.set_wrapping(Wrapping::off);
    QApplication::processEvents();
    EXPECT_EQ(view_.rows(), nullptr);
    EXPECT_EQ(view_.verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    EXPECT_EQ(paint(), plain);
}

TEST_F(WrapTest, AnotherDocumentGetsRowsOfItsOwn) {
    open_wrapped(words(12));
    ASSERT_EQ(view_.rows()->row_count(), 3U);
    // A second document at the same version as the first.
    document_ = make_document("short\nlines");
    view_.set_document(document_);
    EXPECT_EQ(view_.rows()->row_count(), 2U);
}

TEST_F(WrapTest, APaintOfAVeryLongLineLaysOutTheRowsInView) {
    open_wrapped(words(200000), 40);
    paint();
    view_.verticalScrollBar()->setValue(view_.verticalScrollBar()->maximum() / 2);
    EXPECT_LE(built_by([&] { paint(); }), lines_in_view() + 2);
    EXPECT_EQ(built_by([&] { paint(); }), 0U);
}

TEST_F(WrapTest, ScreenshotOfWrappedCode) {
    open("// Wrapped lines keep the indent of their first row, and break after punctuation or "
         "spaces rather than inside a word.\n"
         "int main(int argc, char** argv) {\n"
         "    const auto message = format_the_greeting(argv[0], \"hello there\", argc > 1 ? "
         "argv[1] : \"world\", options);\n"
         "\tif (message.empty()) return report_a_failure_to_the_user(message, errno);\t// tabs\n"
         "    https://example.com/a/very/long/path/that/has/no/spaces?query=1&other=2&third=3\n"
         "}\n");
    view_.set_wrapping(Wrapping::view);
    set_selections({core::Selection{150, 235}});
    const QImage image = paint();
    EXPECT_EQ(view_.rows()->row_count(), expected_rows());
    EXPECT_EQ(view_.horizontalScrollBar()->maximum(), 0);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/editor_view_wrapped_code.png");
    }
}

TEST_F(WrapTest, ARowInTheMiddleOfALineStaysAtTheTopWhenTheRowsChange) {
    open_wrapped(long_lines(30));
    // The fifth row of a line.
    const std::size_t offset = offset_of_line(10, view_.rows()->row(document_->text(), 0).end);
    const std::size_t inside = offset_of_line(10, 83);
    view_.verticalScrollBar()->setValue(view_.cursor_rect(inside).top());
    ASSERT_EQ(view_.cursor_rect(inside).top(), 0);
    ASSERT_NE(view_.cursor_rect(offset).top(), 0);
    settings_.font_size = 18;
    view_.apply_settings(settings_);
    EXPECT_EQ(view_.cursor_rect(inside).top(), 0) << "a larger font";
    view_.set_wrapping(Wrapping::column, 30);
    EXPECT_EQ(view_.cursor_rect(inside).top(), 0) << "wider rows";
}

TEST_F(WrapTest, ARowThatFillsTheViewAsksForNoHorizontalScrolling) {
    open(std::string(500, 'a'));
    view_.set_wrapping(Wrapping::view);
    // A width that leaves almost nothing after a full row.
    for (int width = 640; width > 500; --width) {
        view_.resize(width, 320);
        QApplication::processEvents();
        const int gutter = left_of(0) - view_.text_padding();
        const int room = view_.viewport()->width() - gutter - 2 * view_.text_padding();
        if (room - fitting_columns() * advance() < 4) {
            break;
        }
    }
    view_.select_range(core::Selection::caret(0));
    paint();
    EXPECT_EQ(view_.horizontalScrollBar()->maximum(), 0);
}

TEST_F(WrapTest, ACaretWhereALineBreaksIsDrawnOnTheLaterRowAlone) {
    open_wrapped(words(16));
    set_selections({core::Selection::caret(0), core::Selection::caret(79)});
    const QImage without = paint();
    set_selections(
        {core::Selection::caret(0), core::Selection::caret(40), core::Selection::caret(79)});
    EXPECT_EQ(changed_rows(without, paint()), (std::set<int>{2}));
}

TEST_F(WrapTest, WhitespaceMarksStandOnTheirSpacesOnALaterRow) {
    settings_.render_whitespace = core::RenderWhitespace::none;
    view_.apply_settings(settings_);
    // Two spaces at columns 2 and 3 of the second row.
    open_wrapped(words(4) + "ab  cdefghij");
    const QImage plain = paint();
    settings_.render_whitespace = core::RenderWhitespace::boundary;
    view_.apply_settings(settings_);
    const QImage marked = paint();
    const int lh = view_.line_height();
    const int from = left_of(22);
    const int to = left_of(24);
    int inside = 0;
    for (int y = lh; y < 2 * lh; ++y) {
        for (int x = 0; x < plain.width(); ++x) {
            if (plain.pixel(x, y) != marked.pixel(x, y)) {
                EXPECT_GE(x, from);
                EXPECT_LE(x, to);
                ++inside;
            }
        }
    }
    EXPECT_GT(inside, 0);
}

TEST_F(WrapTest, EveryRowBeginsAtTheColumnThatTheRowMapGives) {
    // Characters of one to four bytes, one and two UTF-16 units.
    std::string line;
    for (int i = 0; i < 12; ++i) {
        line += "\xF0\x9F\x98\x80\xF0\x9F\x98\x80 \xC3\xA9\xC3\xA9 \xE4\xB8\xAD ab ";
    }
    open_wrapped(line, 9);
    const std::size_t rows = view_.rows()->row_count();
    ASSERT_GT(rows, 10U);
    for (std::size_t row = 0; row < 10; ++row) {
        const std::size_t offset = view_.rows()->row(document_->text(), row).begin;
        EXPECT_EQ(row_of(offset), static_cast<int>(row)) << row;
        EXPECT_EQ(left_of(offset), left_of(0)) << row;
    }
}

TEST_F(WrapTest, TheRowsOfALongLineFarFromViewAreLaidOutAgain) {
    open_wrapped(words(4000), 20);
    paint();
    const int page = view_.viewport()->height();
    const int far = static_cast<int>(ui::LineLayout::kept_rows) * view_.line_height() + 2 * page;
    for (int value = 0; value <= far; value += page) {
        view_.verticalScrollBar()->setValue(value);
        paint();
    }
    view_.verticalScrollBar()->setValue(page);
    EXPECT_GT(built_by([&] { paint(); }), 0U);
}

TEST_F(SyntaxHighlightingTest, ARefreshPaintsEveryRowOfAWrappedLine) {
    open("aaaa aaaa if aaaa\nlast");
    view_.set_wrapping(EditorView::Wrapping::column, 5);
    highlight({{"if", "string.fake"}});
    painted();
    const std::size_t rows = view_.rows()->rows_of(0);
    ASSERT_GT(rows, 2U);
    PaintCounter counter;
    view_.viewport()->installEventFilter(&counter);

    highlighter_->set_scopes({{"if", "invalid.fake"}});
    highlighter_->bump();
    view_.refresh_highlighting();
    QApplication::processEvents();

    EXPECT_EQ(counter.painted.boundingRect().top(), 0);
    EXPECT_EQ(counter.painted.boundingRect().height(),
              static_cast<int>(rows) * view_.line_height());
}

TEST_F(WrapTest, TheArrowKeysHomeAndEndGoByRows) {
    open_wrapped(words(12) + "\nlast");
    view_.select_range(core::Selection::caret(3));
    key(Qt::Key_Down);
    EXPECT_EQ(primary(), core::Selection::caret(23));
    key(Qt::Key_End);
    EXPECT_EQ(primary(), core::Selection::caret(40));
    EXPECT_EQ(row_of(40), 1) << "the end of the row, not the start of the next";
    key(Qt::Key_Home);
    EXPECT_EQ(primary(), core::Selection::caret(20));
    EXPECT_EQ(row_of(20), 1);
    key(Qt::Key_Up);
    EXPECT_EQ(primary(), core::Selection::caret(0));
    // Typing at the end of a row inserts where the line breaks.
    key(Qt::Key_End);
    type("x");
    EXPECT_EQ(text().substr(19, 3), " xw");
}

TEST_F(WrapTest, TheCaretAtTheEndOfARowIsDrawnThereAlone) {
    open_wrapped(words(16));
    set_selections({core::Selection::caret(0), core::Selection::caret(79)});
    const QImage without = paint();
    view_.select_ranges(
        {core::Selection::caret(0), core::Selection::caret(21), core::Selection::caret(79)}, 1);
    paint();
    key(Qt::Key_End);
    ASSERT_EQ(primary(), core::Selection::caret(40));
    EXPECT_EQ(changed_rows(without, paint()), (std::set<int>{0, 1, 3}))
        << "End moved each caret to the end of its row";
}

TEST_F(WrapTest, PageDownMovesByRows) {
    open_wrapped(words(600));
    view_.select_range(core::Selection::caret(2));
    key(Qt::Key_PageDown);
    const int page = view_.viewport()->height() / view_.line_height() - 1;
    EXPECT_EQ(primary(), core::Selection::caret(2 + 20 * static_cast<std::size_t>(page)));
    key(Qt::Key_PageUp);
    EXPECT_EQ(primary(), core::Selection::caret(2));
}

TEST_F(WrapTest, DraggingPastTheEndOfARowSelectsToItsEnd) {
    open_wrapped(words(12));
    const QPoint past(view_.viewport()->width() - 5, view_.line_height() * 3 / 2);
    mouse(QEvent::MouseButtonPress, view_.cursor_rect(3).center());
    mouse(QEvent::MouseMove, past);
    mouse(QEvent::MouseButtonRelease, past);
    EXPECT_EQ(primary(), (core::Selection{3, 40}));
    EXPECT_EQ(row_of(40), 1);
}

TEST_F(WrapTest, AColumnSelectionPastTheRowsEndsLeavesEachCaretOnItsRow) {
    open_wrapped(words(12));
    settings_.column_selection = true;
    view_.apply_settings(settings_);
    const int right = view_.viewport()->width() - 5;
    mouse(QEvent::MouseButtonPress, view_.cursor_rect(2).center());
    mouse(QEvent::MouseMove, QPoint(right, view_.line_height() * 3 / 2));
    mouse(QEvent::MouseButtonRelease, QPoint(right, view_.line_height() * 3 / 2));
    ASSERT_EQ(document_->selections().all(), (std::vector<core::Selection>{{2, 20}, {22, 40}}));
    EXPECT_EQ(row_of(20), 0);
    EXPECT_EQ(row_of(40), 1);
}

TEST_F(WrapTest, EndOnTheLastRowInViewDoesNotScroll) {
    open_wrapped(words(600));
    const int rows = view_.viewport()->height() / view_.line_height();
    view_.select_range(core::Selection::caret(static_cast<std::size_t>(rows - 1) * 20 + 2));
    ASSERT_EQ(view_.verticalScrollBar()->value(), 0);
    key(Qt::Key_End);
    EXPECT_EQ(view_.verticalScrollBar()->value(), 0);
}

TEST_F(LayoutCacheTest, ASelectedUnderscoreShowsOnItsOwnLine) {
    // As with a theme, which sets the selection's background, so selected text keeps its color.
    WorkbenchColors colors(QApplication::palette());
    colors.set_colors({{"editor.background", QColor("#000000")},
                       {"editor.foreground", QColor("#ffffff")},
                       {"editor.selectionBackground", QColor("#000080")},
                       {"editorCursor.foreground", QColor("#ff0000")}});
    view_.set_colors(&colors);
    int fonts = 0;
    for (const char* family :
         {"monospace", "DejaVu Sans Mono", "Liberation Mono", "Noto Sans Mono", "Ubuntu Mono"}) {
        if (std::string(family) != "monospace" &&
            !QFontDatabase::families().contains(QString::fromLatin1(family))) {
            continue;
        }
        ++fonts;
        for (const int size : {6, 10, 12, 13, 14, 15, 18, 24, 40}) {
            SCOPED_TRACE(std::string(family) + " " + std::to_string(size));
            settings_.font_family = family;
            settings_.font_size = size;
            view_.apply_settings(settings_);
            open("a___b\nc");
            set_selections({core::Selection{0, 5}});
            const QImage with = paint();
            const int left = view_.cursor_rect(1).left() + 1;
            const int right = view_.cursor_rect(4).left() - 1;
            // The pixels between these columns, which hold underscores alone, in the rows of the
            // viewport from `top`, that are not `color`.
            const auto others = [&](int top, const QColor& color) {
                int count = 0;
                for (int y = top; y < top + view_.line_height(); ++y) {
                    for (int x = left; x < right; ++x) {
                        count += with.pixelColor(x, y) != color ? 1 : 0;
                    }
                }
                return count;
            };
            EXPECT_GT(others(0, QColor("#000080")), 0) << "the underscores are on their own line";
            EXPECT_EQ(others(view_.line_height(), QColor("#000000")), 0)
                << "nothing of them is on the next line";
        }
    }
    EXPECT_GE(fonts, 1);
    view_.set_colors(nullptr);
}

TEST_F(LayoutCacheTest, ASelectedUnderscoreInTheSelectionForegroundShowsOnItsOwnLine) {
    // As with a high contrast theme, which gives selected text a color.
    WorkbenchColors colors(QApplication::palette());
    colors.set_colors({{"editor.background", QColor("#000000")},
                       {"editor.foreground", QColor("#ffffff")},
                       {"editor.selectionBackground", QColor("#000080")},
                       {"editor.selectionForeground", QColor("#ffff00")},
                       {"editorCursor.foreground", QColor("#ff0000")}});
    view_.set_colors(&colors);
    int fonts = 0;
    for (const char* family :
         {"monospace", "DejaVu Sans Mono", "Liberation Mono", "Noto Sans Mono", "Ubuntu Mono"}) {
        if (std::string(family) != "monospace" &&
            !QFontDatabase::families().contains(QString::fromLatin1(family))) {
            continue;
        }
        ++fonts;
        for (const int size : {6, 10, 12, 13, 14, 15, 18, 24, 40}) {
            SCOPED_TRACE(std::string(family) + " " + std::to_string(size));
            settings_.font_family = family;
            settings_.font_size = size;
            view_.apply_settings(settings_);
            open("a___b\nc");
            set_selections({core::Selection{0, 5}});
            const QImage with = paint();
            const int left = view_.cursor_rect(1).left() + 1;
            const int right = view_.cursor_rect(4).left() - 1;
            // The pixels between these columns, which hold underscores alone, in the rows of the
            // viewport from `top`, that are not `color`.
            const auto others = [&](int top, const QColor& color) {
                int count = 0;
                for (int y = top; y < top + view_.line_height(); ++y) {
                    for (int x = left; x < right; ++x) {
                        count += with.pixelColor(x, y) != color ? 1 : 0;
                    }
                }
                return count;
            };
            EXPECT_GT(others(0, QColor("#000080")), 0) << "the underscores are on their own line";
            // Yellow takes blue from the navy of the selection and adds red, however faint the
            // stroke; the white of unselected text would add blue.
            bool yellow = false;
            for (int y = 0; y < view_.line_height(); ++y) {
                for (int x = left; x < right; ++x) {
                    yellow |=
                        with.pixelColor(x, y).red() > 20 && with.pixelColor(x, y).blue() < 110;
                }
            }
            EXPECT_TRUE(yellow) << "in the color of selected text";
            EXPECT_EQ(others(view_.line_height(), QColor("#000000")), 0)
                << "nothing of them is on the next line";
        }
    }
    EXPECT_GE(fonts, 1);
    view_.set_colors(nullptr);
}

TEST_F(LayoutCacheTest, LinesAreAsFarApartAsInVsCodeOrAsALaidOutLineNeeds) {
    // At 1.0 the room that the text needs decides, at the others VS Code's height does.
    for (const double ratio : {1.0, 1.35, 1.5}) {
        for (int size = 6; size <= 48; ++size) {
            SCOPED_TRACE(std::to_string(size) + " times " + std::to_string(ratio));
            settings_.font_size = size;
            settings_.line_height_ratio = ratio;
            view_.apply_settings(settings_);
            QTextLayout layout(QStringLiteral("_gjpqy"), view_.font());
            layout.beginLayout();
            const QTextLine line = layout.createLine();
            layout.endLayout();
            const double ink =
                line.ascent() +
                QFontMetricsF(view_.font()).tightBoundingRect(layout.text()).bottom();
            const int vs_code = static_cast<int>(std::lround(ratio * size));
            EXPECT_EQ(view_.line_height(),
                      std::max(vs_code, static_cast<int>(std::ceil(std::max(line.height(), ink)))));
        }
    }
    settings_.font_size = 14;
    settings_.line_height_ratio = 1.35;
    view_.apply_settings(settings_);
    EXPECT_EQ(view_.line_height(), 19);
}

TEST_F(LayoutCacheTest, SelectedLinesAreFilledToTheirWholeHeight) {
    open("abcdef\nabcdef\nabcdef");
    set_selections({core::Selection{0, 20}});
    view_.set_highlights({{14, 17}});
    const QImage image = paint();
    const int lh = view_.line_height();
    const int x = view_.cursor_rect(1).left() + 1;
    const QRgb selection = view_.palette().color(QPalette::Highlight).rgb();
    // Every pixel down through the two selected lines, between two characters.
    for (int y = 0; y < 2 * lh; ++y) {
        EXPECT_EQ(image.pixel(view_.cursor_rect(1).left(), y), selection) << y;
    }
    // A find match fills its line as well.
    const QRgb plain = view_.palette().color(QPalette::Base).rgb();
    const int match = view_.cursor_rect(15).left();
    EXPECT_NE(image.pixel(match, 2 * lh), plain);
    EXPECT_NE(image.pixel(match, 3 * lh - 1), plain);
    EXPECT_EQ(image.pixel(x, 3 * lh + 1), plain);
}

TEST_F(LayoutCacheTest, TextStandsInTheMiddleOfItsLine) {
    settings_.font_size = 40;
    settings_.line_height_ratio = 2.0;
    view_.apply_settings(settings_);
    open("MMMM\n");
    view_.select_range(core::Selection::caret(5));
    const QImage image = paint();
    const QRgb background = image.pixel(view_.viewport()->width() - 1, 1);
    int top = -1;
    int bottom = -1;
    for (int y = 0; y < view_.line_height(); ++y) {
        for (int x = view_.cursor_rect(0).left(); x < view_.cursor_rect(4).left(); ++x) {
            if (image.pixel(x, y) != background) {
                top = top < 0 ? y : top;
                bottom = y;
            }
        }
    }
    // Eighty pixels for a capital of about thirty: much room on both sides.
    ASSERT_GE(top, 0);
    EXPECT_GT(top, 16);
    EXPECT_GT(view_.line_height() - bottom, 16);
}

class ScrollingTest : public EditorViewTest {
protected:
    static constexpr int lines = 100;
    static constexpr std::size_t longest = 200;

    void open_large() {
        std::string text(longest, 'x');
        for (int line = 1; line < lines; ++line) {
            text += "\nshort";
        }
        open(text);
        apply();
    }

    // Applies the settings and paints, which measures the widest line.
    void apply() {
        view_.apply_settings(settings_);
        view_.viewport()->grab();
    }

    bool wheel(const QPoint& angle, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        const QPointF at(50, 50);
        QWheelEvent event(at, view_.viewport()->mapToGlobal(at), QPoint(), angle, Qt::NoButton,
                          modifiers, Qt::NoScrollPhase, false);
        event.ignore();
        QApplication::sendEvent(view_.viewport(), &event);
        return event.isAccepted();
    }

    int vertical() const {
        return view_.verticalScrollBar()->value();
    }
    int horizontal() const {
        return view_.horizontalScrollBar()->value();
    }

    // The distance from the end of the longest line to the right edge of the text area, when the
    // view is scrolled as far as it goes.
    int room_after_the_longest_line() {
        view_.horizontalScrollBar()->setValue(view_.horizontalScrollBar()->maximum());
        return view_.viewport()->width() - view_.text_padding() - view_.cursor_rect(longest).x();
    }

    core::EditorSettings settings_;
};

TEST_F(ScrollingTest, TheWheelScrollsByItsRules) {
    open_large();
    settings_.wheel = {.sensitivity = 1.5, .fast_sensitivity = 3};
    const QPoint angles[] = {{0, -120}, {0, 120}, {0, -15}, {-120, 0}, {40, -30}, {0, -1}};
    const Qt::KeyboardModifiers keys[] = {Qt::NoModifier, Qt::AltModifier, Qt::ShiftModifier,
                                          Qt::ControlModifier};
    for (const bool predominant : {true, false}) {
        settings_.wheel.predominant_axis = predominant;
        apply();
        for (const QPoint& angle : angles) {
            for (const Qt::KeyboardModifiers modifiers : keys) {
                view_.verticalScrollBar()->setValue(600);
                view_.horizontalScrollBar()->setValue(600);
                ASSERT_EQ(vertical(), 600);
                ASSERT_EQ(horizontal(), 600);
                wheel(angle, modifiers);
                const core::ScrollDistance expected =
                    core::wheel_scroll({angle.x() / 120.0, angle.y() / 120.0},
                                       {.alt = modifiers.testFlag(Qt::AltModifier),
                                        .shift = modifiers.testFlag(Qt::ShiftModifier)},
                                       false, settings_.wheel);
                EXPECT_EQ(horizontal(), 600 + expected.x)
                    << angle.x() << "," << angle.y() << " " << modifiers.toInt();
                EXPECT_EQ(vertical(), 600 + expected.y)
                    << angle.x() << "," << angle.y() << " " << modifiers.toInt();
            }
        }
    }
}

TEST_F(ScrollingTest, ANotchScrollsFiftyPixelsTimesTheSensitivity) {
    open_large();
    EXPECT_TRUE(wheel({0, -120}));
    EXPECT_EQ(vertical(), 50);
    wheel({0, -120}, Qt::AltModifier);
    EXPECT_EQ(vertical(), 300);
    settings_.wheel.sensitivity = 2;
    apply();
    const int before = vertical();
    wheel({0, -120});
    EXPECT_EQ(vertical(), before + 100);
}

TEST_F(ScrollingTest, TheViewKeepsAWheelEventThatCannotScrollIt) {
    open_large();
    EXPECT_TRUE(wheel({0, 120}));
    EXPECT_EQ(vertical(), 0);
    EXPECT_TRUE(wheel({0, 0}));
}

TEST_F(ScrollingTest, TheLastLineGoesToTheTopUnlessScrollingBeyondItIsOff) {
    open_large();
    const int line = view_.line_height();
    EXPECT_EQ(view_.verticalScrollBar()->maximum(), (lines - 1) * line);
    settings_.scroll_beyond_last_line = false;
    apply();
    EXPECT_EQ(view_.verticalScrollBar()->maximum(), lines * line - view_.viewport()->height());
    settings_.scroll_beyond_last_line = true;
    apply();
    EXPECT_EQ(view_.verticalScrollBar()->maximum(), (lines - 1) * line);
}

TEST_F(ScrollingTest, ATextThatFitsScrollsOnlyBeyondItsLastLine) {
    open("one\ntwo\nthree");
    EXPECT_EQ(view_.verticalScrollBar()->maximum(), 2 * view_.line_height());
    settings_.scroll_beyond_last_line = false;
    apply();
    EXPECT_EQ(view_.verticalScrollBar()->maximum(), 0);
}

TEST_F(ScrollingTest, TheViewScrollsTheSetColumnsPastTheLongestLine) {
    open_large();
    const int column = view_.char_width();
    EXPECT_EQ(room_after_the_longest_line(), 4 * column);
    settings_.scroll_beyond_last_column = 12;
    apply();
    EXPECT_EQ(room_after_the_longest_line(), 12 * column);
    // The caret at the end of the line stays in view.
    settings_.scroll_beyond_last_column = 0;
    apply();
    EXPECT_EQ(room_after_the_longest_line(), view_.cursor_rect(longest).width());
}

TEST_F(ScrollingTest, TextThatFitsHasNoSidewaysRange) {
    open("short");
    view_.viewport()->grab();
    EXPECT_EQ(view_.horizontalScrollBar()->maximum(), 0);
}

TEST_F(ScrollingTest, ColumnsPastTheLastOneCountWhereLinesDoNotWrapAtTheView) {
    // The line ends a few characters short of the width of the view, also beside the scroll bar
    // that wrapped text always has.
    open("");
    const int fits = (view_.viewport()->width() - view_.cursor_rect(0).x()) / view_.char_width();
    open(std::string(static_cast<std::size_t>(fits) - 8, 'x'));
    settings_.scroll_beyond_last_column = 40;
    apply();
    EXPECT_GT(view_.horizontalScrollBar()->maximum(), 0);

    view_.set_wrapping(EditorView::Wrapping::column, 500);
    view_.viewport()->grab();
    EXPECT_GT(view_.horizontalScrollBar()->maximum(), 0);

    // More columns than the view is wide, which would give a range if they counted.
    settings_.scroll_beyond_last_column = 400;
    apply();
    for (const auto wrapping : {EditorView::Wrapping::view, EditorView::Wrapping::bounded}) {
        view_.set_wrapping(wrapping, 500);
        view_.viewport()->grab();
        EXPECT_EQ(view_.horizontalScrollBar()->maximum(), 0);
    }
}

TEST(WheelInput, AnglesAreCountedInNotches) {
    const QWheelEvent event(QPointF(), QPointF(), QPoint(), QPoint(60, -240), Qt::NoButton,
                            Qt::NoModifier, Qt::NoScrollPhase, false);
    const core::WheelTurn turn = anvil::ui::wheel_turn(event, u"xcb");
    EXPECT_EQ(turn.x, 0.5);
    EXPECT_EQ(turn.y, -2);
}

TEST(WheelInput, TheSwapOfTheAxesThatQtMakesForAltIsUndone) {
    const auto turn = [](Qt::KeyboardModifiers modifiers, QStringView platform) {
        const QWheelEvent event(QPointF(), QPointF(), QPoint(), QPoint(-120, 0), Qt::NoButton,
                                modifiers, Qt::NoScrollPhase, false);
        return anvil::ui::wheel_turn(event, platform);
    };
    for (const auto* platform : {u"xcb", u"windows"}) {
        EXPECT_EQ(turn(Qt::AltModifier, platform).x, 0);
        EXPECT_EQ(turn(Qt::AltModifier, platform).y, -1);
        EXPECT_EQ(turn(Qt::NoModifier, platform).x, -1);
    }
    for (const auto* platform : {u"wayland", u"cocoa"}) {
        EXPECT_EQ(turn(Qt::AltModifier, platform).x, -1);
        EXPECT_EQ(turn(Qt::AltModifier, platform).y, 0);
    }
}

TEST_F(ScrollingTest, TheScrollBarsAreTheEditorsOwnInTheColorsOfTheView) {
    open_large();
    WorkbenchColors colors{QApplication::palette()};
    colors.set_colors({{"editor.background", QColor("#102030")},
                       {"scrollbarSlider.background", QColor("#ff0000")}});
    view_.set_colors(&colors);
    QApplication::processEvents();
    auto* vertical = qobject_cast<ui::ScrollBar*>(view_.verticalScrollBar());
    auto* horizontal = qobject_cast<ui::ScrollBar*>(view_.horizontalScrollBar());
    ASSERT_NE(vertical, nullptr);
    ASSERT_NE(horizontal, nullptr);
    EXPECT_EQ(vertical->width(), 14);
    EXPECT_EQ(horizontal->height(), 12);
    // The bars take their own room, and no more.
    const auto fills_the_view = [&] {
        EXPECT_EQ(view_.viewport()->width() + vertical->width(), view_.width());
        EXPECT_EQ(view_.viewport()->height() + horizontal->height(), view_.height());
    };
    fills_the_view();
    for (const double level : {3.0, -2.0, 0.0}) {
        settings_.zoom_level = level;
        apply();
        QApplication::processEvents();
        SCOPED_TRACE(level);
        fills_the_view();
    }
    for (ui::ScrollBar* bar : {vertical, horizontal}) {
        QEvent left(QEvent::Leave);
        QApplication::sendEvent(bar, &left);
        const QImage image = bar->grab().toImage();
        EXPECT_EQ(image.pixelColor(bar->slider_rect().center()), QColor("#ff0000"));
        EXPECT_EQ(image.pixelColor(bar->width() - 1, bar->height() - 1), QColor("#102030"));
    }
    // The square between the bars.
    ASSERT_NE(view_.cornerWidget(), nullptr);
    ASSERT_TRUE(view_.cornerWidget()->isVisible());
    EXPECT_EQ(view_.cornerWidget()->grab().toImage().pixelColor(5, 5), QColor("#102030"));

    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        ui::ThemeStore store(colors, ui::themes_directory(),
                             std::make_shared<core::RecordingLogger>());
        view_.verticalScrollBar()->setValue(view_.verticalScrollBar()->maximum() / 3);
        for (const auto* theme : {"Dark 2026", "Light+", "Dark High Contrast"}) {
            ASSERT_TRUE(store.select(theme));
            QApplication::processEvents();
            view_.grab().save(QString::fromUtf8(directory) + "/scroll_bar_editor_" + theme +
                              ".png");
        }
    }
    view_.set_colors(nullptr);
}

class ScrollShadowTest : public ScrollingTest {
protected:
    ScrollShadowTest() {
        set_shadow(QColor(255, 0, 0));
        view_.set_colors(&colors_);
        open_large();
    }
    ~ScrollShadowTest() override {
        view_.set_colors(nullptr);
    }

    void set_shadow(std::optional<QColor> shadow) {
        WorkbenchColors::Colors theme{{"editor.background", background},
                                      {"editorGutter.background", background},
                                      {"editor.lineHighlightBackground", background}};
        if (shadow) {
            theme.emplace("scrollbar.shadow", *shadow);
        }
        colors_.set_colors(theme);
    }

    void scroll_to(int vertical, int horizontal = 0) {
        view_.verticalScrollBar()->setValue(vertical);
        view_.horizontalScrollBar()->setValue(horizontal);
    }

    // The red of the background at (x, y), which only the shadow raises.
    int red(int x, int y) {
        return view_.viewport()->grab().toImage().pixelColor(x, y).red();
    }
    // A column in the gutter with no line number, and one right of all text.
    int gutter() const {
        return 1;
    }
    int beyond() const {
        return view_.viewport()->width() - 2;
    }

    const QColor background{0, 0, 100};
    WorkbenchColors colors_{QApplication::palette()};
};

TEST_F(ScrollShadowTest, AViewScrolledDownHasAShadowThatFadesFromTheTopEdge) {
    scroll_to(400);
    for (const int x : {gutter(), beyond()}) {
        EXPECT_NEAR(red(x, 0), 117, 12) << "half the color, less what half a pixel down loses";
        for (int y = 1; y < 6; ++y) {
            EXPECT_LT(red(x, y), red(x, y - 1)) << x << " " << y;
        }
        EXPECT_GT(red(x, 3), 10);
        EXPECT_EQ(red(x, 6), 0) << "nothing below the shadow";
    }
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        ui::ThemeStore store(colors_, ui::themes_directory(),
                             std::make_shared<core::RecordingLogger>());
        for (const auto* theme : {"Dark 2026", "Dark Modern", "Light+"}) {
            ASSERT_TRUE(store.select(theme));
            QApplication::processEvents();
            view_.grab().save(QString::fromUtf8(directory) + "/scroll_shadow_" + theme + ".png");
        }
    }
}

TEST_F(ScrollShadowTest, TheStartOfTheDocumentHasNoShadow) {
    EXPECT_EQ(red(gutter(), 0), 0);
    EXPECT_EQ(red(beyond(), 0), 0);
    scroll_to(1);
    EXPECT_GT(red(beyond(), 0), 0);
    scroll_to(0);
    EXPECT_EQ(red(beyond(), 0), 0);
}

TEST_F(ScrollShadowTest, ScrollingSidewaysDrawsNone) {
    scroll_to(0, 300);
    ASSERT_EQ(horizontal(), 300);
    for (const int x : {gutter(), beyond()}) {
        EXPECT_EQ(red(x, 0), 0);
        EXPECT_EQ(red(x, view_.viewport()->height() / 2), 0);
    }
    scroll_to(400, 300);
    EXPECT_GT(red(beyond(), 0), 0);
    EXPECT_EQ(red(beyond(), view_.viewport()->height() / 2), 0) << "none at the left edge";
    EXPECT_EQ(red(view_.cursor_rect(0).x() - view_.text_padding() / 2 + 300,
                  view_.viewport()->height() / 2),
              0);
}

TEST_F(ScrollShadowTest, TheShadowHasTheAlphaOfTheThemesColor) {
    scroll_to(400);
    const int opaque = red(beyond(), 0);
    set_shadow(QColor(255, 0, 0, 128));
    EXPECT_NEAR(red(beyond(), 0), opaque / 2, 2);
    set_shadow(QColor(255, 0, 0, 0));
    EXPECT_EQ(red(beyond(), 0), 0);
}

TEST_F(ScrollShadowTest, AThemeWithoutTheColorDrawsNone) {
    scroll_to(400);
    set_shadow(std::nullopt);
    EXPECT_EQ(red(beyond(), 0), 0);
    EXPECT_EQ(view_.viewport()->grab().toImage().pixelColor(beyond(), 0), background);
    view_.set_colors(nullptr);
    EXPECT_EQ(view_.viewport()->grab().toImage().pixelColor(beyond(), 0).rgb(),
              view_.palette().color(QPalette::Base).rgb());
}

TEST_F(ScrollShadowTest, TheShadowFollowsTheZoom) {
    settings_.zoom_level = 4;
    apply();
    scroll_to(400);
    // Six pixels at a factor of 1.2 to the power of 4.
    EXPECT_GT(red(beyond(), 8), 0);
    EXPECT_EQ(red(beyond(), 12), 0);
}

class SmoothScrollingTest : public ScrollingTest {
protected:
    void open_smooth() {
        settings_.smooth_scrolling = true;
        open_large();
        // The scroll bar that painting the long line brought takes its room.
        QApplication::processEvents();
        view_.set_scroll_clock([this] { return now_; });
    }

    // Moves the clock on and lets the view's timer see it.
    void after(std::int64_t milliseconds) {
        now_ += milliseconds;
        QTest::qWait(40);
    }

    // Where a movement asked for at the start of the clock is after `milliseconds`.
    int expected_top(int from, int to, std::int64_t milliseconds) const {
        const core::SmoothScroll movement({0, from}, {0, to}, view_.viewport()->width(),
                                          view_.viewport()->height(), 0);
        return movement.at(milliseconds).top;
    }

    bool touch(const QPoint& pixels, const QPoint& angle, Qt::ScrollPhase phase) {
        const QPointF at(50, 50);
        QWheelEvent event(at, view_.viewport()->mapToGlobal(at), pixels, angle, Qt::NoButton,
                          Qt::NoModifier, phase, false);
        return QApplication::sendEvent(view_.viewport(), &event);
    }

    std::size_t end_of_line(std::size_t line) const {
        return document_->text().line_end(line);
    }
    std::size_t start_of_line(std::size_t line) const {
        return document_->text().line_start(line);
    }

    std::int64_t now_ = 0;
};

TEST_F(SmoothScrollingTest, ANotchOfAWheelMovesTheViewOverTime) {
    open_smooth();
    wheel({0, -120});
    EXPECT_TRUE(view_.scrolling());
    EXPECT_EQ(view_.scroll_target(), QPoint(0, 50));
    EXPECT_EQ(vertical(), 0);
    after(20);
    EXPECT_EQ(vertical(), expected_top(0, 50, 20));
    EXPECT_GT(vertical(), 0);
    EXPECT_LT(vertical(), 50);
    after(40);
    EXPECT_EQ(vertical(), expected_top(0, 50, 60));
    after(65);
    EXPECT_EQ(vertical(), 50);
    EXPECT_FALSE(view_.scrolling()) << "the timer runs only during a movement";
}

TEST_F(SmoothScrollingTest, WithTheSettingOffTheViewIsThereAtOnce) {
    open_large();
    wheel({0, -120});
    EXPECT_EQ(vertical(), 50);
    EXPECT_FALSE(view_.scrolling());
    view_.select_range(core::Selection::caret(start_of_line(60)));
    EXPECT_FALSE(view_.scrolling());
}

TEST_F(SmoothScrollingTest, AMovementEndsByTheClockOfTheSystemToo) {
    settings_.smooth_scrolling = true;
    open_large();
    wheel({0, -120});
    EXPECT_TRUE(view_.scrolling());
    ASSERT_TRUE(QTest::qWaitFor([this] { return !view_.scrolling(); }, 5000));
    EXPECT_EQ(vertical(), 50);
}

TEST_F(SmoothScrollingTest, ATouchpadScrollsAtOnce) {
    open_smooth();
    touch(QPoint(0, -30), QPoint(0, -120), Qt::NoScrollPhase);
    EXPECT_EQ(vertical(), 50) << "an event with pixels";
    touch(QPoint(), QPoint(0, -120), Qt::ScrollUpdate);
    EXPECT_EQ(vertical(), 100) << "an event of a gesture";
    // Small angles, which a touchpad gives where a platform plugin gives nothing else.
    for (int i = 0; i < 6; ++i) {
        touch(QPoint(), QPoint(0, -15), Qt::NoScrollPhase);
    }
    EXPECT_FALSE(view_.scrolling());
    EXPECT_GT(vertical(), 100);
}

TEST_F(SmoothScrollingTest, NotchesInQuickSuccessionAddUpAndStartFromWhereTheViewIs) {
    open_smooth();
    wheel({0, -120});
    after(20);
    const int halfway = vertical();
    wheel({0, -120});
    EXPECT_EQ(view_.scroll_target().y(), 100);
    EXPECT_EQ(vertical(), halfway);
    after(20);
    const core::SmoothScroll second({0, halfway}, {0, 100}, view_.viewport()->width(),
                                    view_.viewport()->height(), 20);
    EXPECT_EQ(vertical(), second.at(40).top);
    after(125);
    EXPECT_EQ(vertical(), 100);
}

TEST_F(SmoothScrollingTest, ATurnThatCannotScrollStartsNothing) {
    open_smooth();
    wheel({0, 120});
    EXPECT_FALSE(view_.scrolling());
}

TEST_F(SmoothScrollingTest, RevealingAFarCaretMovesThereOverTime) {
    open_smooth();
    view_.select_range(core::Selection::caret(start_of_line(80)));
    const int target = view_.scroll_target().y();
    EXPECT_EQ(target, 81 * view_.line_height() - view_.viewport()->height());
    EXPECT_EQ(vertical(), 0);
    after(20);
    EXPECT_EQ(vertical(), expected_top(0, target, 20));
    after(125);
    EXPECT_EQ(vertical(), target);
}

TEST_F(SmoothScrollingTest, PageDownIsOneMovementToWhereItEndsWithoutTheSetting) {
    open_large();
    key(Qt::Key_PageDown);
    key(Qt::Key_PageDown);
    const int without = vertical();
    ASSERT_GT(without, view_.line_height());

    view_.select_range(core::Selection::caret(0));
    ASSERT_EQ(vertical(), 0);
    settings_.smooth_scrolling = true;
    apply();
    view_.set_scroll_clock([this] { return now_; });
    key(Qt::Key_PageDown);
    key(Qt::Key_PageDown);
    EXPECT_EQ(vertical(), 0);
    EXPECT_EQ(view_.scroll_target().y(), without);
    after(125);
    EXPECT_EQ(vertical(), without);
}

TEST_F(SmoothScrollingTest, ARevealOfALineOrLessHappensAtOnce) {
    open_smooth();
    const int lines_in_view = view_.viewport()->height() / view_.line_height();
    // Down to the last line that shows whole, and one more.
    for (int i = 0; i < lines_in_view; ++i) {
        key(Qt::Key_Down);
        ASSERT_FALSE(view_.scrolling()) << i;
    }
    EXPECT_EQ(vertical(), (lines_in_view + 1) * view_.line_height() - view_.viewport()->height());
    key(Qt::Key_Down);
    EXPECT_FALSE(view_.scrolling());
}

TEST_F(SmoothScrollingTest, ARevealSidewaysMovesOverTimeAlsoWhenALineIsAllItMovesDown) {
    open_smooth();
    view_.select_range(core::Selection::caret(end_of_line(0)));
    const int far = view_.scroll_target().x();
    ASSERT_GT(far, 0);
    EXPECT_EQ(horizontal(), 0);
    after(125);
    EXPECT_EQ(horizontal(), far);

    // The last line that shows whole, then one further down and at the left edge.
    const auto lines_in_view =
        static_cast<std::size_t>(view_.viewport()->height() / view_.line_height());
    view_.scroll_to({0, 0});
    view_.select_range(core::Selection::caret(start_of_line(lines_in_view - 1)));
    after(125);
    view_.scroll_to({300, vertical()});
    const int above = vertical();
    view_.select_range(core::Selection::caret(start_of_line(lines_in_view)));
    EXPECT_NE(vertical(), above) << "a line down at once";
    EXPECT_EQ(horizontal(), 300);
    EXPECT_TRUE(view_.scrolling());
    after(125);
    EXPECT_EQ(horizontal(), 0);
}

TEST_F(SmoothScrollingTest, WhatElseMovesAScrollBarEndsTheMovement) {
    open_smooth();
    wheel({0, -1200});
    after(20);
    view_.verticalScrollBar()->setValue(7);
    EXPECT_FALSE(view_.scrolling());
    after(125);
    EXPECT_EQ(vertical(), 7);
    EXPECT_EQ(view_.scroll_target(), QPoint(0, 7));
}

TEST_F(SmoothScrollingTest, GoingToAPlaceAtOnceEndsAMovementThatHasNotLeftIt) {
    open_smooth();
    wheel({0, -120});
    view_.scroll_to({0, 0});
    EXPECT_FALSE(view_.scrolling());
    after(125);
    EXPECT_EQ(vertical(), 0);
}

TEST_F(SmoothScrollingTest, AnotherDocumentEndsTheMovement) {
    open_smooth();
    wheel({0, -120});
    view_.set_document(make_document(std::string(200, '\n')));
    EXPECT_FALSE(view_.scrolling());
    after(125);
    EXPECT_EQ(vertical(), 0);
}

TEST_F(SmoothScrollingTest, TurningTheSettingOffGoesToTheEndOfTheMovement) {
    open_smooth();
    wheel({0, -120});
    settings_.smooth_scrolling = false;
    view_.apply_settings(settings_);
    EXPECT_FALSE(view_.scrolling());
    EXPECT_EQ(vertical(), 50);
}

TEST_F(SmoothScrollingTest, ADragOfTheMouseScrollsAtOnce) {
    open_smooth();
    mouse(QEvent::MouseButtonPress, QPoint(60, 5));
    mouse(QEvent::MouseMove, QPoint(60, view_.viewport()->height() + 200));
    view_.step_drag_scroll(std::chrono::milliseconds(100));
    EXPECT_GT(vertical(), view_.line_height());
    EXPECT_FALSE(view_.scrolling());
    mouse(QEvent::MouseButtonRelease, QPoint(60, view_.viewport()->height() + 200));
}

namespace {

class LineNumberSelectionTest : public EditorViewTest {
protected:
    // The middle of a row, on the line numbers.
    QPoint number(int row) const {
        return {2, row * view_.line_height() + view_.line_height() / 2};
    }
    QPoint at(std::size_t offset) const {
        const QRect caret = view_.cursor_rect(offset);
        return {caret.x() + 1, caret.center().y()};
    }
    void click_at(const QPoint& point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        mouse(QEvent::MouseButtonPress, point, modifiers);
        mouse(QEvent::MouseButtonRelease, point, modifiers);
    }
    std::vector<core::Selection> selections() const {
        return document_->selections().all();
    }
};

} // namespace

// What VS Code selects for the same gestures (scripts/generate-line-selection-cases.mjs).
TEST_F(LineNumberSelectionTest, TheRecordedGesturesSelectWhatVsCodeSelects) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/line_selection_cases.json");
    ASSERT_TRUE(file.is_open());
    const auto recorded = nlohmann::json::parse(file);
    ASSERT_GT(recorded["cases"].size(), 500u);
    int number_of_case = 0;
    for (const auto& example : recorded["cases"]) {
        ++number_of_case;
        const auto lines = example["lines"].get<std::vector<std::string>>();
        std::string content = lines.front();
        for (std::size_t line = 1; line < lines.size(); ++line) {
            content += "\n" + lines[line];
        }
        open(content);
        const auto offset = [this](const nlohmann::json& line, const nlohmann::json& column) {
            return document_->text().offset_at(
                {line.get<std::size_t>() - 1, column.get<std::size_t>() - 1});
        };
        const auto& events = example["events"];
        for (std::size_t i = 0; i < events.size(); ++i) {
            const auto& event = events[i];
            Qt::KeyboardModifiers modifiers;
            modifiers.setFlag(Qt::ShiftModifier, event["shift"].get<bool>());
            modifiers.setFlag(Qt::AltModifier, event["alt"].get<bool>());
            const QPoint point = event["numbers"].get<bool>()
                                     ? number(event["line"].get<int>() - 1)
                                     : at(offset(event["line"], event["column"]));
            if (event["drag"].get<bool>()) {
                mouse(QEvent::MouseMove, point, modifiers);
            } else {
                if (event["count"] == 3) {
                    click_at(point, modifiers);
                    mouse(QEvent::MouseButtonDblClick, point, modifiers);
                    mouse(QEvent::MouseButtonRelease, point, modifiers);
                }
                mouse(QEvent::MouseButtonPress, point, modifiers);
            }
            if (i + 1 == events.size() || !events[i + 1]["drag"].get<bool>()) {
                mouse(QEvent::MouseButtonRelease, point, modifiers);
            }
            std::vector<core::Selection> expected;
            for (const auto& selection : event["selections"]) {
                expected.push_back(
                    {offset(selection[0], selection[1]), offset(selection[2], selection[3])});
            }
            std::vector<core::Selection> actual = selections();
            const auto by_position = [](const core::Selection& a, const core::Selection& b) {
                return std::pair(a.anchor, a.active) < std::pair(b.anchor, b.active);
            };
            std::ranges::sort(expected, by_position);
            std::ranges::sort(actual, by_position);
            ASSERT_EQ(actual, expected)
                << "case " << number_of_case << " event " << i << ": " << example.dump();
        }
    }
}

TEST_F(LineNumberSelectionTest, TheModifierDropsALineThatIsSelectedAndAddsOneBesideAnother) {
    open("a\nb\nc\nd");
    click_at(number(3));
    click_at(number(2), Qt::AltModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{4, 6}, {6, 7}}));
    click_at(number(1), Qt::AltModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 4}, {4, 6}, {6, 7}}));
    click_at(number(2), Qt::AltModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 4}, {6, 7}}));
}

TEST_F(LineNumberSelectionTest, LinesAreSelectedInColumnSelectionModeAndWithEitherModifier) {
    open("one\ntwo\nthree");
    core::EditorSettings settings;
    settings.column_selection = true;
    settings.multi_cursor_modifier = core::MultiCursorModifier::ctrl_cmd;
    view_.apply_settings(settings);
    mouse(QEvent::MouseButtonPress, number(0));
    mouse(QEvent::MouseMove, number(1));
    mouse(QEvent::MouseButtonRelease, number(1));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 8}}));
    click_at(number(2), Qt::AltModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{8, 13}}));
    click_at(number(0), Qt::ControlModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 4}, {8, 13}}));
}

TEST_F(LineNumberSelectionTest, AShiftClickExtendsByCharactersOnceTheLineSelectionIsGone) {
    open("one\ntwo\nthree");
    click_at(number(0));
    click_at(at(10), Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{0, 13}));

    click_at(number(0));
    key(Qt::Key_Right);
    click_at(at(10), Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{4, 10}));

    // The same range, selected by dragging over the text instead.
    click_at(number(0));
    mouse(QEvent::MouseButtonPress, at(0));
    mouse(QEvent::MouseMove, at(4));
    mouse(QEvent::MouseButtonRelease, at(4));
    ASSERT_EQ(primary(), (core::Selection{0, 4}));
    click_at(at(10), Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{0, 10}));

    // A change to the text that leaves the selection where it is.
    click_at(number(0));
    const auto change = document_->apply_edits({{{core::Edit{13, 13, "!"}}}});
    ASSERT_TRUE(change.has_value());
    view_.document_changed_elsewhere(*change);
    ASSERT_EQ(primary(), (core::Selection{0, 4}));
    click_at(at(10), Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{0, 10}));
}

TEST_F(LineNumberSelectionTest, WrappedRowsAreTheLinesThatADragGoesBy) {
    view_.set_wrapping(EditorView::Wrapping::column, 10);
    open(std::string(25, 'a') + "\n" + std::string(25, 'b') + "\n" + std::string(25, 'c'));
    // A click on any row of a line selects the whole line.
    click_at(number(4));
    EXPECT_EQ(primary(), (core::Selection{26, 52}));
    // Beyond the line it started on, a drag goes by rows.
    mouse(QEvent::MouseButtonPress, number(4));
    mouse(QEvent::MouseMove, number(7));
    EXPECT_EQ(primary(), (core::Selection{26, 72}));
    mouse(QEvent::MouseMove, number(1));
    EXPECT_EQ(primary(), (core::Selection{52, 10}));
    mouse(QEvent::MouseMove, number(5));
    EXPECT_EQ(primary(), (core::Selection{26, 52}));
    mouse(QEvent::MouseButtonRelease, number(5));
}

TEST_F(LineNumberSelectionTest, ADoubleClickOnANumberIsAClickAndATripleClickDragsByLines) {
    open("one two\nthree four\nfive");
    click_at(number(1));
    mouse(QEvent::MouseButtonDblClick, number(1));
    mouse(QEvent::MouseButtonRelease, number(1));
    EXPECT_EQ(primary(), (core::Selection{8, 19}));

    const QPoint inside = at(2);
    click_at(inside);
    mouse(QEvent::MouseButtonDblClick, inside);
    mouse(QEvent::MouseButtonRelease, inside);
    mouse(QEvent::MouseButtonPress, inside);
    EXPECT_EQ(primary(), (core::Selection{0, 8}));
    mouse(QEvent::MouseMove, at(10));
    EXPECT_EQ(primary(), (core::Selection{0, 19}));
    mouse(QEvent::MouseButtonRelease, at(10));

    // A third click with Shift keeps the word of the two before it, and drags on by lines. The
    // click elsewhere keeps these from counting as more of the clicks above.
    click_at(at(21));
    click_at(inside);
    mouse(QEvent::MouseButtonDblClick, inside);
    mouse(QEvent::MouseButtonRelease, inside);
    mouse(QEvent::MouseButtonPress, inside, Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{0, 3}));
    mouse(QEvent::MouseMove, at(10), Qt::ShiftModifier);
    EXPECT_EQ(primary(), (core::Selection{0, 19}));
    mouse(QEvent::MouseButtonRelease, at(10), Qt::ShiftModifier);
}

TEST_F(LineNumberSelectionTest, ADragPastTheTopOrBottomKeepsSelectingLinesAsItScrolls) {
    std::string lines;
    for (int line = 0; line < 100; ++line) {
        lines += "abcd\n";
    }
    open(lines);
    view_.scroll_to({0, 20 * view_.line_height()});
    mouse(QEvent::MouseButtonPress, number(2));
    const std::size_t anchor = 22 * 5;
    ASSERT_EQ(primary(), (core::Selection{anchor, anchor + 5}));
    mouse(QEvent::MouseMove, {2, view_.viewport()->height() + 40});
    view_.step_drag_scroll(std::chrono::milliseconds(200));
    const auto last = static_cast<std::size_t>(
        (view_.verticalScrollBar()->value() + view_.viewport()->height() - 1) /
        view_.line_height());
    EXPECT_GT(last, 25u);
    EXPECT_EQ(primary(), (core::Selection{anchor, (last + 1) * 5}));

    mouse(QEvent::MouseMove, {2, -40});
    view_.step_drag_scroll(std::chrono::seconds(60));
    EXPECT_EQ(view_.verticalScrollBar()->value(), 0);
    EXPECT_EQ(primary(), (core::Selection{anchor + 5, 0}));
    mouse(QEvent::MouseButtonRelease, {2, -40});
}

namespace {

// A hundred lines of forty characters, in an editor that shows about sixteen of them.
class DragScrollingTest : public EditorViewTest {
protected:
    static constexpr std::size_t line_length = 41;

    void SetUp() override {
        std::string lines;
        for (int line = 0; line < 100; ++line) {
            lines += std::string(40, 'a') + "\n";
        }
        lines += std::string(40, 'z');
        open(lines);
        view_.scroll_to({0, 20 * view_.line_height()});
        QApplication::processEvents();
    }

    int height() const {
        return view_.viewport()->height();
    }
    int width() const {
        return view_.viewport()->width();
    }
    int line_height() const {
        return view_.line_height();
    }
    int top() const {
        return view_.verticalScrollBar()->value();
    }
    int left() const {
        return view_.horizontalScrollBar()->value();
    }
    static std::size_t offset_of(std::size_t line, std::size_t column) {
        return line * line_length + column;
    }
    // The middle of the row that shows `line`.
    int y_of(std::size_t line) const {
        return static_cast<int>(line) * line_height() + line_height() / 2 - top();
    }
    int x_of(std::size_t column) const {
        return view_.cursor_rect(offset_of(20, column)).x() + 1;
    }
    // Presses at a column of a line in view and moves to `to`.
    void drag_from(std::size_t line, std::size_t column, const QPoint& to) {
        mouse(QEvent::MouseButtonPress, {x_of(column), y_of(line)});
        mouse(QEvent::MouseMove, to);
    }
    void step(int milliseconds) {
        view_.step_drag_scroll(std::chrono::milliseconds(milliseconds));
    }
    std::size_t first_line_in_view() const {
        return static_cast<std::size_t>(top() / line_height());
    }
    std::size_t last_line_in_view() const {
        return static_cast<std::size_t>((top() + height() - 1) / line_height());
    }
    // How far a step of this duration scrolls for a pointer `outside` pixels past an edge.
    int distance(int outside, int milliseconds) const {
        const double speed = core::drag_scroll_speed(static_cast<double>(outside) / line_height(),
                                                     static_cast<double>(height()) / line_height());
        return static_cast<int>(speed * milliseconds / 1000.0 * line_height());
    }
};

} // namespace

TEST_F(DragScrollingTest, BelowTheEditorItScrollsAtTheSpeedOfTheDistance) {
    const std::size_t anchor = offset_of(22, 3);
    for (const int outside : {1, 2 * view_.line_height(), 10 * view_.line_height()}) {
        mouse(QEvent::MouseButtonRelease, {0, 0});
        view_.scroll_to({0, 20 * line_height()});
        drag_from(22, 3, {x_of(7), height() + outside});
        EXPECT_TRUE(view_.drag_scrolling());
        // The move itself selects, and scrolls nothing yet.
        EXPECT_EQ(top(), 20 * line_height()) << outside;
        EXPECT_EQ(primary(), (core::Selection{anchor, offset_of(last_line_in_view(), 7)}));
        step(100);
        EXPECT_EQ(top(), 20 * line_height() + distance(outside, 100)) << outside;
        EXPECT_EQ(primary(), (core::Selection{anchor, offset_of(last_line_in_view(), 7)}));
    }
}

TEST_F(DragScrollingTest, AboveTheEditorItSelectsFromTheStartOfTheFirstLineInView) {
    drag_from(25, 3, {x_of(7), -view_.line_height()});
    EXPECT_EQ(primary(), (core::Selection{offset_of(25, 3), offset_of(20, 0)}));
    step(100);
    EXPECT_EQ(top(), 20 * line_height() - distance(line_height(), 100));
    EXPECT_EQ(primary(), (core::Selection{offset_of(25, 3), offset_of(first_line_in_view(), 0)}));
    step(60'000);
    EXPECT_EQ(top(), 0);
    EXPECT_EQ(primary(), (core::Selection{offset_of(25, 3), 0}));
}

TEST_F(DragScrollingTest, WithNothingMoreBelowItSelectsToTheEndOfTheText) {
    drag_from(22, 3, {x_of(7), height() + 5});
    step(60'000);
    EXPECT_EQ(top(), view_.verticalScrollBar()->maximum());
    EXPECT_EQ(primary(), (core::Selection{offset_of(22, 3), offset_of(100, 40)}));
}

TEST_F(DragScrollingTest, StepsTooSmallForAPixelAddUp) {
    drag_from(22, 3, {x_of(7), height() + 1});
    const int before = top();
    for (int i = 0; i < 100; ++i) {
        step(1);
    }
    EXPECT_NEAR(top() - before, distance(1, 100), 1);
}

TEST_F(DragScrollingTest, ComingBackReleasingOrLosingTheButtonEndsIt) {
    const QPoint below(x_of(7), height() + 40);
    const QPoint inside(x_of(7), height() / 2);
    drag_from(22, 3, below);
    mouse(QEvent::MouseMove, inside);
    EXPECT_FALSE(view_.drag_scrolling());
    int rested = top();
    step(1000);
    EXPECT_EQ(top(), rested);

    mouse(QEvent::MouseMove, below);
    ASSERT_TRUE(view_.drag_scrolling());
    mouse(QEvent::MouseButtonRelease, below);
    EXPECT_FALSE(view_.drag_scrolling());
    rested = top();
    step(1000);
    EXPECT_EQ(top(), rested);
    mouse(QEvent::MouseMove, below);
    EXPECT_FALSE(view_.drag_scrolling());

    // A press after a release that went elsewhere.
    mouse(QEvent::MouseButtonPress, inside);
    mouse(QEvent::MouseMove, below);
    ASSERT_TRUE(view_.drag_scrolling());
    mouse(QEvent::MouseButtonPress, inside);
    EXPECT_FALSE(view_.drag_scrolling());
}

TEST_F(DragScrollingTest, AnotherDocumentLosingTheFocusAndHidingEndIt) {
    const QPoint below(x_of(7), height() + 40);
    drag_from(22, 3, below);
    ASSERT_TRUE(view_.drag_scrolling());
    view_.set_document(make_document("other"));
    EXPECT_FALSE(view_.drag_scrolling());
    mouse(QEvent::MouseMove, below);
    EXPECT_FALSE(view_.drag_scrolling());

    mouse(QEvent::MouseButtonPress, {5, 5});
    mouse(QEvent::MouseMove, below);
    ASSERT_TRUE(view_.drag_scrolling());
    QFocusEvent lost(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
    QApplication::sendEvent(&view_, &lost);
    EXPECT_FALSE(view_.drag_scrolling());

    mouse(QEvent::MouseButtonPress, {5, 5});
    mouse(QEvent::MouseMove, below);
    ASSERT_TRUE(view_.drag_scrolling());
    view_.hide();
    EXPECT_FALSE(view_.drag_scrolling());
}

TEST_F(DragScrollingTest, ItScrollsByItselfWhileThePointerRests) {
    drag_from(22, 3, {x_of(7), height() + 40});
    const int before = top();
    EXPECT_TRUE(QTest::qWaitFor([&] { return top() > before + 3 * line_height(); }, 5000));
    mouse(QEvent::MouseButtonRelease, {x_of(7), height() + 40});
}

TEST_F(DragScrollingTest, AnAddedCursorIsDraggedAlongToo) {
    view_.select_range(core::Selection::caret(offset_of(20, 0)));
    view_.scroll_to({0, 20 * line_height()});
    mouse(QEvent::MouseButtonPress, {x_of(3), y_of(22)}, Qt::AltModifier);
    mouse(QEvent::MouseMove, {x_of(7), height() + 40}, Qt::AltModifier);
    step(200);
    EXPECT_EQ(
        document_->selections().all(),
        (std::vector<core::Selection>{core::Selection::caret(offset_of(20, 0)),
                                      {offset_of(22, 3), offset_of(last_line_in_view(), 7)}}));
}

TEST_F(DragScrollingTest, PastASideItScrollsAndSelectsToThatEndOfThePointersLine) {
    open(std::string(500, 'a') + "\nshort\n" + std::string(500, 'b'));
    const int row = line_height() + line_height() / 2;
    mouse(QEvent::MouseButtonPress, {view_.cursor_rect(2).x() + 1, line_height() / 2});
    mouse(QEvent::MouseMove, {width() + 30, line_height() / 2});
    ASSERT_TRUE(view_.drag_scrolling());
    EXPECT_EQ(primary(), (core::Selection{2, 500}));
    EXPECT_EQ(left(), 0);
    step(100);
    const int scrolled = left();
    EXPECT_GT(scrolled, 0);
    EXPECT_EQ(primary(), (core::Selection{2, 500}));
    EXPECT_EQ(top(), 0);

    // The line numbers are left of the editor.
    mouse(QEvent::MouseMove, {2, line_height() / 2});
    ASSERT_TRUE(view_.drag_scrolling());
    EXPECT_EQ(primary(), (core::Selection{2, 0}));
    step(20);
    EXPECT_LT(left(), scrolled);
    step(60'000);
    EXPECT_EQ(left(), 0);

    mouse(QEvent::MouseMove, {width() + 30, row});
    EXPECT_EQ(primary(), (core::Selection{2, 506}));
}

TEST_F(DragScrollingTest, ARectanglePastASideReachesTheEndOfThePointersLine) {
    open(std::string(300, 'a') + "\n" + std::string(300, 'b'));
    click(1);
    mouse(QEvent::MouseButtonPress, {view_.cursor_rect(1).x() + 1, line_height() / 2},
          Qt::AltModifier | Qt::ShiftModifier);
    mouse(QEvent::MouseMove, {width() + 30, line_height() + line_height() / 2},
          Qt::AltModifier | Qt::ShiftModifier);
    EXPECT_EQ(document_->selections().all(), (std::vector<core::Selection>{{1, 300}, {302, 601}}));
}

TEST_F(DragScrollingTest, WrappedRowsAreTheLinesThatItGoesBy) {
    view_.set_wrapping(EditorView::Wrapping::column, 10);
    open(std::string(2000, 'a'));
    view_.scroll_to({0, 20 * line_height()});
    mouse(QEvent::MouseButtonPress, {view_.cursor_rect(223).x() + 1, 2 * line_height() + 2});
    mouse(QEvent::MouseMove, {200, -5});
    EXPECT_EQ(primary(), (core::Selection{223, 200}));
    mouse(QEvent::MouseMove, {width() + 30, 2});
    EXPECT_EQ(primary(), (core::Selection{223, 210}));
}

namespace {

class EditorViewPairsTest : public EditorViewTest {
protected:
    void open_with_pairs(std::string_view text) {
        open(text);
        view_.set_typing_rules_source([this] { return core::TypingRules{.pairs = &pairs_}; });
    }
    std::string text() const {
        return document_->text().to_string();
    }
    void commit(const QString& committed) {
        QInputMethodEvent event;
        event.setCommitString(committed);
        QApplication::sendEvent(&view_, &event);
    }

    const core::PairRules pairs_ =
        core::pair_rules(*core::builtin_language_pairs("cpp"), core::LanguageComments{});
};

TEST_F(EditorViewPairsTest, TypedKeysCompleteStepOverAndDeletePairs) {
    open_with_pairs("");
    type("f(");
    EXPECT_EQ(text(), "f()");
    type("a)");
    EXPECT_EQ(text(), "f(a)");
    EXPECT_EQ(document_->selections().primary(), core::Selection::caret(4));
    type("[");
    key(Qt::Key_Backspace);
    EXPECT_EQ(text(), "f(a)");
}

TEST_F(EditorViewPairsTest, APairSurvivesAChangeThatAnotherViewOrAnExtensionMade) {
    open_with_pairs("");
    type("f(");
    const core::Edit edit{0, 0, "x"};
    view_.document_changed_elsewhere(document_->apply_edits(std::span(&edit, 1)).value());
    type(")");
    EXPECT_EQ(text(), "xf()");
    EXPECT_EQ(document_->selections().primary(), core::Selection::caret(4));
}

TEST_F(EditorViewPairsTest, APairIsForgottenAfterAChangeThatTheViewWasNotToldAbout) {
    open_with_pairs("");
    type("f(");
    const core::Edit edit{0, 0, "x"};
    ASSERT_TRUE(document_->apply_edits(std::span(&edit, 1)).has_value());
    view_.document_changed_elsewhere();
    type(")");
    EXPECT_EQ(text(), "xf())");
}

TEST_F(EditorViewPairsTest, ACharacterThatAnInputMethodCommitsCompletesItsPair) {
    open_with_pairs("");
    commit("\"");
    EXPECT_EQ(text(), "\"\"");
    commit("a(");
    EXPECT_EQ(text(), "\"a(\"");
}

TEST_F(EditorViewPairsTest, TheClosingPartOfALongerOpeningFollowsTheTypedCharacter) {
    open_with_pairs("");
    QSignalSpy changes(&view_, &EditorView::text_changed);
    type("/*");
    EXPECT_EQ(text(), "/**/");
    EXPECT_EQ(document_->selections().primary(), core::Selection::caret(2));
    // `/`, `*` and the closing part are told of one by one.
    EXPECT_EQ(changes.count(), 3);
}

TEST_F(EditorViewPairsTest, TheSelectionIsSurrounded) {
    open_with_pairs("word");
    set_selections({{0, 4}});
    type("{");
    EXPECT_EQ(text(), "{word}");
}

TEST_F(EditorViewPairsTest, WithoutASourceOfRulesNothingIsCompleted) {
    open("");
    type("(");
    EXPECT_EQ(text(), "(");
}

} // namespace

namespace {

TEST_F(EditorViewPairsTest, EnterAndTabGoByTheIndentationRules) {
    const core::IndentSupport indent =
        core::IndentSupport::create({{"{", "}"}}, *core::builtin_language_indentation("cpp"));
    open_with_pairs("");
    view_.set_typing_rules_source(
        [&] { return core::TypingRules{.pairs = &pairs_, .indent = &indent}; });
    type("{");
    key(Qt::Key_Return);
    EXPECT_EQ(text(), "{\n    \n}");
    // The line that was left blank loses its indentation, and gets it back with Tab.
    key(Qt::Key_Return);
    EXPECT_EQ(text(), "{\n\n    \n}");
    key(Qt::Key_Up);
    key(Qt::Key_Tab);
    EXPECT_EQ(text(), "{\n    \n\n}");
}

TEST_F(EditorViewPairsTest, IndentAndOutdentLineKeepTheAlignmentOfABlockComment) {
    const core::IndentSupport indent = core::IndentSupport::create(
        {{"{", "}"}}, *core::builtin_language_indentation("javascript"));
    core::EditorSettings settings;
    settings.detect_indentation = false;
    view_.apply_settings(settings);
    open_with_pairs("  /**\n   * text");
    view_.set_typing_rules_source(
        [&] { return core::TypingRules{.pairs = &pairs_, .indent = &indent}; });
    set_selections({core::Selection::caret(12)});
    view_.indent_lines();
    EXPECT_EQ(text(), "  /**\n     * text");
    view_.outdent_lines();
    EXPECT_EQ(text(), "  /**\n * text");
}

TEST_F(EditorViewPairsTest, EnterWritesTheIndentationOfTheDocument) {
    core::EditorSettings settings;
    settings.insert_spaces = false;
    settings.detect_indentation = false;
    view_.apply_settings(settings);
    open("    x");
    set_selections({core::Selection::caret(5)});
    key(Qt::Key_Return);
    EXPECT_EQ(document_->text().to_string(), "    x\n\t");
}

} // namespace

namespace {

TEST_F(EditorViewPairsTest, BackspaceInIndentationDeletesALevelAndAPairIsStillDeletedThere) {
    open_with_pairs("    a\n        ");
    set_selections({core::Selection::caret(14)});
    key(Qt::Key_Backspace);
    EXPECT_EQ(text(), "    a\n    ");
    type("(");
    EXPECT_EQ(text(), "    a\n    ()");
    key(Qt::Key_Backspace);
    EXPECT_EQ(text(), "    a\n    ");
}

TEST_F(EditorViewPairsTest, TheUseTabStopsSettingAppliesToTheOpenDocumentAndTheNext) {
    open("        x");
    core::EditorSettings settings;
    settings.use_tab_stops = false;
    view_.apply_settings(settings);
    set_selections({core::Selection::caret(8)});
    key(Qt::Key_Backspace);
    EXPECT_EQ(document_->text().to_string(), "       x");
    open("        x");
    set_selections({core::Selection::caret(8)});
    key(Qt::Key_Backspace);
    EXPECT_EQ(document_->text().to_string(), "       x");
}

} // namespace

namespace {

class EditorViewContextMenuTest : public EditorViewTest {
protected:
    // Asks for the menu as the system does after a right click at `position` of the viewport.
    void right_click(const QPoint& position) {
        QContextMenuEvent event(QContextMenuEvent::Mouse, position,
                                view_.viewport()->mapToGlobal(position));
        QApplication::sendEvent(view_.viewport(), &event);
    }
    void right_click_on(std::size_t offset) {
        right_click(view_.cursor_rect(offset).center());
    }
    // As the menu key does: the position of the event says nothing about the text.
    void menu_key() {
        QContextMenuEvent event(QContextMenuEvent::Keyboard, QPoint(1, 1),
                                view_.viewport()->mapToGlobal(QPoint(1, 1)));
        QApplication::sendEvent(view_.viewport(), &event);
    }
    QPoint below_the_caret(std::size_t offset) {
        const QRect caret = view_.cursor_rect(offset);
        return view_.viewport()->mapToGlobal(QPoint(caret.left(), caret.bottom() + 1));
    }
    std::vector<core::Selection> selections() const {
        return document_->selections().all();
    }
};

TEST_F(EditorViewContextMenuTest, ARightClickOutsideTheSelectionsPutsOneCaretUnderThePointer) {
    open("alpha beta\ngamma delta");
    set_selections({{0, 5}, core::Selection::caret(13)});
    QSignalSpy requests(&view_, &EditorView::context_menu_requested);
    QSignalSpy moves(&view_, &EditorView::selections_changed);
    const QPoint point = view_.cursor_rect(8).center();
    right_click(point);
    EXPECT_EQ(selections(), (std::vector{core::Selection::caret(8)}));
    EXPECT_EQ(moves.count(), 1);
    ASSERT_EQ(requests.count(), 1);
    EXPECT_EQ(requests.at(0).at(0).toPoint(), view_.viewport()->mapToGlobal(point));
    EXPECT_TRUE(view_.hasFocus());
}

TEST_F(EditorViewContextMenuTest, ARightClickInASelectionOrAtItsEndsKeepsEverySelection) {
    open("alpha beta\ngamma delta");
    const std::vector<core::Selection> kept{{9, 6}, core::Selection::caret(13), {17, 22}};
    for (const std::size_t offset : {6u, 7u, 9u, 13u, 17u, 20u, 22u}) {
        set_selections(kept);
        QSignalSpy requests(&view_, &EditorView::context_menu_requested);
        right_click_on(offset);
        EXPECT_EQ(selections(), kept) << offset;
        EXPECT_EQ(requests.count(), 1) << offset;
    }
    for (const std::size_t offset : {5u, 10u, 12u, 16u}) {
        set_selections(kept);
        right_click_on(offset);
        EXPECT_EQ(selections(), (std::vector{core::Selection::caret(offset)})) << offset;
    }
}

TEST_F(EditorViewContextMenuTest, ARightClickBelowTheTextIsOneAtItsEnd) {
    open("alpha beta\ngamma delta");
    const QPoint below(view_.cursor_rect(2).center().x(), 3 * view_.line_height());
    set_selections({core::Selection::caret(2)});
    right_click(below);
    EXPECT_EQ(selections(), (std::vector{core::Selection::caret(22)}));

    set_selections({{17, 22}});
    right_click(below);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{17, 22}}));
}

TEST_F(EditorViewContextMenuTest, TheLineNumbersHaveNoMenu) {
    open("alpha\nbeta");
    set_selections({core::Selection::caret(3)});
    QSignalSpy requests(&view_, &EditorView::context_menu_requested);
    const int line_start = view_.cursor_rect(0).left() - view_.text_padding();
    right_click(QPoint(line_start - 1, view_.line_height() + 2));
    EXPECT_EQ(requests.count(), 0);
    EXPECT_EQ(selections(), (std::vector{core::Selection::caret(3)}));
    // The space between the numbers and the text belongs to the text.
    right_click(QPoint(line_start, view_.line_height() + 2));
    EXPECT_EQ(requests.count(), 1);
    EXPECT_EQ(selections(), (std::vector{core::Selection::caret(6)}));
}

TEST_F(EditorViewContextMenuTest, TheMenuKeyAsksBelowTheCaretAndLeavesItWhereItIs) {
    open("alpha\nbeta");
    set_selections({{0, 2}, {8, 7}});
    const std::vector<core::Selection> kept = selections();
    QSignalSpy requests(&view_, &EditorView::context_menu_requested);
    menu_key();
    ASSERT_EQ(requests.count(), 1);
    EXPECT_EQ(requests.at(0).at(0).toPoint(),
              below_the_caret(document_->selections().primary().active));
    EXPECT_EQ(selections(), kept);
}

TEST_F(EditorViewContextMenuTest, TheMenuKeyScrollsToTheCaretAtOnce) {
    std::string lines;
    for (int i = 0; i < 200; ++i) {
        lines += "line\n";
    }
    for (const bool smooth : {false, true}) {
        core::EditorSettings settings;
        settings.smooth_scrolling = smooth;
        view_.apply_settings(settings);
        open(lines);
        const std::size_t far = 150 * 5;
        set_selections({core::Selection::caret(far)});
        view_.scroll_to({0, 0});
        QSignalSpy requests(&view_, &EditorView::context_menu_requested);
        view_.request_context_menu_at_caret();
        EXPECT_FALSE(view_.scrolling()) << smooth;
        EXPECT_TRUE(view_.viewport()->rect().contains(view_.cursor_rect(far))) << smooth;
        ASSERT_EQ(requests.count(), 1) << smooth;
        EXPECT_EQ(requests.at(0).at(0).toPoint(), below_the_caret(far)) << smooth;
    }
}

TEST_F(EditorViewContextMenuTest, AViewWithoutADocumentHasNoMenu) {
    view_.show();
    QSignalSpy requests(&view_, &EditorView::context_menu_requested);
    right_click(QPoint(100, 10));
    menu_key();
    view_.request_context_menu_at_caret();
    EXPECT_EQ(requests.count(), 0);
}

} // namespace

namespace {

class EditorViewMarksTest : public EditorViewTest {
protected:
    const QColor background_{"#101010"};
    const QColor bracket_{"#ff0000"};
    const QColor bracket_border_{"#00ff00"};
    const QColor selection_match_{"#0000ff"};
    const QColor selection_match_border_{"#ffff00"};
    const QColor word_{"#ff00ff"};
    const QColor word_border_{"#00ffff"};
    const QColor selected_{"#808080"};

    void open_themed(std::string_view text) {
        set_theme(true, true, true);
        view_.set_colors(&colors_);
        open(text);
        view_.set_find_state_source([this] { return find_; });
    }
    void set_theme(bool brackets, bool selection_matches, bool words) {
        WorkbenchColors::Colors theme{{"editor.background", background_},
                                      {"editor.lineHighlightBackground", background_},
                                      {"editor.selectionBackground", selected_}};
        if (brackets) {
            theme["editorBracketMatch.background"] = bracket_;
            theme["editorBracketMatch.border"] = bracket_border_;
        }
        if (selection_matches) {
            theme["editor.selectionHighlightBackground"] = selection_match_;
            theme["editor.selectionHighlightBorder"] = selection_match_border_;
        }
        if (words) {
            theme["editor.wordHighlightBackground"] = word_;
            theme["editor.wordHighlightBorder"] = word_border_;
        }
        colors_.set_colors(theme);
    }
    void select(core::Selection selection) {
        view_.select_range(selection);
    }
    void caret(std::size_t offset) {
        select(core::Selection::caret(offset));
    }
    // The color behind the character at `offset`, and the one along the top of its cell.
    QColor behind(std::size_t offset, int down = 2) {
        QApplication::processEvents();
        const QRect cell = view_.cursor_rect(offset);
        return view_.viewport()->grab().toImage().pixelColor(cell.x() + 3, cell.y() + down);
    }
    QColor along_top(std::size_t offset) {
        return behind(offset, 0);
    }
    // The offsets whose cells have `color` behind them.
    std::vector<std::size_t> marked(const QColor& color) {
        QApplication::processEvents();
        const QImage image = view_.viewport()->grab().toImage();
        std::vector<std::size_t> offsets;
        for (std::size_t offset = 0; offset < document_->text().size(); ++offset) {
            const QRect cell = view_.cursor_rect(offset);
            const QPoint probe(cell.x() + 3, cell.y() + 2);
            if (image.rect().contains(probe) && image.pixelColor(probe) == color) {
                offsets.push_back(offset);
            }
        }
        return offsets;
    }
    using Offsets = std::vector<std::size_t>;

    WorkbenchColors colors_{QApplication::palette()};
    EditorView::FindState find_;
};

TEST_F(EditorViewMarksTest, TheBracketsOfTheCaretsPairAreBoxed) {
    open_themed("a(bc)d");
    caret(1);
    EXPECT_EQ(marked(bracket_), (Offsets{1, 4}));
    EXPECT_EQ(along_top(1), bracket_border_);
    EXPECT_EQ(along_top(4), bracket_border_);
    EXPECT_EQ(along_top(2), background_);
    caret(0);
    EXPECT_EQ(marked(bracket_), Offsets{});
}

TEST_F(EditorViewMarksTest, ABracketInAStringIsNotBoxedWhereTheDocumentHasAHighlighter) {
    open_themed(R"j(f("("))j");
    caret(1);
    EXPECT_EQ(marked(bracket_), Offsets{}) << "without a highlighter, the call has no partner";
    view_.set_highlighter(std::make_shared<FakeHighlighter>(
        document_, std::map<std::string, std::string>{{R"j("(")j", "string.quoted.double"}}));
    EXPECT_EQ(marked(bracket_), (Offsets{1, 5}));
    caret(3);
    EXPECT_EQ(marked(bracket_), (Offsets{1, 5})) << "the pair around a bracket in a string";
}

TEST_F(EditorViewMarksTest, GoToBracketAndExpandSelectionLeaveOutTheBracketsOfStrings) {
    open_themed(R"j(f("(") x)j");
    view_.set_highlighter(std::make_shared<FakeHighlighter>(
        document_, std::map<std::string, std::string>{{R"j("(")j", "string.quoted.double"}}));
    caret(3);
    view_.jump_to_bracket();
    EXPECT_EQ(document_->selections().primary(), core::Selection::caret(5));
    caret(3);
    view_.expand_selection();
    EXPECT_EQ(document_->selections().primary(), (core::Selection{2, 5}));
    view_.expand_selection();
    EXPECT_EQ(document_->selections().primary(), (core::Selection{1, 6}));
}

TEST_F(EditorViewMarksTest, TheMatchBracketsSettingChoosesWhatIsBoxed) {
    open_themed("a(bc)d");
    caret(3);
    EXPECT_EQ(marked(bracket_), (Offsets{1, 4}));
    core::EditorSettings settings;
    settings.match_brackets = core::MatchBrackets::near;
    view_.apply_settings(settings);
    EXPECT_EQ(marked(bracket_), Offsets{});
    caret(1);
    EXPECT_EQ(marked(bracket_), (Offsets{1, 4}));
    settings.match_brackets = core::MatchBrackets::never;
    view_.apply_settings(settings);
    EXPECT_EQ(marked(bracket_), Offsets{});
}

TEST_F(EditorViewMarksTest, ABracketIsBoxedWhenItsPartnerAndTheCaretAreScrolledAway) {
    std::string text = "(\n";
    for (int i = 0; i < 100; ++i) {
        text += "x\n";
    }
    text += ")";
    open_themed(text);
    caret(1);
    view_.verticalScrollBar()->setValue(view_.verticalScrollBar()->maximum());
    EXPECT_EQ(behind(text.size() - 1), bracket_);
}

TEST_F(EditorViewMarksTest, TheWordAtTheCaretIsMarkedWhereverItIsAWholeWord) {
    open_themed("foo bar foo Foo foobar\nfoo");
    caret(1);
    EXPECT_EQ(marked(word_), (Offsets{0, 1, 2, 8, 9, 10, 23, 24, 25}));
    EXPECT_EQ(along_top(9), word_border_);
    caret(5);
    EXPECT_EQ(marked(word_), (Offsets{4, 5, 6}));
    caret(3);
    EXPECT_EQ(marked(word_), (Offsets{0, 1, 2, 8, 9, 10, 23, 24, 25}));
}

TEST_F(EditorViewMarksTest, TypingEndsTheMarkingOfTheWordUntilTheCaretMoves) {
    open_themed("ab ab a");
    caret(7);
    type("b");
    EXPECT_EQ(marked(word_), Offsets{});
    key(Qt::Key_Left);
    EXPECT_EQ(marked(word_), (Offsets{0, 1, 3, 4, 6, 7}));
    view_.undo();
    EXPECT_EQ(marked(word_), Offsets{});
}

TEST_F(EditorViewMarksTest, TheEditorMarksTheWordAgainWhenItGetsTheFocus) {
    open_themed("ab ab");
    caret(2);
    type("c");
    ASSERT_EQ(marked(word_), Offsets{});
    view_.clearFocus();
    view_.setFocus();
    EXPECT_EQ(marked(word_), (Offsets{0, 1, 2}));
}

TEST_F(EditorViewMarksTest, SelectedTextIsNotMarkedAsAMatch) {
    open_themed("foo foo");
    set_theme(true, true, false);
    // A selection that hides nothing below it.
    colors_.set_colors({{"editor.background", background_},
                        {"editor.selectionBackground", QColor(0, 0, 0, 0)},
                        {"editor.selectionHighlightBackground", selection_match_}});
    select({0, 3});
    EXPECT_EQ(marked(selection_match_), (Offsets{4, 5, 6}));
}

TEST_F(EditorViewMarksTest, AChangeFromOutsideEndsTheMarkingOfTheWordToo) {
    open_themed("ab ab");
    caret(0);
    ASSERT_FALSE(marked(word_).empty());
    const auto change = document_->apply_edits(std::vector<core::Edit>{{5, 5, " ab"}});
    ASSERT_TRUE(change.has_value());
    view_.document_changed_elsewhere(*change);
    EXPECT_EQ(marked(word_), Offsets{});
    view_.set_document(make_document("cd cd"));
    EXPECT_FALSE(marked(word_).empty());
}

TEST_F(EditorViewMarksTest, WithoutTheFocusNeitherBracketsNorTheWordAreMarked) {
    open_themed("ab (ab)");
    caret(0);
    ASSERT_FALSE(marked(word_).empty());
    caret(3);
    ASSERT_FALSE(marked(bracket_).empty());
    view_.clearFocus();
    EXPECT_EQ(marked(bracket_), Offsets{});
    caret(0);
    EXPECT_EQ(marked(word_), Offsets{});
}

TEST_F(EditorViewMarksTest, TheOtherMatchesOfTheSelectionAreMarkedInAnyCase) {
    open_themed("foo foo Foo xfoox");
    set_theme(true, true, false);
    select({0, 3});
    EXPECT_EQ(marked(selection_match_), (Offsets{4, 5, 6, 8, 9, 10, 13, 14, 15}));
    EXPECT_EQ(along_top(5), selection_match_border_);
    EXPECT_EQ(behind(1), selected_);
    // Another selection of the same text takes its match out of those marked.
    set_selections({{0, 3}, {4, 7}});
    EXPECT_EQ(marked(selection_match_), (Offsets{8, 9, 10, 13, 14, 15}));
    set_selections({{0, 3}, {12, 14}});
    EXPECT_EQ(marked(selection_match_), Offsets{});
}

TEST_F(EditorViewMarksTest, TheSelectionHighlightGoesByTheOptionsOfTheFindBar) {
    open_themed("foo foo Foo xfoox");
    set_theme(true, true, false);
    select({0, 3});
    find_.match_case = true;
    view_.viewport()->update();
    EXPECT_EQ(marked(selection_match_), (Offsets{4, 5, 6, 13, 14, 15}));
    find_.whole_word = true;
    view_.viewport()->update();
    EXPECT_EQ(marked(selection_match_), (Offsets{4, 5, 6}));
}

TEST_F(EditorViewMarksTest, AShownFindBarWithTheSameSearchMarksForTheSelectionHighlight) {
    open_themed("foo foo");
    set_theme(true, true, false);
    select({0, 3});
    const auto matches = [this] {
        view_.viewport()->update();
        return marked(selection_match_);
    };
    find_ = {.shown = true, .pattern = "FOO"};
    EXPECT_EQ(matches(), Offsets{});
    find_.shown = false;
    EXPECT_EQ(matches(), (Offsets{4, 5, 6}));
    find_ = {.shown = true, .pattern = "fo"};
    EXPECT_EQ(matches(), (Offsets{4, 5, 6}));
    find_ = {.shown = true, .pattern = "foo", .regex = true};
    EXPECT_EQ(matches(), (Offsets{4, 5, 6}));
    find_ = {.shown = true, .pattern = "FOO", .match_case = true};
    EXPECT_EQ(matches(), (Offsets{4, 5, 6}));
}

TEST_F(EditorViewMarksTest, TheSearchThatCtrlDStartedIsTheOneMarked) {
    open_themed("foo foo Foo foobar");
    set_theme(true, true, false);
    caret(0);
    view_.add_next_occurrence({});
    EXPECT_EQ(marked(selection_match_), (Offsets{4, 5, 6}));
}

TEST_F(EditorViewMarksTest, WithoutTheFocusTheSelectionsMatchesAreHalfAsStrong) {
    open_themed("foo foo");
    set_theme(true, true, false);
    select({0, 3});
    view_.clearFocus();
    // Half of an opaque blue over the background.
    const QColor shown = behind(5);
    EXPECT_NEAR(shown.blue(), (0xff + 0x10) / 2, 2);
    EXPECT_NEAR(shown.red(), 0x10 / 2, 2);
    EXPECT_NE(along_top(5), selection_match_border_);
}

TEST_F(EditorViewMarksTest, EachSettingTurnsItsMarksOff) {
    open_themed("foo foo");
    core::EditorSettings settings;
    settings.selection_highlight = false;
    view_.apply_settings(settings);
    select({0, 3});
    EXPECT_EQ(marked(selection_match_), Offsets{});
    EXPECT_FALSE(marked(word_).empty());
    settings.selection_highlight = true;
    settings.occurrences_highlight = false;
    view_.apply_settings(settings);
    EXPECT_FALSE(marked(selection_match_).empty());
    EXPECT_EQ(marked(word_), Offsets{});
}

TEST_F(EditorViewMarksTest, NothingIsDrawnInAColorThatTheThemeDoesNotHave) {
    open_themed("(foo) foo");
    set_theme(false, false, false);
    select({1, 4});
    EXPECT_EQ(behind(7), background_);
    EXPECT_EQ(along_top(7), background_);
    caret(0);
    EXPECT_EQ(behind(4), background_);
    EXPECT_EQ(along_top(4), background_);
}

TEST_F(EditorViewMarksTest, MatchesAreFoundFarAlongALongLine) {
    const std::string filler(30'000, '.');
    open_themed(filler + " foo foo");
    const std::size_t first = filler.size() + 1;
    set_theme(true, true, false);
    // The second one, which scrolls the view to the end of the line with the first beside it.
    select({first + 4, first + 7});
    EXPECT_EQ(behind(first + 1), selection_match_);
}

} // namespace

namespace {

class EditorViewGuidesTest : public EditorViewTest {
protected:
    const QColor background_{"#101010"};
    const QColor guide_{"#ff0000"};
    const QColor active_{"#00ff00"};

    void SetUp() override {
        settings_.detect_indentation = false;
        set_theme({{"editorIndentGuide.background1", guide_},
                   {"editorIndentGuide.activeBackground1", active_}});
    }
    void set_theme(WorkbenchColors::Colors theme) {
        theme.emplace("editor.background", background_);
        theme.emplace("editor.lineHighlightBackground", background_);
        theme.emplace("editorCursor.foreground", background_);
        colors_.set_colors(theme);
    }
    void open_themed(std::string_view text) {
        view_.set_colors(&colors_);
        view_.apply_settings(settings_);
        open(text);
        view_.set_off_side_source([this] { return off_side_; });
    }
    // Puts the caret at the end of `line`, where it hides no guide.
    void caret_on(std::size_t line) {
        set_selections({core::Selection::caret(document_->text().line_end(line))});
    }
    qreal space() const {
        return QFontMetricsF(view_.font()).horizontalAdvance(QLatin1Char(' '));
    }
    // The guides along the top of a row on screen: the columns of spaces they stand at, with a
    // star after the active color and a letter after any other.
    std::string guides(int row, const std::map<QRgb, std::string>& others = {}) {
        QApplication::processEvents();
        view_.viewport()->update();
        const QImage image = view_.viewport()->grab().toImage();
        const int origin = view_.cursor_rect(0).x();
        const int text_left = origin + view_.horizontalScrollBar()->value() - view_.text_padding();
        std::string found;
        for (int x = text_left; x < image.width(); ++x) {
            const QColor pixel = image.pixelColor(x, row * view_.line_height() + 1);
            std::string mark;
            if (pixel == active_) {
                mark = "*";
            } else if (const auto other = others.find(pixel.rgb()); other != others.end()) {
                mark = other->second;
            } else if (pixel != guide_) {
                continue;
            }
            const auto column = static_cast<int>(std::lround((x - origin) / space()));
            EXPECT_EQ(x, static_cast<int>(std::floor(origin + column * space()))) << row;
            found += (found.empty() ? "" : " ") + std::to_string(column) + mark;
        }
        return found;
    }
    std::vector<std::string> rows(int count) {
        std::vector<std::string> found;
        for (int row = 0; row < count; ++row) {
            found.push_back(guides(row));
        }
        return found;
    }
    using Rows = std::vector<std::string>;
    static constexpr std::string_view nested_ = "a\n    b\n        c\n\n    d\ne";

    WorkbenchColors colors_{QApplication::palette()};
    core::EditorSettings settings_;
    bool off_side_ = false;
};

TEST_F(EditorViewGuidesTest, EachLevelOfIndentationHasAGuideAlsoThroughABlankLine) {
    open_themed(nested_);
    caret_on(0);
    // The caret is before the block, whose guide is the active one.
    EXPECT_EQ(rows(6), (Rows{"", "0*", "0* 4", "0* 4", "0*", ""}));
    caret_on(2);
    EXPECT_EQ(rows(6), (Rows{"", "0", "0 4*", "0 4*", "0", ""}));
    caret_on(5);
    EXPECT_EQ(rows(6), (Rows{"", "0*", "0* 4", "0* 4", "0*", ""}));
}

TEST_F(EditorViewGuidesTest, TheActiveGuideEndsWithItsBlock) {
    open_themed("a\n    b\n        c\nd\n    e\n        f");
    caret_on(1);
    EXPECT_EQ(rows(6), (Rows{"", "0", "0 4*", "", "0", "0 4"}));
}

TEST_F(EditorViewGuidesTest, TheActiveGuideIsThatOfThePrimaryCaret) {
    open_themed(nested_);
    ASSERT_TRUE(
        document_
            ->set_selections(core::SelectionSet::from(
                {core::Selection::caret(1), core::Selection::caret(document_->text().line_end(2))},
                1))
            .has_value());
    view_.document_changed_elsewhere();
    EXPECT_EQ(guides(2), "0 4*");
}

TEST_F(EditorViewGuidesTest, EachSettingTurnsItsGuidesOff) {
    settings_.highlight_active_indent_guide = false;
    open_themed(nested_);
    caret_on(2);
    EXPECT_EQ(rows(6), (Rows{"", "0", "0 4", "0 4", "0", ""}));
    settings_.indent_guides = false;
    settings_.highlight_active_indent_guide = true;
    view_.apply_settings(settings_);
    EXPECT_EQ(rows(6), Rows(6));
}

TEST_F(EditorViewGuidesTest, TheLevelsTakeTheColorsThatTheThemeHasInTurn) {
    open_themed("x\n                y");
    caret_on(0);
    settings_.highlight_active_indent_guide = false;
    view_.apply_settings(settings_);
    const QColor second{"#0000ff"};
    const std::map<QRgb, std::string> letters{{second.rgb(), "b"}};
    set_theme({{"editorIndentGuide.background1", guide_},
               {"editorIndentGuide.activeBackground1", active_},
               {"editorIndentGuide.background2", second},
               {"editorIndentGuide.activeBackground2", second}});
    EXPECT_EQ(guides(1, letters), "0 4b 8 12b");
    // A level whose active color is clear is no level.
    set_theme({{"editorIndentGuide.background1", guide_},
               {"editorIndentGuide.activeBackground1", active_},
               {"editorIndentGuide.background2", second},
               {"editorIndentGuide.activeBackground2", QColor(0, 0, 0, 0)}});
    EXPECT_EQ(guides(1, letters), "0 4 8 12");
    set_theme({{"editorIndentGuide.background1", guide_}});
    EXPECT_EQ(guides(1, letters), "");
}

TEST_F(EditorViewGuidesTest, ALevelIsAsWideAsTheTabSizeInSpaces) {
    settings_.tab_size = 2;
    open_themed("x\n\t\t\ty");
    caret_on(0);
    EXPECT_EQ(guides(1), "0 2 4");
}

TEST_F(EditorViewGuidesTest, ABlankLineGoesByWhetherTheBlocksAreOffSide) {
    open_themed("if a:\n        b\n\n    c");
    caret_on(0);
    EXPECT_EQ(guides(2), "0 4");
    off_side_ = true;
    EXPECT_EQ(guides(2), "0");
}

TEST_F(EditorViewGuidesTest, GuidesShowOverASelection) {
    set_theme({{"editorIndentGuide.background1", guide_},
               {"editorIndentGuide.activeBackground1", active_},
               {"editor.selectionBackground", QColor("#808080")}});
    open_themed(nested_);
    set_selections({{document_->text().size(), 0}});
    EXPECT_EQ(guides(2), "0* 4");
}

TEST_F(EditorViewGuidesTest, TheGuidesScrollWithTheTextAndLeaveTheLineNumbersAlone) {
    open_themed("                " + std::string(300, 'x') + "\n");
    caret_on(1);
    EXPECT_EQ(guides(0), "0 4 8 12");
    view_.horizontalScrollBar()->setValue(static_cast<int>(12 * space()) + 2);
    ASSERT_GT(view_.horizontalScrollBar()->value(), 0);
    EXPECT_EQ(guides(0), "12");
}

TEST_F(EditorViewGuidesTest, WrappedRowsHaveTheGuidesOfTheirLineWhileTheyAreIndented) {
    std::string words;
    for (int i = 0; i < 12; ++i) {
        words += "word ";
    }
    open_themed("        " + words + "\n                    " + words + "\nx");
    caret_on(2);
    view_.set_wrapping(EditorView::Wrapping::column, 20);
    QApplication::processEvents();
    const core::RowMap* map = view_.rows();
    ASSERT_NE(map, nullptr);
    const auto second = static_cast<int>(map->first_row(1));
    ASSERT_GT(second, 2);
    ASSERT_GT(map->row_count(), static_cast<std::size_t>(second) + 2);
    for (int row = 0; row < second; ++row) {
        EXPECT_EQ(guides(row), "0 4") << row;
    }
    // A line indented to the wrapping column has rows without indentation after its first.
    EXPECT_EQ(guides(second), "0 4 8 12 16");
    EXPECT_EQ(guides(second + 1), "");
}

} // namespace

namespace {

class CursorToggleTest : public LineNumberSelectionTest {};

} // namespace

// What VS Code selects for the same gestures (scripts/generate-cursor-toggle-cases.mjs).
TEST_F(CursorToggleTest, TheRecordedGesturesSelectWhatVsCodeSelects) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/cursor_toggle_cases.json");
    ASSERT_TRUE(file.is_open());
    const auto recorded = nlohmann::json::parse(file);
    ASSERT_GT(recorded["cases"].size(), 500u);
    const std::map<std::string, std::pair<int, Qt::KeyboardModifiers>> keys{
        {"cursorLeft", {Qt::Key_Left, Qt::NoModifier}},
        {"cursorRight", {Qt::Key_Right, Qt::NoModifier}},
        {"cursorHome", {Qt::Key_Home, Qt::NoModifier}},
        {"cursorEnd", {Qt::Key_End, Qt::NoModifier}},
    };
    int number_of_case = 0;
    for (const auto& example : recorded["cases"]) {
        ++number_of_case;
        const auto lines = example["lines"].get<std::vector<std::string>>();
        std::string content = lines.front();
        for (std::size_t line = 1; line < lines.size(); ++line) {
            content += "\n" + lines[line];
        }
        open(content);
        // VS Code counts the columns in UTF-16 units.
        const auto offset = [this](const nlohmann::json& line, const nlohmann::json& column) {
            const core::Text& text = document_->text();
            std::size_t result = text.line_start(line.get<std::size_t>() - 1);
            const std::size_t wanted = text.utf16_offset(result) + column.get<std::size_t>() - 1;
            while (text.utf16_offset(result) < wanted) {
                do {
                    ++result;
                } while (!text.is_char_boundary(result));
            }
            return result;
        };
        const auto& events = example["events"];
        for (std::size_t i = 0; i < events.size(); ++i) {
            const auto& event = events[i];
            if (event.contains("command")) {
                const std::string command = event["command"];
                if (command == "type") {
                    type("x");
                } else {
                    const auto [code, modifiers] = keys.at(command);
                    key(code, modifiers);
                }
            } else {
                Qt::KeyboardModifiers modifiers;
                modifiers.setFlag(Qt::AltModifier, event["alt"].get<bool>());
                modifiers.setFlag(Qt::ShiftModifier, event["shift"].get<bool>());
                const QPoint point = at(offset(event["line"], event["column"]));
                // Qt delivers the second click of a pair as a double click.
                mouse(event["drag"].get<bool>()            ? QEvent::MouseMove
                      : event["count"].get<int>() % 2 == 0 ? QEvent::MouseButtonDblClick
                                                           : QEvent::MouseButtonPress,
                      point, modifiers);
                const bool dragged_on = i + 1 < events.size() && events[i + 1].contains("drag") &&
                                        events[i + 1]["drag"].get<bool>();
                if (!dragged_on) {
                    mouse(QEvent::MouseButtonRelease, point, modifiers);
                }
            }
            std::vector<core::Selection> expected;
            for (const auto& selection : event["selections"]) {
                expected.push_back(
                    {offset(selection[0], selection[1]), offset(selection[2], selection[3])});
            }
            std::vector<core::Selection> actual = selections();
            const auto by_position = [](const core::Selection& a, const core::Selection& b) {
                return std::pair(a.anchor, a.active) < std::pair(b.anchor, b.active);
            };
            std::ranges::sort(expected, by_position);
            std::ranges::sort(actual, by_position);
            ASSERT_EQ(actual, expected)
                << "case " << number_of_case << " event " << i << ": " << example.dump();
            const auto& made = event["primary"];
            ASSERT_EQ(document_->selections().primary(),
                      (core::Selection{offset(made[0], made[1]), offset(made[2], made[3])}))
                << "the cursor added last, case " << number_of_case << " event " << i << ": "
                << example.dump();
        }
    }
}

TEST_F(CursorToggleTest, RemovingACursorDoesNotScrollToAnother) {
    std::string lines;
    for (int i = 0; i < 200; ++i) {
        lines += "line\n";
    }
    open(lines);
    click_at(at(0));
    view_.verticalScrollBar()->setValue(100 * view_.line_height());
    const QPoint point = at(105 * 5);
    click_at(point, Qt::AltModifier);
    ASSERT_EQ(selections().size(), 2u);
    ASSERT_EQ(view_.verticalScrollBar()->value(), 100 * view_.line_height());
    click_at(point, Qt::AltModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{core::Selection::caret(0)}));
    EXPECT_EQ(view_.verticalScrollBar()->value(), 100 * view_.line_height());
}

TEST_F(CursorToggleTest, AThirdClickIsOneOnlyWhereTheDoubleClickWas) {
    open("one two\nthree four");
    click_at(at(1));
    mouse(QEvent::MouseButtonDblClick, at(1));
    mouse(QEvent::MouseButtonRelease, at(1));
    ASSERT_EQ(selections(), (std::vector<core::Selection>{{0, 3}}));
    click_at(at(10));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{core::Selection::caret(10)}));
    click_at(at(1));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{core::Selection::caret(1)}))
        << "the click elsewhere ended the count";
}

TEST_F(CursorToggleTest, AnotherDocumentStartsTheClickCountAgain) {
    open("one two");
    mouse(QEvent::MouseButtonDblClick, at(1));
    mouse(QEvent::MouseButtonRelease, at(1));
    open("one two");
    click_at(at(1));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{core::Selection::caret(1)}));
}

TEST_F(DragScrollingTest, ADragByWordsOrLinesOfAnAddedCursorScrollsAndKeepsTheOthers) {
    const QPoint start{x_of(5), y_of(22)};
    const QPoint below{x_of(5), height() + line_height()};
    const auto begin = [&](int clicks) {
        SetUp();
        mouse(QEvent::MouseButtonPress, {x_of(1), y_of(21)});
        mouse(QEvent::MouseButtonRelease, {x_of(1), y_of(21)});
        mouse(QEvent::MouseButtonPress, start, Qt::AltModifier);
        mouse(QEvent::MouseButtonRelease, start, Qt::AltModifier);
        mouse(QEvent::MouseButtonDblClick, start, Qt::AltModifier);
        if (clicks == 3) {
            mouse(QEvent::MouseButtonRelease, start, Qt::AltModifier);
            mouse(QEvent::MouseButtonPress, start, Qt::AltModifier);
        }
        mouse(QEvent::MouseMove, below, Qt::AltModifier);
    };
    for (const int clicks : {2, 3}) {
        begin(clicks);
        const int before = top();
        step(200);
        EXPECT_GT(top(), before) << clicks;
        const std::vector<core::Selection> all = document_->selections().all();
        ASSERT_EQ(all.size(), 2u) << clicks;
        EXPECT_EQ(all[0], core::Selection::caret(offset_of(21, 1))) << clicks;
        EXPECT_EQ(all[1].anchor, offset_of(22, 0)) << clicks;
        EXPECT_GT(all[1].active, offset_of(30, 0)) << clicks;
        EXPECT_TRUE(all[1].active % line_length == (clicks == 3 ? 0u : 40u)) << clicks;
        mouse(QEvent::MouseButtonRelease, below, Qt::AltModifier);
    }
}

TEST_F(CursorToggleTest, ADragAfterADoubleClickSelectsWordsInColumnSelectionModeToo) {
    open("one two\nthree four");
    core::EditorSettings settings;
    settings.column_selection = true;
    view_.apply_settings(settings);
    mouse(QEvent::MouseButtonDblClick, at(1));
    mouse(QEvent::MouseMove, at(10));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 13}}));
    mouse(QEvent::MouseButtonRelease, at(10));
}

TEST_F(CursorToggleTest, ShiftOnALineNumberExtendsAWordByLinesAndItStaysOneOfWords) {
    open("one two\nthree four\nfive");
    mouse(QEvent::MouseButtonDblClick, at(1));
    mouse(QEvent::MouseButtonRelease, at(1));
    click_at(number(1), Qt::ShiftModifier);
    ASSERT_EQ(selections(), (std::vector<core::Selection>{{0, 19}}));
    click_at(at(21), Qt::ShiftModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 23}}));
}

TEST_F(DragScrollingTest, ADragAfterADoubleClickScrollsByWords) {
    const QPoint start{x_of(5), y_of(22)};
    const QPoint below{x_of(5), height() + line_height()};
    mouse(QEvent::MouseButtonDblClick, start);
    mouse(QEvent::MouseMove, below);
    const int before = top();
    step(200);
    EXPECT_GT(top(), before);
    ASSERT_EQ(document_->selections().all().size(), 1u);
    const core::Selection selection = document_->selections().primary();
    EXPECT_EQ(selection.anchor, offset_of(22, 0));
    EXPECT_GT(selection.active, offset_of(30, 0));
    EXPECT_EQ(selection.active % line_length, 40u) << "the end of the word of the line";
    mouse(QEvent::MouseButtonRelease, below);
}

TEST_F(CursorToggleTest, ADoubleClickJustInsideBracketsSelectsWhatIsBetweenThem) {
    open("f(alpha, beta) x");
    mouse(QEvent::MouseButtonDblClick, at(2));
    mouse(QEvent::MouseButtonRelease, at(2));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 13}})) << "after the opening one";
    mouse(QEvent::MouseButtonDblClick, at(13));
    mouse(QEvent::MouseButtonRelease, at(13));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 13}})) << "before the closing one";
    mouse(QEvent::MouseButtonDblClick, at(4));
    mouse(QEvent::MouseButtonRelease, at(4));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 7}})) << "a word elsewhere";
}

TEST_F(CursorToggleTest, ADragAfterADoubleClickInsideBracketsGoesOnByWordsFromTheirStart) {
    open("f(alpha, beta) x");
    mouse(QEvent::MouseButtonDblClick, at(2));
    mouse(QEvent::MouseMove, at(16));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 16}}));
    mouse(QEvent::MouseMove, at(0));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 0}}));
    mouse(QEvent::MouseButtonRelease, at(0));
}

TEST_F(CursorToggleTest, BracketsAreNotSelectedWithTheModifierShiftOrTheSettingTurnedOff) {
    open("f(alpha, beta) x");
    mouse(QEvent::MouseButtonDblClick, at(2), Qt::AltModifier);
    mouse(QEvent::MouseButtonRelease, at(2), Qt::AltModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 7}})) << "the word, with Alt";
    click_at(at(0));
    mouse(QEvent::MouseButtonDblClick, at(2), Qt::ShiftModifier);
    mouse(QEvent::MouseButtonRelease, at(2), Qt::ShiftModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 2}}))
        << "extended by words, with Shift";
    core::EditorSettings off;
    off.double_click_selects_block = false;
    view_.apply_settings(off);
    open("f(alpha, beta) x");
    mouse(QEvent::MouseButtonDblClick, at(2));
    mouse(QEvent::MouseButtonRelease, at(2));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{2, 7}})) << "the word, with it off";
}

TEST_F(CursorToggleTest, ADoubleClickJustInsideTheQuotesOfAStringSelectsItsText) {
    open("x = \"a b\" + 'c';");
    EXPECT_FALSE(view_.highlighter());
    mouse(QEvent::MouseButtonDblClick, at(5));
    mouse(QEvent::MouseButtonRelease, at(5));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{5, 6}}))
        << "the word without a highlighter";
    view_.set_highlighter(std::make_shared<FakeHighlighter>(
        document_, std::map<std::string, std::string>{{"\"a b\"", "string.quoted.double"},
                                                      {"'c'", "string.quoted.single"}}));
    mouse(QEvent::MouseButtonDblClick, at(5));
    mouse(QEvent::MouseButtonRelease, at(5));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{5, 8}})) << "after the opening quote";
    mouse(QEvent::MouseButtonDblClick, at(8));
    mouse(QEvent::MouseButtonRelease, at(8));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{5, 8}})) << "before the closing one";
    mouse(QEvent::MouseButtonDblClick, at(14));
    mouse(QEvent::MouseButtonRelease, at(14));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{13, 14}})) << "in single quotes";
}

TEST_F(CursorToggleTest, AFourthClickElsewhereIsNotOne) {
    open("one two\nthree four");
    mouse(QEvent::MouseButtonDblClick, at(1));
    mouse(QEvent::MouseButtonPress, at(1));
    mouse(QEvent::MouseButtonDblClick, at(10));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{8, 13}})) << "a double click";
    mouse(QEvent::MouseButtonPress, at(10));
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{8, 18}})) << "and its third click";
    mouse(QEvent::MouseButtonRelease, at(10));
}

TEST_F(CursorToggleTest, AFourthClickDoesNotScrollToTheEnd) {
    std::string lines;
    for (int i = 0; i < 200; ++i) {
        lines += "line\n";
    }
    open(lines);
    const QPoint point = at(1);
    click_at(point);
    mouse(QEvent::MouseButtonDblClick, point);
    mouse(QEvent::MouseButtonPress, point);
    mouse(QEvent::MouseButtonDblClick, point);
    mouse(QEvent::MouseButtonRelease, point);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, lines.size()}}));
    EXPECT_EQ(view_.verticalScrollBar()->value(), 0);
}

// The double click interval runs from the click before, not from the double click.
TEST_F(CursorToggleTest, ClicksInARowCanTakeLongerThanTheIntervalAltogether) {
    open("one two\nthree four");
    const int interval = QApplication::doubleClickInterval();
    QApplication::setDoubleClickInterval(1000);
    mouse(QEvent::MouseButtonDblClick, at(1));
    QTest::qWait(600);
    mouse(QEvent::MouseButtonPress, at(1));
    QTest::qWait(600);
    mouse(QEvent::MouseButtonDblClick, at(1));
    mouse(QEvent::MouseButtonRelease, at(1));
    QApplication::setDoubleClickInterval(interval);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 18}}));
}

namespace {

class KeyboardSelectionTest : public LineNumberSelectionTest {};

} // namespace

// What VS Code selects for the same gestures and keys
// (scripts/generate-keyboard-selection-cases.mjs).
TEST_F(KeyboardSelectionTest, TheRecordedStepsSelectWhatVsCodeSelects) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/keyboard_selection_cases.json");
    ASSERT_TRUE(file.is_open());
    const auto recorded = nlohmann::json::parse(file);
    ASSERT_GT(recorded["cases"].size(), 500u);
    const std::map<std::string, std::pair<Qt::Key, Qt::KeyboardModifiers>> keys{
        {"cursorLeft", {Qt::Key_Left, Qt::NoModifier}},
        {"cursorRight", {Qt::Key_Right, Qt::NoModifier}},
        {"cursorUp", {Qt::Key_Up, Qt::NoModifier}},
        {"cursorDown", {Qt::Key_Down, Qt::NoModifier}},
        {"cursorHome", {Qt::Key_Home, Qt::NoModifier}},
        {"cursorEnd", {Qt::Key_End, Qt::NoModifier}},
        {"cursorTop", {Qt::Key_Home, Qt::ControlModifier}},
        {"cursorBottom", {Qt::Key_End, Qt::ControlModifier}},
        {"cursorWordLeft", {Qt::Key_Left, Qt::ControlModifier}},
        {"cursorWordEndRight", {Qt::Key_Right, Qt::ControlModifier}},
    };
    int number_of_case = 0;
    for (const auto& example : recorded["cases"]) {
        ++number_of_case;
        const auto lines = example["lines"].get<std::vector<std::string>>();
        std::string content = lines.front();
        for (std::size_t line = 1; line < lines.size(); ++line) {
            content += "\n" + lines[line];
        }
        open(content);
        // VS Code counts the columns in UTF-16 units.
        const auto offset = [this](const nlohmann::json& line, const nlohmann::json& column) {
            const core::Text& text = document_->text();
            std::size_t result = text.line_start(line.get<std::size_t>() - 1);
            const std::size_t wanted = text.utf16_offset(result) + column.get<std::size_t>() - 1;
            while (text.utf16_offset(result) < wanted) {
                do {
                    ++result;
                } while (!text.is_char_boundary(result));
            }
            return result;
        };
        const auto& events = example["events"];
        for (std::size_t i = 0; i < events.size(); ++i) {
            const auto& event = events[i];
            const std::string type = event["type"];
            if (type == "key") {
                std::string command = event["command"];
                const bool extend = command.ends_with("Select");
                if (extend) {
                    command.resize(command.size() - std::string_view("Select").size());
                }
                auto [code, modifiers] = keys.at(command);
                modifiers.setFlag(Qt::ShiftModifier, extend);
                key(code, modifiers);
            } else {
                Qt::KeyboardModifiers modifiers;
                modifiers.setFlag(Qt::AltModifier, event["alt"].get<bool>());
                modifiers.setFlag(Qt::ShiftModifier, type == "shiftClick");
                const QPoint point = type == "number" ? number(event["line"].get<int>() - 1)
                                                      : at(offset(event["line"], event["column"]));
                click_at(point, modifiers);
                if (type == "double" || type == "triple") {
                    mouse(QEvent::MouseButtonDblClick, point, modifiers);
                    mouse(QEvent::MouseButtonRelease, point, modifiers);
                }
                if (type == "triple") {
                    click_at(point, modifiers);
                }
            }
            std::vector<core::Selection> expected;
            for (const auto& selection : event["selections"]) {
                expected.push_back(
                    {offset(selection[0], selection[1]), offset(selection[2], selection[3])});
            }
            std::vector<core::Selection> actual = selections();
            const auto by_position = [](const core::Selection& a, const core::Selection& b) {
                return std::pair(a.anchor, a.active) < std::pair(b.anchor, b.active);
            };
            std::ranges::sort(expected, by_position);
            std::ranges::sort(actual, by_position);
            ASSERT_EQ(actual, expected)
                << "case " << number_of_case << " event " << i << ": " << example.dump();
        }
    }
}

TEST_F(KeyboardSelectionTest, APageMovementKeepsTheLine) {
    std::string lines;
    for (int i = 0; i < 100; ++i) {
        lines += "line\n";
    }
    open(lines);
    view_.verticalScrollBar()->setValue(50 * view_.line_height());
    click_at(number(8));
    const std::size_t line = selections().front().start();
    ASSERT_EQ(line, 58u * 5);
    key(Qt::Key_PageUp, Qt::ShiftModifier);
    ASSERT_EQ(selections().size(), 1u);
    EXPECT_EQ(selections().front().anchor, line + 5) << "the end of the line";
    EXPECT_LT(selections().front().active, line);
    key(Qt::Key_PageDown, Qt::ShiftModifier);
    key(Qt::Key_PageDown, Qt::ShiftModifier);
    EXPECT_EQ(selections().front().anchor, line) << "and again its start";
}

namespace {

// --- diagnostics ---

class EditorViewDiagnosticsTest : public EditorViewTest {
protected:
    static core::Diagnostic diagnostic(core::Range range, core::DiagnosticSeverity severity) {
        return {.range = range, .severity = severity, .message = "m"};
    }

    // Marks the diagnostics in the shown document, as the window does.
    std::shared_ptr<core::DiagnosticMarks> mark(std::vector<core::Diagnostic> diagnostics) {
        const core::Uri uri{"file", "", "/a", "", ""};
        core::DiagnosticStore store;
        store.report("x", "lint", {{uri, std::move(diagnostics)}});
        auto marks = std::make_shared<core::DiagnosticMarks>();
        marks->update(store.groups(uri), document_->text());
        view_.set_diagnostic_marks(marks);
        return marks;
    }

    QImage painted() {
        QApplication::processEvents();
        return view_.viewport()->grab().toImage();
    }

    // The columns from `from` to `to` of the line, in the band at its bottom that the marks are in.
    QRect below(std::size_t from, std::size_t to) {
        const QRect first = view_.cursor_rect(from);
        return {first.x(), first.y() + view_.line_height() - 3,
                view_.cursor_rect(to).x() - first.x(), 3};
    }

    // The pixels of the area that are mostly `color`, which antialiasing can dim.
    static int count(const QImage& image, const QRect& area, const QColor& color) {
        int found = 0;
        for (int y = area.top(); y <= area.bottom(); ++y) {
            for (int x = area.left(); x <= area.right(); ++x) {
                const QColor pixel = image.pixelColor(x, y);
                found += std::abs(pixel.red() - color.red()) +
                                     std::abs(pixel.green() - color.green()) +
                                     std::abs(pixel.blue() - color.blue()) <
                                 90
                             ? 1
                             : 0;
            }
        }
        return found;
    }

    // How far the most distinct pixel of the area is from the background: the strength of its ink.
    int ink(const QImage& image, const QRect& area) {
        const QColor background = view_.palette().color(QPalette::Base);
        int strongest = 0;
        for (int y = area.top(); y <= area.bottom(); ++y) {
            for (int x = area.left(); x <= area.right(); ++x) {
                strongest = std::max(strongest, std::abs(image.pixelColor(x, y).lightness() -
                                                         background.lightness()));
            }
        }
        return strongest;
    }

    void save(const QImage& image, const char* name) {
        if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
            image.save(QString::fromUtf8(directory) + "/" + name);
        }
    }

    const QColor error_{0xf1, 0x4c, 0x4c};
    const QColor warning_{0xcc, 0xa7, 0x00};
    const QColor information_{0x59, 0xa4, 0xf9};
};

TEST_F(EditorViewDiagnosticsTest, EachSeverityIsUnderlinedInItsColor) {
    using Severity = core::DiagnosticSeverity;
    open("alpha beta gamma delta\nsecond line\n");
    set_selections({{23, 23}});
    mark({diagnostic({{0, 0}, {0, 5}}, Severity::error),
          diagnostic({{0, 6}, {0, 10}}, Severity::warning),
          diagnostic({{0, 11}, {0, 16}}, Severity::information)});

    const QImage image = painted();

    EXPECT_GT(count(image, below(0, 5), error_), 5);
    EXPECT_GT(count(image, below(6, 10), warning_), 4);
    EXPECT_GT(count(image, below(11, 16), information_), 5);
    EXPECT_EQ(count(image, below(17, 22), error_), 0);
    EXPECT_EQ(count(image, below(0, 5), warning_), 0);
    save(image, "diagnostics.png");
}

TEST_F(EditorViewDiagnosticsTest, AnEmptyMarkUnderlinesOneCharacter) {
    open("ab\ncd");
    mark({diagnostic({{0, 2}, {0, 2}}, core::DiagnosticSeverity::error)});

    const QImage image = painted();

    const QRect first = below(2, 2);
    EXPECT_GT(count(image, QRect(first.x(), first.y(), view_.char_width(), 3), error_), 2);
    EXPECT_EQ(count(image, QRect(first.x() + view_.char_width() + 1, first.y(), 40, 3), error_), 0);
}

TEST_F(EditorViewDiagnosticsTest, AHintIsDotsAtItsStartOnly) {
    WorkbenchColors colors{QApplication::palette()};
    const QColor dots(0x00, 0xff, 0x00);
    colors.set_colors({{"editorHint.foreground", dots}});
    view_.set_colors(&colors);
    open("aaaa aaaa aaaa\n");
    set_selections({{15, 15}});
    const QImage plain = painted();
    mark({diagnostic({{0, 0}, {0, 14}}, core::DiagnosticSeverity::hint)});

    const QImage image = painted();

    // The pixels that the mark turned towards its color.
    const auto dotted = [&](const QRect& area) {
        int found = 0;
        for (int y = area.top(); y <= area.bottom(); ++y) {
            for (int x = area.left(); x <= area.right(); ++x) {
                const QColor pixel = image.pixelColor(x, y);
                found += pixel != plain.pixelColor(x, y) && pixel.green() > pixel.red() ? 1 : 0;
            }
        }
        return found;
    };
    EXPECT_EQ(dotted(below(3, 14)), 0);
    // Dots leave columns of pixels between them untouched, where a zigzag touches every one.
    const QRect start = below(0, 2);
    int touched = 0;
    for (int x = start.x(); x < start.x() + 10; ++x) {
        touched += dotted(QRect(x, start.y(), 1, start.height())) > 0 ? 1 : 0;
    }
    EXPECT_GE(touched, 3);
    EXPECT_LE(touched, 8);
    save(image, "diagnostics_hint.png");
    view_.set_colors(nullptr);
}

TEST_F(EditorViewDiagnosticsTest, UnusedCodeIsFadedAndDeprecatedCodeStruckThrough) {
    open("MMMM o    o MMMM\n");
    set_selections({{17, 17}});
    core::Diagnostic unused = diagnostic({{0, 0}, {0, 4}}, core::DiagnosticSeverity::hint);
    unused.unnecessary = true;
    core::Diagnostic old = diagnostic({{0, 5}, {0, 11}}, core::DiagnosticSeverity::hint);
    old.deprecated = true;
    const QImage plain = painted();
    mark({unused, old});

    const QImage image = painted();

    const auto line_area = [&](std::size_t from, std::size_t to) {
        const QRect first = view_.cursor_rect(from);
        return QRect(first.x() + 1, first.y(), view_.cursor_rect(to).x() - first.x() - 2,
                     view_.line_height());
    };
    EXPECT_LT(ink(image, line_area(0, 4)), ink(plain, line_area(0, 4)) * 3 / 4);
    EXPECT_EQ(ink(image, line_area(12, 16)), ink(plain, line_area(12, 16)));
    // The stroke goes through the spaces between the letters, where nothing else is drawn.
    EXPECT_EQ(ink(plain, line_area(6, 10)), 0);
    EXPECT_GT(ink(image, line_area(6, 10)), 0);
    save(image, "diagnostics_tags.png");
}

TEST_F(EditorViewDiagnosticsTest, AMarkThatWrapsIsUnderlinedOnEachOfItsRows) {
    view_.set_wrapping(EditorView::Wrapping::column, 12);
    open("alpha beta gamma delta\n");
    set_selections({{23, 23}});
    mark({diagnostic({{0, 6}, {0, 16}}, core::DiagnosticSeverity::error)});

    const QImage image = painted();

    ASSERT_GT(view_.cursor_rect(11).y(), view_.cursor_rect(6).y()) << "the line did not wrap";
    EXPECT_GT(count(image, below(6, 10), error_), 4);
    EXPECT_GT(count(image, below(11, 16), error_), 5);
    EXPECT_EQ(count(image, below(0, 5), error_), 0);
}

TEST_F(EditorViewDiagnosticsTest, TheColorsOfTheThemeAreUsed) {
    WorkbenchColors colors{QApplication::palette()};
    colors.set_colors({{"editorError.foreground", QColor(0x00, 0xff, 0x00)}});
    view_.set_colors(&colors);
    open("alpha beta\n");
    set_selections({{11, 11}});
    mark({diagnostic({{0, 0}, {0, 5}}, core::DiagnosticSeverity::error)});

    const QImage image = painted();

    EXPECT_GT(count(image, below(0, 5), QColor(0x00, 0xff, 0x00)), 5);
    EXPECT_EQ(count(image, below(0, 5), error_), 0);
    view_.set_colors(nullptr);
}

TEST_F(EditorViewDiagnosticsTest, TheMarksGrowWithTheZoom) {
    core::EditorSettings zoomed;
    zoomed.zoom_level = 4;
    view_.apply_settings(zoomed);
    open("alpha beta\n");
    set_selections({{11, 11}});
    mark({diagnostic({{0, 0}, {0, 5}}, core::DiagnosticSeverity::error)});

    const QImage image = painted();

    // The zigzag is more than the three pixels high that it is without the zoom.
    const QRect band = below(0, 5);
    EXPECT_GT(count(image, QRect(band.x(), band.y() - 2, band.width(), 2), error_), 0);
}

TEST_F(EditorViewDiagnosticsTest, AnotherDocumentHasNoneOfTheMarks) {
    open("alpha beta\n");
    mark({diagnostic({{0, 0}, {0, 5}}, core::DiagnosticSeverity::error)});

    view_.set_document(make_document("other text\n"));

    EXPECT_EQ(view_.diagnostic_marks(), nullptr);
}

// The marks of a document move on each keystroke, and a paint looks for those in view.
TEST_F(EditorViewDiagnosticsTest, TypingCostsNoMoreWithManyDiagnosticsOutOfView) {
    std::string text = "first\n";
    for (std::size_t i = 0; i < core::DiagnosticMarks::limit; ++i) {
        text += "a line of the document\n";
    }
    open(text);
    std::vector<core::Diagnostic> many;
    for (std::size_t i = 1; i <= core::DiagnosticMarks::limit; ++i) {
        many.push_back(diagnostic({{i, 0}, {i, 6}}, core::DiagnosticSeverity::warning));
    }
    std::shared_ptr<core::DiagnosticMarks> marks;
    QObject::connect(&view_, &EditorView::text_changed, &view_,
                     [&](const core::DocumentChange& change) {
                         if (marks) {
                             marks->follow(change);
                         }
                     });
    const auto time_typing = [&] {
        using clock = std::chrono::steady_clock;
        auto best = clock::duration::max();
        for (int round = 0; round < 5; ++round) {
            const auto start = clock::now();
            for (int i = 0; i < 100; ++i) {
                type("x");
                view_.viewport()->repaint();
            }
            best = std::min(best, clock::now() - start);
        }
        return best;
    };
    const auto without = time_typing();
    marks = mark(std::move(many));

    const auto with = time_typing();

    EXPECT_LT(with, without * 2) << "without " << without.count() << ", with " << with.count();
}

} // namespace

namespace {

// The key of Go to Definition: the click that follows the pointer to a definition, and the link.
class DefinitionGestureTest : public EditorViewTest {
protected:
    void open_words() {
        open("alpha beta gamma");
        QObject::connect(&view_, &EditorView::definition_requested, &view_,
                         [this](std::size_t offset) { requested.push_back(offset); });
        QObject::connect(&view_, &EditorView::definition_pointed_at, &view_,
                         [this](std::optional<std::size_t> offset) { pointed.push_back(offset); });
    }

    void use_ctrl_for_cursors() {
        core::EditorSettings settings;
        settings.multi_cursor_modifier = core::MultiCursorModifier::ctrl_cmd;
        view_.apply_settings(settings);
    }

    // The pointer over the middle of the character at `offset`.
    void hover(std::size_t offset, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QRect rect = view_.cursor_rect(offset);
        const QPoint point(rect.left() + view_.fontMetrics().averageCharWidth() / 2,
                           rect.center().y());
        QMouseEvent event(QEvent::MouseMove, QPointF(point),
                          view_.viewport()->mapToGlobal(QPointF(point)), Qt::NoButton, Qt::NoButton,
                          modifiers);
        QApplication::sendEvent(view_.viewport(), &event);
    }

    void press_key(int key, Qt::KeyboardModifiers modifiers, QEvent::Type type) {
        QKeyEvent event(type, key, modifiers);
        QApplication::sendEvent(&view_, &event);
    }

    std::vector<std::size_t> requested;
    std::vector<std::optional<std::size_t>> pointed;
};

} // namespace

TEST_F(DefinitionGestureTest, ClickingAWordWithControlAsksForItsDefinitionAndMovesTheCaret) {
    open_words();

    click(8, Qt::ControlModifier);

    EXPECT_EQ(requested, (std::vector<std::size_t>{8}));
    EXPECT_EQ(primary(), core::Selection::caret(8));
}

TEST_F(DefinitionGestureTest, OtherClicksAreNotRequests) {
    open_words();

    click(8);
    click(8, Qt::ControlModifier | Qt::ShiftModifier);
    click(8, Qt::AltModifier);
    click(8, Qt::ControlModifier | Qt::AltModifier);

    EXPECT_TRUE(requested.empty());
}

TEST_F(DefinitionGestureTest, WhenControlAddsCursorsAltIsTheKeyOfTheDefinition) {
    open_words();
    use_ctrl_for_cursors();

    click(8, Qt::AltModifier);
    EXPECT_EQ(requested, (std::vector<std::size_t>{8}));
    click(2, Qt::ControlModifier);

    EXPECT_EQ(requested.size(), 1u);
    EXPECT_EQ(document_->selections().all().size(), 2u);
}

TEST_F(DefinitionGestureTest, ADragWithTheKeyIsNotAClick) {
    open_words();

    mouse(QEvent::MouseButtonPress, view_.cursor_rect(2).center(), Qt::ControlModifier);
    mouse(QEvent::MouseButtonRelease, view_.cursor_rect(9).center(), Qt::ControlModifier);

    EXPECT_TRUE(requested.empty());
}

TEST_F(DefinitionGestureTest, ThePointerOverAWordWithTheKeyIsReportedOnceForTheWord) {
    open_words();

    hover(2, Qt::ControlModifier);
    hover(3, Qt::ControlModifier);
    hover(8, Qt::ControlModifier);

    ASSERT_EQ(pointed.size(), 2u);
    EXPECT_TRUE(pointed[0] && *pointed[0] <= 5);
    EXPECT_TRUE(pointed[1] && *pointed[1] >= 6 && *pointed[1] <= 10);
    EXPECT_EQ(view_.viewport()->cursor().shape(), Qt::PointingHandCursor);
}

TEST_F(DefinitionGestureTest, ThePointerIsNotOverAWordBetweenWordsOrWithoutTheKey) {
    open_words();

    hover(2);
    hover(8, Qt::ShiftModifier);
    hover(5, Qt::ControlModifier);

    EXPECT_TRUE(pointed.empty());
    hover(2, Qt::ControlModifier);
    hover(5, Qt::ControlModifier);
    ASSERT_EQ(pointed.size(), 2u);
    EXPECT_FALSE(pointed[1].has_value());
    EXPECT_EQ(view_.viewport()->cursor().shape(), Qt::IBeamCursor);
}

TEST_F(DefinitionGestureTest, PastTheEndOfALineThePointerIsNotOverTheLastWord) {
    open_words();
    const QPoint beyond(view_.cursor_rect(16).right() + 60, view_.cursor_rect(16).center().y());
    QMouseEvent event(QEvent::MouseMove, QPointF(beyond),
                      view_.viewport()->mapToGlobal(QPointF(beyond)), Qt::NoButton, Qt::NoButton,
                      Qt::ControlModifier);

    QApplication::sendEvent(view_.viewport(), &event);

    EXPECT_TRUE(pointed.empty());
}

TEST_F(DefinitionGestureTest, PressingTheKeyOverAWordReportsItAndReleasingItTakesItBack) {
    open_words();
    hover(8);
    ASSERT_TRUE(pointed.empty());

    press_key(Qt::Key_Control, Qt::ControlModifier, QEvent::KeyPress);
    ASSERT_EQ(pointed.size(), 1u);
    EXPECT_TRUE(pointed[0].has_value());

    // Qt can still list the modifier in the event of its own release.
    press_key(Qt::Key_Control, Qt::ControlModifier, QEvent::KeyRelease);
    ASSERT_EQ(pointed.size(), 2u);
    EXPECT_FALSE(pointed[1].has_value());
}

namespace {

// The web addresses of the text, which the key of Go to Definition underlines and opens.
class LinkGestureTest : public DefinitionGestureTest {
protected:
    void open_text(std::string_view text) {
        open(text);
        QObject::connect(&view_, &EditorView::definition_requested, &view_,
                         [this](std::size_t offset) { requested.push_back(offset); });
        QObject::connect(&view_, &EditorView::definition_pointed_at, &view_,
                         [this](std::optional<std::size_t> offset) { pointed.push_back(offset); });
        QObject::connect(&view_, &EditorView::link_requested, &view_,
                         [this](const QString& url) { opened.push_back(url.toStdString()); });
    }
    using Range = std::optional<std::pair<std::size_t, std::size_t>>;
    std::vector<std::string> opened;
};

} // namespace

TEST_F(LinkGestureTest, TheAddressUnderThePointerIsUnderlinedWithTheKeyAndSaysHowToFollowIt) {
    open_text("see http://a.b/c, now");
    hover(8, Qt::ControlModifier);
    EXPECT_EQ(view_.definition_link(), (Range{{4, 16}}));
    EXPECT_EQ(view_.viewport()->cursor().shape(), Qt::PointingHandCursor);
    EXPECT_TRUE(QToolTip::isVisible());
    EXPECT_EQ(QToolTip::text(), "Follow link (ctrl + click)");
    EXPECT_TRUE(std::ranges::none_of(pointed, [](const auto& at) { return at.has_value(); }))
        << "no definition is asked for";

    hover(1, Qt::ControlModifier);
    EXPECT_EQ(view_.definition_link(), Range{});
    EXPECT_EQ(view_.viewport()->cursor().shape(), Qt::PointingHandCursor) << "the word see";
    hover(2, Qt::NoModifier);
    EXPECT_EQ(view_.viewport()->cursor().shape(), Qt::IBeamCursor);
}

TEST_F(LinkGestureTest, TheAddressIsOnlyWhereThePointerIsOverIt) {
    open_text("see http://a.b/c, now");
    hover(3, Qt::ControlModifier);
    EXPECT_EQ(view_.definition_link(), Range{}) << "the space before it";
    hover(4, Qt::ControlModifier);
    EXPECT_EQ(view_.definition_link(), (Range{{4, 16}})) << "its first character";
    hover(15, Qt::ControlModifier);
    EXPECT_EQ(view_.definition_link(), (Range{{4, 16}})) << "its last character";
    hover(16, Qt::ControlModifier);
    EXPECT_EQ(view_.definition_link(), Range{}) << "the comma after it";
}

TEST_F(LinkGestureTest, ThePointerOverTheRightHalfOfTheLastCharacterIsOverTheAddress) {
    open_text("see http://a.b/c, now");
    const QRect last = view_.cursor_rect(15);
    const QPoint point(last.right() - 1, last.center().y());
    QMouseEvent event(QEvent::MouseMove, QPointF(point),
                      view_.viewport()->mapToGlobal(QPointF(point)), Qt::NoButton, Qt::NoButton,
                      Qt::ControlModifier);
    QApplication::sendEvent(view_.viewport(), &event);
    EXPECT_EQ(view_.definition_link(), (Range{{4, 16}}));
}

TEST_F(LinkGestureTest, ClickingTheAddressWithTheKeyAsksToOpenItAndNotForADefinition) {
    open_text("see http://a.b/c, now");
    click(8, Qt::ControlModifier);
    EXPECT_EQ(opened, (std::vector<std::string>{"http://a.b/c"}));
    EXPECT_TRUE(requested.empty());
    EXPECT_EQ(primary(), core::Selection::caret(8));
    click(1, Qt::ControlModifier);
    EXPECT_EQ(opened.size(), 1u);
    EXPECT_EQ(requested, (std::vector<std::size_t>{1}));
    click(8);
    click(8, Qt::AltModifier);
    EXPECT_EQ(opened.size(), 1u) << "other clicks";
}

TEST_F(LinkGestureTest, OnlyWebAddressesAreLinks) {
    open_text("file:///etc/passwd ftp://a.b");
    hover(8, Qt::ControlModifier);
    EXPECT_EQ(view_.definition_link(), Range{});
    click(8, Qt::ControlModifier);
    EXPECT_TRUE(opened.empty());
    EXPECT_EQ(requested, (std::vector<std::size_t>{8}));
}

TEST_F(LinkGestureTest, AltFollowsLinksWhenControlAddsCursors) {
    open_text("see http://a.b/c");
    use_ctrl_for_cursors();
    hover(8, Qt::AltModifier);
    EXPECT_EQ(view_.definition_link(), (Range{{4, 16}}));
    EXPECT_EQ(QToolTip::text(), "Follow link (alt + click)");
    click(8, Qt::AltModifier);
    EXPECT_EQ(opened, (std::vector<std::string>{"http://a.b/c"}));
}

TEST_F(LinkGestureTest, LinksAreLeftAloneWhenTurnedOff) {
    open_text("see http://a.b/c");
    core::EditorSettings off;
    off.links = false;
    view_.apply_settings(off);
    hover(8, Qt::ControlModifier);
    EXPECT_EQ(view_.definition_link(), Range{});
    click(8, Qt::ControlModifier);
    EXPECT_TRUE(opened.empty());
    EXPECT_EQ(requested, (std::vector<std::size_t>{8}));
}

TEST_F(LinkGestureTest, TheTooltipGoesWhenThePointerLeavesTheAddress) {
    open_text("see http://a.b/c now");
    hover(8, Qt::ControlModifier);
    ASSERT_TRUE(QToolTip::isVisible());
    hover(17, Qt::ControlModifier);
    for (int i = 0; i < 50 && QToolTip::isVisible(); ++i) {
        QTest::qWait(20);
    }
    EXPECT_FALSE(QToolTip::isVisible());
}

TEST_F(DefinitionGestureTest, LeavingTheViewTakesTheLinkAway) {
    open_words();
    hover(8, Qt::ControlModifier);
    view_.set_definition_link(std::pair<std::size_t, std::size_t>{6, 10});

    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(view_.viewport(), &leave);

    ASSERT_EQ(pointed.size(), 2u);
    EXPECT_FALSE(pointed[1].has_value());
    EXPECT_FALSE(view_.definition_link().has_value());
}

TEST_F(DefinitionGestureTest, TheLinkIsDrawnInTheColorOfLinksAndUnderlined) {
    open_words();
    const QColor link(0x4e, 0x94, 0xce);
    const auto count = [&](const QImage& image, std::size_t from, std::size_t to) {
        const int left = view_.cursor_rect(from).left();
        const int right = view_.cursor_rect(to).left();
        int pixels = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = left; x < right; ++x) {
                pixels += image.pixelColor(x, y).rgb() == link.rgb() ? 1 : 0;
            }
        }
        return pixels;
    };
    EXPECT_EQ(count(view_.viewport()->grab().toImage(), 0, 16), 0);

    view_.set_definition_link(std::pair<std::size_t, std::size_t>{6, 10});
    const QImage linked = view_.viewport()->grab().toImage();

    EXPECT_EQ(count(linked, 0, 6), 0);
    EXPECT_EQ(count(linked, 10, 16), 0);
    // The underline is a line of the width of the word, in the color of links.
    const int width = view_.cursor_rect(10).left() - view_.cursor_rect(6).left();
    EXPECT_GE(count(linked, 6, 10), width);
}

TEST_F(DefinitionGestureTest, AnEditTakesTheLinkAway) {
    open_words();
    const QColor link(0x4e, 0x94, 0xce);
    view_.set_definition_link(std::pair<std::size_t, std::size_t>{6, 10});
    view_.select_range(core::Selection::caret(0));
    type("x");
    QApplication::processEvents();

    const QImage image = view_.viewport()->grab().toImage();

    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            ASSERT_NE(image.pixelColor(x, y).rgb(), link.rgb());
        }
    }
}

TEST_F(EditorViewTest, RevealingAnOffsetPutsItsRowInTheMiddleWithoutMovingTheCursor) {
    std::string lines;
    for (int line = 0; line < 200; ++line) {
        lines += "line " + std::to_string(line) + "\n";
    }
    open(lines);
    set_selections({core::Selection::caret(0)});
    const std::size_t offset = document_->text().offset_at({100, 0});

    view_.reveal_in_center(offset);
    view_.scroll_to(view_.scroll_target());
    QApplication::processEvents();

    const QRect row = view_.cursor_rect(offset);
    const int middle = view_.viewport()->height() / 2;
    EXPECT_LE(std::abs(row.center().y() - middle), view_.line_height());
    EXPECT_EQ(primary(), core::Selection::caret(0));
}

TEST_F(EditorViewTest, RevealingNearTheTopOfTheTextDoesNotScrollAboveIt) {
    std::string lines;
    for (int line = 0; line < 200; ++line) {
        lines += "line " + std::to_string(line) + "\n";
    }
    open(lines);
    view_.verticalScrollBar()->setValue(500);

    view_.reveal_in_center(document_->text().offset_at({2, 0}));
    view_.scroll_to(view_.scroll_target());

    EXPECT_EQ(view_.verticalScrollBar()->value(), 0);
}
