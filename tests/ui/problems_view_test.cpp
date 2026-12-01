#include "anvil/ui/problems_view.hpp"

#include <QAbstractItemModel>
#include <QApplication>
#include <QSignalSpy>
#include <QTest>
#include <QTreeView>
#include <cstdlib>
#include <gtest/gtest.h>

using namespace anvil;
using anvil::ui::ProblemsView;
using anvil::ui::WorkbenchColors;

namespace {

core::Diagnostic problem(std::string message, core::DiagnosticSeverity severity,
                         std::size_t line = 0, std::string source = {}, std::string code = {}) {
    return {.range = {{line, 2}, {line, 5}},
            .severity = severity,
            .message = std::move(message),
            .source = std::move(source),
            .code = std::move(code)};
}

class ProblemsViewTest : public ::testing::Test {
protected:
    using Severity = core::DiagnosticSeverity;

    ProblemsViewTest() {
        store_.add_listener([this](std::span<const core::Uri> resources) {
            if (view_) {
                view_->update_resources(resources);
            }
        });
    }

    void open() {
        view_ = std::make_unique<ProblemsView>(store_, colors_);
        view_->resize(600, 300);
        view_->show();
        view_->activateWindow();
        QApplication::processEvents();
    }

    void report(const std::string& path, std::vector<core::Diagnostic> diagnostics,
                const std::string& owner = "lint") {
        store_.report("x", owner, {{core::Uri::file(path), std::move(diagnostics)}});
    }

    QAbstractItemModel* model() const {
        return view_->tree()->model();
    }

    // The text of every row, those of a file indented below it.
    std::vector<std::string> rows() const {
        std::vector<std::string> result;
        for (int file = 0; file < model()->rowCount(); ++file) {
            const QModelIndex row = model()->index(file, 0);
            result.push_back(row.data().toString().toStdString());
            for (int child = 0; child < model()->rowCount(row); ++child) {
                result.push_back("  " +
                                 model()->index(child, 0, row).data().toString().toStdString());
            }
        }
        return result;
    }

    QModelIndex file_row(int file) const {
        return model()->index(file, 0);
    }
    QModelIndex problem_row(int file, int row) const {
        return model()->index(row, 0, file_row(file));
    }

    void click(const QModelIndex& index) {
        const QRect area = view_->tree()->visualRect(index);
        QTest::mouseClick(view_->tree()->viewport(), Qt::LeftButton, {}, area.center());
    }

    core::DiagnosticStore store_;
    WorkbenchColors colors_{QApplication::palette()};
    std::unique_ptr<ProblemsView> view_;
};

using Rows = std::vector<std::string>;

} // namespace

TEST_F(ProblemsViewTest, WithNoProblemItSaysSoInVsCodesWords) {
    open();
    EXPECT_EQ(view_->message(), "No problems have been detected in the workspace.");

    report("/a.ts", {problem("bad", Severity::error)});
    EXPECT_EQ(view_->message(), "");

    store_.clear("x");
    EXPECT_EQ(view_->message(), "No problems have been detected in the workspace.");
}

TEST_F(ProblemsViewTest, AFileWithOnlyHintsHasNoRow) {
    open();
    report("/a.ts", {problem("hint", Severity::hint)});

    EXPECT_EQ(model()->rowCount(), 0);
    EXPECT_FALSE(view_->message().isEmpty());
}

TEST_F(ProblemsViewTest, ProblemsAreGroupedByFileTheGravestFirstWithTheirOriginAndPlace) {
    report("/w/b.ts",
           {problem("later", Severity::warning, 9), problem("note", Severity::information, 0),
            problem("early", Severity::warning, 1, "ts", "6133"), problem("hidden", Severity::hint),
            problem("broken\nsecond line", Severity::error, 5, "ts")});

    open();

    EXPECT_EQ(rows(), (Rows{"b.ts /w, 4 problem(s)", "  broken ts [Ln 6, Col 3]",
                            "  early ts(6133) [Ln 2, Col 3]", "  later  [Ln 10, Col 3]",
                            "  note  [Ln 1, Col 3]"}));
    EXPECT_TRUE(view_->tree()->isExpanded(file_row(0)));
}

TEST_F(ProblemsViewTest, FilesWithErrorsComeFirstAndThenTheyGoByPath) {
    open();
    report("/b/one.ts", {problem("w", Severity::warning)});
    report("/a/two.ts", {problem("w", Severity::warning)});
    report("/z/three.ts", {problem("e", Severity::error)});
    report("/a/four.ts", {problem("i", Severity::information)});

    std::vector<std::string> files;
    for (int file = 0; file < model()->rowCount(); ++file) {
        files.push_back(file_row(file).data().toString().toStdString());
    }
    EXPECT_EQ(files, (Rows{"three.ts /z, 1 problem(s)", "two.ts /a, 1 problem(s)",
                           "one.ts /b, 1 problem(s)", "four.ts /a, 1 problem(s)"}));

    // A file that gets an error moves up.
    report("/a/four.ts", {problem("e", Severity::error)});
    EXPECT_EQ(file_row(0).data().toString(), "four.ts /a, 1 problem(s)");
}

TEST_F(ProblemsViewTest, FilesOfTheWorkspaceAreLabeledByTheirDirectoryInIt) {
    report("/w/src/a.ts", {problem("e", Severity::error)});
    report("/w/b.ts", {problem("e", Severity::error)});
    report("/elsewhere/c.ts", {problem("e", Severity::error)});
    open();

    view_->set_workspace("/w");

    std::vector<std::string> files;
    for (int file = 0; file < model()->rowCount(); ++file) {
        files.push_back(file_row(file).data().toString().toStdString());
    }
    std::ranges::sort(files);
    EXPECT_EQ(files, (Rows{"a.ts src, 1 problem(s)", "b.ts , 1 problem(s)",
                           "c.ts /elsewhere, 1 problem(s)"}));
}

TEST_F(ProblemsViewTest, AFoldedFileStaysFoldedAndTheSelectionStaysOnItsProblem) {
    open();
    report("/a.ts", {problem("a", Severity::warning)});
    report("/b.ts", {problem("one", Severity::warning, 1), problem("two", Severity::warning, 2)});
    view_->tree()->collapse(file_row(0));
    view_->tree()->setCurrentIndex(problem_row(1, 1));

    // Both files change, and the second moves above the first.
    report("/a.ts", {problem("a again", Severity::warning)});
    report("/b.ts", {problem("one", Severity::warning, 1), problem("two", Severity::warning, 2),
                     problem("zero", Severity::error, 0)});

    ASSERT_EQ(file_row(0).data().toString(), "b.ts /, 3 problem(s)");
    EXPECT_TRUE(view_->tree()->isExpanded(file_row(0)));
    EXPECT_FALSE(view_->tree()->isExpanded(file_row(1)));
    EXPECT_EQ(view_->tree()->currentIndex().data().toString(), "two  [Ln 3, Col 3]");
}

TEST_F(ProblemsViewTest, AClickShowsAProblemAndKeepsTheFocusAndEnterDoesNot) {
    open();
    report("/a.ts", {problem("one", Severity::error, 3), problem("two", Severity::error, 7)});
    QSignalSpy shown(view_.get(), &ProblemsView::problem_activated);
    std::vector<std::tuple<std::string, std::size_t, bool>> activated;
    QObject::connect(view_.get(), &ProblemsView::problem_activated, view_.get(),
                     [&](const core::Uri& uri, const core::Range& range, bool keep_focus) {
                         activated.emplace_back(uri.path, range.start.line, keep_focus);
                     });

    click(problem_row(0, 1));
    view_->tree()->setCurrentIndex(problem_row(0, 0));
    QTest::keyClick(view_->tree(), Qt::Key_Return);

    EXPECT_EQ(activated, (std::vector<std::tuple<std::string, std::size_t, bool>>{
                             {"/a.ts", 7, true}, {"/a.ts", 3, false}}));
}

TEST_F(ProblemsViewTest, AClickOrEnterOnAFileFoldsItAndShowsNothing) {
    open();
    report("/a.ts", {problem("one", Severity::error)});
    QSignalSpy shown(view_.get(), &ProblemsView::problem_activated);

    click(file_row(0));
    EXPECT_FALSE(view_->tree()->isExpanded(file_row(0)));
    view_->tree()->setCurrentIndex(file_row(0));
    QTest::keyClick(view_->tree(), Qt::Key_Return);
    EXPECT_TRUE(view_->tree()->isExpanded(file_row(0)));
    EXPECT_EQ(shown.count(), 0);
}

TEST_F(ProblemsViewTest, RowsAreDrawnWithTheIconOfTheirSeverity) {
    colors_.set_colors({{"problemsErrorIcon.foreground", QColor(0xff, 0x00, 0xff)},
                        {"problemsWarningIcon.foreground", QColor(0x00, 0xff, 0x00)},
                        {"panel.background", QColor(0x00, 0x00, 0x00)},
                        {"foreground", QColor(0xcc, 0xcc, 0xcc)},
                        {"descriptionForeground", QColor(0x99, 0x99, 0x99)}});
    report("/w/a.ts", {problem("broken", Severity::error, 0, "ts", "1005"),
                       problem("unused", Severity::warning, 1, "ts")});
    open();
    view_->tree()->clearSelection();
    QApplication::processEvents();

    const QImage image = view_->grab().toImage();

    const auto has = [&](const QModelIndex& index, const QColor& color) {
        const QRect area = view_->tree()->visualRect(index);
        for (int y = area.top(); y <= area.bottom(); ++y) {
            for (int x = area.left(); x < area.left() + 24; ++x) {
                const QColor pixel = image.pixelColor(x, y);
                if (std::abs(pixel.red() - color.red()) + std::abs(pixel.green() - color.green()) +
                        std::abs(pixel.blue() - color.blue()) <
                    120) {
                    return true;
                }
            }
        }
        return false;
    };
    EXPECT_TRUE(has(problem_row(0, 0), QColor(0xff, 0x00, 0xff)));
    EXPECT_TRUE(has(problem_row(0, 1), QColor(0x00, 0xff, 0x00)));
    EXPECT_FALSE(has(problem_row(0, 1), QColor(0xff, 0x00, 0xff)));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/problems_view.png");
    }
}

TEST(ProblemCounts, AreWrittenAsVsCodeWritesThem) {
    using Counts = core::DiagnosticStore::Counts;
    EXPECT_EQ(ui::problem_counts_text(Counts{}), "$(error) 0 $(warning) 0");
    EXPECT_EQ(ui::problem_counts_tooltip(Counts{}), "No Problems");

    const Counts some{.errors = 999, .warnings = 1000, .information = 3};
    EXPECT_EQ(ui::problem_counts_text(some), "$(error) 999 $(warning) 1K $(info) 3");
    EXPECT_EQ(ui::problem_counts_tooltip(some), "Errors: 999, Warnings: 1000, Infos: 3");

    const Counts many{.errors = 9999, .warnings = 10000, .information = 0};
    EXPECT_EQ(ui::problem_counts_text(many), "$(error) 9K $(warning) 10K+");
    EXPECT_EQ(ui::problem_counts_tooltip(many), "Errors: 9999, Warnings: 10000");
}
