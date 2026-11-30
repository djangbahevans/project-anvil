#include "anvil/ui/watermark.hpp"

#include <QAccessible>
#include <QApplication>
#include <QImage>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <algorithm>
#include <cstdlib>
#include <gtest/gtest.h>
#include <memory>

using namespace anvil::ui;

namespace {

const QColor background(0x10, 0x10, 0x10);
const QColor title_color(0xff, 0x00, 0x00);
const QColor icon_color(0x00, 0xff, 0x00);
const QColor key_text(0xff, 0xff, 0xff);
const QColor key_fill(0x60, 0x60, 0x00);
const QColor key_edge(0x00, 0x00, 0xff);
const QColor key_bottom(0xff, 0x00, 0xff);
const QColor key_shadow(0x00, 0xff, 0xff);
const QColor hover_fill(0x40, 0x20, 0x00);
const QColor hover_outline(0xff, 0x80, 0x00);
const QColor focus_color(0x80, 0x00, 0xff);

class WatermarkTest : public ::testing::Test {
protected:
    void SetUp() override {
        colors_.set_colors({{"foreground", title_color},
                            {"descriptionForeground", icon_color},
                            {"keybindingLabel.foreground", key_text},
                            {"keybindingLabel.background", key_fill},
                            {"keybindingLabel.border", key_edge},
                            {"keybindingLabel.bottomBorder", key_bottom},
                            {"widget.shadow", key_shadow},
                            {"toolbar.hoverBackground", hover_fill},
                            {"toolbar.hoverOutline", hover_outline},
                            {"focusBorder", focus_color}});
        parent_.setAutoFillBackground(true);
        QPalette palette = parent_.palette();
        palette.setColor(QPalette::Window, background);
        parent_.setPalette(palette);
        parent_.resize(800, 600);
        list_ = new Watermark(colors_, &parent_);
        list_->set_zoom(&zoom_);
        parent_.show();
        QApplication::processEvents();
    }

    static WatermarkEntry entry(const std::string& command, const QString& title,
                                std::vector<std::vector<QString>> keys,
                                const QString& separator = "+") {
        return {.command = command,
                .title = title,
                .icon = "go-to-file",
                .keys = std::move(keys),
                .key_separator = separator};
    }

    void show_two(const QRect& area = QRect(0, 0, 800, 600)) {
        list_->set_entries({entry("a.first", "First", {{"Ctrl", "P"}}),
                            entry("a.second", "Second", {{"Ctrl", "K"}, {"Ctrl", "O"}})});
        list_->place(area, true);
        QApplication::processEvents();
    }

    std::vector<QPushButton*> rows() const {
        std::vector<QPushButton*> shown;
        for (QPushButton* row : list_->findChildren<QPushButton*>()) {
            if (!row->isHidden()) {
                shown.push_back(row);
            }
        }
        std::ranges::sort(shown, {}, [](const QPushButton* row) { return row->y(); });
        return shown;
    }

    static QImage picture(QWidget* widget) {
        QImage image(widget->size(), QImage::Format_ARGB32);
        image.fill(background);
        widget->render(&image, {}, {}, QWidget::DrawChildren);
        return image;
    }

    // The columns of `image` that have a pixel within `tolerance` of the color in each channel.
    static std::vector<int> columns(const QImage& image, const QColor& color, int tolerance = 0) {
        const auto close = [tolerance](int a, int b) { return std::abs(a - b) <= tolerance; };
        std::vector<int> found;
        for (int x = 0; x < image.width(); ++x) {
            for (int y = 0; y < image.height(); ++y) {
                const QColor pixel = image.pixelColor(x, y);
                if (close(pixel.red(), color.red()) && close(pixel.green(), color.green()) &&
                    close(pixel.blue(), color.blue())) {
                    found.push_back(x);
                    break;
                }
            }
        }
        return found;
    }

    // As `columns`, for glyphs, whose edges are blended with what is behind them.
    static std::vector<int> inked(const QImage& image, const QColor& color) {
        return columns(image, color, 60);
    }

    static bool has(const QImage& image, const QColor& color) {
        return !columns(image, color).empty();
    }

    WorkbenchColors colors_{QApplication::palette()};
    Zoom zoom_;
    QWidget parent_;
    Watermark* list_ = nullptr;
};

} // namespace

TEST_F(WatermarkTest, ListsItsEntriesAsRowsInTheMiddleOfTheArea) {
    show_two(QRect(100, 40, 600, 500));
    EXPECT_TRUE(list_->isVisible());
    // 320 wide and 28 for each row, as in VS Code's style sheet.
    EXPECT_EQ(list_->geometry(), QRect(100 + (600 - 320) / 2, 40 + (500 - 56) / 2, 320, 56));
    ASSERT_EQ(rows().size(), 2U);
    EXPECT_EQ(rows()[0]->geometry(), QRect(0, 0, 320, 28));
    EXPECT_EQ(rows()[1]->geometry(), QRect(0, 28, 320, 28));
    EXPECT_EQ(rows()[0]->accessibleName(), "First (Ctrl+P)");
    EXPECT_EQ(rows()[1]->accessibleName(), "Second (Ctrl+K Ctrl+O)");
    EXPECT_EQ(rows()[0]->toolTip(), "First");
    EXPECT_EQ(rows()[0]->cursor().shape(), Qt::PointingHandCursor);
    QAccessibleInterface* accessible = QAccessible::queryAccessibleInterface(rows()[0]);
    ASSERT_NE(accessible, nullptr);
    EXPECT_EQ(accessible->role(), QAccessible::Button);
}

TEST_F(WatermarkTest, ANarrowAreaMakesTheListNarrowerWithAMarginAtEachSide) {
    show_two(QRect(0, 0, 300, 600));
    EXPECT_EQ(list_->width(), 300 - 2 * 24);
    EXPECT_EQ(list_->x(), 24);
    show_two(QRect(0, 0, 48, 600));
    EXPECT_FALSE(list_->isVisible());
}

TEST_F(WatermarkTest, IsHiddenInAnAreaNoTallerThanVsCodesLimit) {
    show_two(QRect(0, 0, 800, 479));
    EXPECT_TRUE(list_->isVisible());
    list_->place(QRect(0, 0, 800, 478), true);
    EXPECT_FALSE(list_->isVisible());
    list_->place(QRect(0, 0, 800, 479), true);
    EXPECT_TRUE(list_->isVisible());
}

TEST_F(WatermarkTest, IsHiddenWhenItIsNotWantedOrHasNoEntry) {
    show_two();
    list_->place(QRect(0, 0, 800, 600), false);
    EXPECT_FALSE(list_->isVisible());
    list_->place(QRect(0, 0, 800, 600), true);
    EXPECT_TRUE(list_->isVisible());
    list_->set_entries({});
    EXPECT_FALSE(list_->isVisible());
    EXPECT_TRUE(rows().empty());
}

TEST_F(WatermarkTest, NewEntriesReplaceTheRowsAndTheSameOnesKeepThem) {
    show_two();
    const std::vector<QPushButton*> before = rows();
    show_two();
    EXPECT_EQ(rows(), before);
    list_->set_entries({entry("a.third", "Third", {{"F1"}})});
    ASSERT_EQ(rows().size(), 1U);
    EXPECT_EQ(rows()[0]->accessibleName(), "Third (F1)");
    EXPECT_EQ(list_->height(), 28);
}

TEST_F(WatermarkTest, ARowAsksForItsCommandByClickOrByKey) {
    show_two();
    QSignalSpy activated(list_, &Watermark::activated);
    QTest::mouseClick(rows()[1], Qt::LeftButton);
    ASSERT_EQ(activated.count(), 1);
    EXPECT_EQ(activated.takeFirst()[0].toString(), "a.second");
    QTest::mouseClick(rows()[0], Qt::RightButton);
    EXPECT_EQ(activated.count(), 0);
    for (const Qt::Key key : {Qt::Key_Space, Qt::Key_Return, Qt::Key_Enter}) {
        QTest::keyClick(rows()[0], key);
        ASSERT_EQ(activated.count(), 1) << key;
        EXPECT_EQ(activated.takeFirst()[0].toString(), "a.first");
    }
}

TEST_F(WatermarkTest, TheKeyboardReachesARowAndThePointerDoesNotTakeTheFocus) {
    show_two();
    EXPECT_EQ(rows()[0]->focusPolicy(), Qt::TabFocus);
}

TEST_F(WatermarkTest, EverySizeFollowsTheZoom) {
    show_two(QRect(0, 0, 800, 900));
    zoom_.set_level(2);
    QApplication::processEvents();
    EXPECT_EQ(list_->size(), QSize(zoom_.scaled(320), 2 * zoom_.scaled(28)));
    EXPECT_EQ(rows()[1]->geometry().top(), zoom_.scaled(28));
    // The limit of the height is scaled too.
    list_->place(QRect(0, 0, 800, zoom_.scaled(478)), true);
    EXPECT_FALSE(list_->isVisible());
    list_->place(QRect(0, 0, 800, zoom_.scaled(478) + 1), true);
    EXPECT_TRUE(list_->isVisible());
}

TEST_F(WatermarkTest, ARowDrawsItsIconItsTitleAndItsKeysAsKeycapsInTheThemesColors) {
    list_->set_entries({entry("a.first", "First", {{"Ctrl", "P"}})});
    list_->place(QRect(0, 0, 800, 600), true);
    const QImage row = picture(rows()[0]);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        row.scaled(row.size() * 8).save(QString::fromUtf8(directory) + "/watermark_row.png");
    }
    for (const QColor& color : {key_fill, key_edge, key_bottom, key_shadow}) {
        ASSERT_TRUE(has(row, color)) << color.name().toStdString();
    }
    ASSERT_FALSE(inked(row, icon_color).empty());
    ASSERT_FALSE(inked(row, title_color).empty());
    // The icon after the padding, then the title, and the keycaps against the other end.
    EXPECT_GE(inked(row, icon_color).front(), 8);
    EXPECT_LT(inked(row, icon_color).back(), 8 + 16);
    EXPECT_GE(inked(row, title_color).front(), 8 + 16 + 8);
    EXPECT_LT(inked(row, title_color).back(), columns(row, key_edge).front());
    EXPECT_LE(columns(row, key_edge).back(), 320 - 8);
    EXPECT_GE(columns(row, key_edge).back(), 320 - 8 - 2);
    // A keycap is 18 high in the middle of the row, and its bottom edge has its own color.
    const int x = columns(row, key_fill).front();
    int top = -1;
    int bottom = -1;
    for (int y = 0; y < row.height(); ++y) {
        if (row.pixelColor(x, y) != background) {
            top = top < 0 ? y : top;
            bottom = y;
        }
    }
    EXPECT_EQ(top, (28 - 18) / 2);
    EXPECT_EQ(bottom, (28 - 18) / 2 + 18 - 1);
}

TEST_F(WatermarkTest, EachKeyHasItsOwnKeycapAndTheStepsOfAChordAreFartherApart) {
    // The columns of the bottom edges are those of the keycaps, one run for each.
    const auto caps = [&](const WatermarkEntry& shown) {
        list_->set_entries({shown});
        list_->place(QRect(0, 0, 800, 600), true);
        std::vector<std::pair<int, int>> runs;
        for (const int x : columns(picture(rows()[0]), key_bottom)) {
            if (runs.empty() || x != runs.back().second + 1) {
                runs.emplace_back(x, x);
            } else {
                runs.back().second = x;
            }
        }
        return runs;
    };
    const auto joined = caps(entry("a", "A", {{"Ctrl", "K"}}));
    const auto apart = caps(entry("b", "B", {{"Ctrl"}, {"K"}}));
    const auto together = caps(entry("c", "C", {{"Ctrl", "K"}}, ""));
    ASSERT_EQ(joined.size(), 2U);
    ASSERT_EQ(apart.size(), 2U);
    ASSERT_EQ(together.size(), 2U);
    const auto gap = [](const std::vector<std::pair<int, int>>& runs) {
        return runs[1].first - runs[0].second;
    };
    // `+` is between the keys of a step, with nothing on macOS, and six pixels between steps.
    EXPECT_GT(gap(joined), gap(together));
    EXPECT_GT(gap(apart), gap(together));
}

TEST_F(WatermarkTest, TheRowUnderThePointerIsFilledAndOutlinedAndTheFocusedOneBordered) {
    show_two();
    QPushButton* row = rows()[0];
    EXPECT_FALSE(has(picture(row), hover_fill));
    EXPECT_FALSE(has(picture(row), hover_outline));

    row->setAttribute(Qt::WA_UnderMouse, true);
    EXPECT_TRUE(has(picture(row), hover_fill));
    EXPECT_TRUE(has(picture(row), hover_outline));

    parent_.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&parent_));
    row->setFocus(Qt::TabFocusReason);
    ASSERT_TRUE(row->hasFocus());
    EXPECT_TRUE(has(picture(row), focus_color));
    EXPECT_FALSE(has(picture(row), hover_outline));
}

TEST_F(WatermarkTest, ATitleThatDoesNotFitIsCutBeforeTheKeys) {
    list_->set_entries({entry("a", "A title that is far too long for the room that there is",
                              {{"Ctrl", "Shift", "P"}})});
    list_->place(QRect(0, 0, 260, 600), true);
    const QImage row = picture(rows()[0]);
    ASSERT_FALSE(inked(row, title_color).empty());
    ASSERT_FALSE(columns(row, key_edge).empty());
    EXPECT_LT(inked(row, title_color).back(), columns(row, key_edge).front());
}
