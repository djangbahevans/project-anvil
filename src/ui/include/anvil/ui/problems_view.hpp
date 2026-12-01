#pragma once

#include "anvil/core/diagnostics.hpp"
#include "anvil/ui/workbench_colors.hpp"
#include "anvil/ui/zoom.hpp"

#include <QString>
#include <QWidget>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

class QLabel;
class QModelIndex;
class QStackedLayout;
class QStandardItem;
class QStandardItemModel;
class QTreeView;

namespace anvil::ui {

// The text of the status bar item that counts the problems, as VS Code writes it: errors and
// warnings always, information when there is any, and thousands by their first digit.
QString problem_counts_text(const core::DiagnosticStore::Counts& counts);
// The counts in words, such as "Errors: 2, Warnings: 1", or "No Problems".
QString problem_counts_tooltip(const core::DiagnosticStore::Counts& counts);

// The Problems view of the panel: the diagnostics of a store, hints left out, grouped by file as
// VS Code's markersModel.ts orders them. The files with errors come first, then by path, and the
// problems of a file go from the gravest and then by position. A file's row folds with a click or
// Enter. A click on a problem asks for it to be shown and keeps the focus in the view; Enter and a
// double click ask for it to be shown and edited.
//
// The view takes the colors of the theme (`list.*`, `panel.background`, `problems*Icon.foreground`,
// `badge.*`).
class ProblemsView : public QWidget {
    Q_OBJECT

public:
    // The store and the colors must outlive the view, which shows what the store holds now and
    // follows it through `update_resources`.
    ProblemsView(const core::DiagnosticStore& store, const WorkbenchColors& colors,
                 QWidget* parent = nullptr);
    ~ProblemsView() override;

    // The zoom that the sizes of the view are read through, which must outlive the view. Null
    // means level 0.
    void set_zoom(const Zoom* zoom);
    // The folder whose files are labeled with their directory in it.
    void set_workspace(std::optional<std::filesystem::path> folder);
    // Takes what the store holds for these resources now. The other files keep their rows, and
    // folded files stay folded.
    void update_resources(std::span<const core::Uri> resources);

    QTreeView* tree() const;
    // The text that stands in place of the tree when there is no problem; empty otherwise.
    QString message() const;

signals:
    // The user chose a problem. With `keep_focus` the view stays focused.
    void problem_activated(const anvil::core::Uri& resource, const anvil::core::Range& range,
                           bool keep_focus);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct File {
        core::Uri resource;
        // The path that files are ordered by, and then the name.
        std::string path;
        std::string name;
        // Without hints, in the order shown.
        std::vector<core::Diagnostic> problems;
        bool folded = false;
    };

    static bool before(const File& a, const File& b);
    void update(const core::Uri& resource);
    QStandardItem* file_row(const File& file) const;
    void fill(QStandardItem* row, const File& file) const;
    void label(QStandardItem* row, const File& file) const;
    void activate(const QModelIndex& index, bool keep_focus);
    void apply_zoom();
    void apply_colors();
    void show_page();

    const core::DiagnosticStore& store_;
    const WorkbenchColors& colors_;
    const Zoom* zoom_ = nullptr;
    std::optional<std::filesystem::path> workspace_;
    // As the top rows of the model.
    std::vector<File> files_;
    class Tree;
    class Delegate;
    QStackedLayout* pages_ = nullptr;
    Tree* tree_ = nullptr;
    Delegate* delegate_ = nullptr;
    QStandardItemModel* model_ = nullptr;
    QLabel* message_ = nullptr;
};

} // namespace anvil::ui
