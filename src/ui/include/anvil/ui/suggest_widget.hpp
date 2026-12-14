#pragma once

#include "anvil/core/fuzzy.hpp"
#include "anvil/core/suggestion_filter.hpp"
#include "anvil/ui/workbench_colors.hpp"
#include "anvil/ui/zoom.hpp"

#include <QFrame>
#include <QPointer>
#include <QString>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

class QListView;

namespace anvil::ui {

class EditorView;

// A suggestion to list: what the core filters and orders by, and what the list shows besides.
struct Suggestion {
    core::SuggestionItem item;
    // Shown at the right end of the row of the selected suggestion.
    QString detail;
};

// The list of suggestions at the caret of an editor, as VS Code's suggest widget: rows with the
// icon of the kind of the suggestion, its label with the characters that the typed text matches
// marked, and for the selected row its detail. It is a child of the window, so that it can reach
// past the edge of the editor. It never takes the keyboard focus: the editor keeps it and keeps
// taking typed characters, and the keys that move through the list, accept or close it are
// commands (`selectNextSuggestion`, `acceptSelectedSuggestion`, `hideSuggestWidget`, ...) that
// the window binds while `suggestWidgetVisible`.
//
// `open` takes the suggestions that were asked for at the caret of an editor. The list is
// filtered and ordered with `core::SuggestionModel` by the text between the start of each
// suggestion's range and the caret, again after every edit and every move of the caret, and it
// closes when nothing is left, when the caret leaves its line or goes before the start of the
// range, when the selection stops being a caret, when another document is shown, and when
// another widget takes the keyboard focus. It sits below the line of the start of the range, or
// above when that has no room, with the label of a suggestion under the word, and follows the
// caret as the editor scrolls and the window changes size.
class SuggestWidget : public QFrame {
    Q_OBJECT

public:
    // The list shows this many rows at most, fewer where the window has no room for more.
    static constexpr int max_visible_rows = 12;
    // The width at zoom level 0.
    static constexpr int default_width = 430;

    // `window` is the widget that the list lays itself over and the parent of the widget. The
    // colors, which must outlive the list, come from the `editorSuggestWidget.*` and
    // `symbolIcon.*` keys, and the list repaints when they change.
    SuggestWidget(QWidget* window, const WorkbenchColors& colors);
    ~SuggestWidget() override;

    // The zoom that the sizes of the list are read through, which must outlive it; the list
    // follows it when it changes. The text is that of the editor, which has its own zoom. Null
    // means level 0.
    void set_zoom(const Zoom* zoom);

    // Choice lists preserve source order, include every option, and stay open over a selected
    // snippet placeholder. Other lists filter and rank items against the text before the caret.
    void open(EditorView& view, std::vector<Suggestion> suggestions, bool choices = false);
    // Closes the list without a choice.
    void dismiss();
    bool is_open() const {
        return view_guard_ != nullptr;
    }

    // The suggestions that the typed text leaves, best first, as positions in the list that was
    // given to `open`.
    std::vector<std::size_t> shown() const;
    // The labels of the suggestions that are shown, in the order of the rows.
    std::vector<std::string> shown_labels() const;
    // The position in that list of the selected suggestion.
    std::optional<std::size_t> selected() const;
    // The row, among those shown, of the selected suggestion.
    std::optional<std::size_t> selected_row() const;
    // The ranges of the label of the suggestion in `row` that the typed text matches, in UTF-16
    // code units.
    std::vector<core::MatchRange> label_highlights(std::size_t row) const;
    // The number of rows the list is tall now.
    int visible_rows() const;
    // The height of a row now: the line height of the editor.
    int row_size() const;
    QListView* list() const {
        return list_;
    }

    // Moves the selection one row, from the last row to the first and back as the arrow keys do.
    void select_next();
    void select_previous();
    // Moves it a page; it stops at the first and the last row.
    void select_next_page();
    void select_previous_page();
    void select_first();
    void select_last();
    // Chooses the selected suggestion: `accepted` is emitted, then the list closes.
    void accept();

signals:
    // The user chose the suggestion at this position of the list that was given to `open`.
    void accepted(std::size_t suggestion);
    // The list closed, whether by a choice or not.
    void dismissed();
    // The selected row moved to this suggestion, by position in the list that was given.
    void selection_changed(std::size_t suggestion);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    class Model;
    class Delegate;

    void refresh();
    void reset_state();
    void rebuild(const std::vector<core::FilteredSuggestion>& result);
    void place();
    void select_row(std::size_t row);
    void move_selection(std::ptrdiff_t rows, bool wrap);
    void connect_view(EditorView& view);
    void disconnect_view();
    void on_focus_changed(QWidget* now);
    void apply_zoom();
    int zoomed(int size) const {
        return scaled_by(zoom_, size);
    }

    const WorkbenchColors& colors_;
    const Zoom* zoom_ = nullptr;
    QWidget* window_;
    QListView* list_ = nullptr;
    Model* model_ = nullptr;
    // The guard tells that the editor is gone; a QPointer of the type itself would downcast a
    // widget that is being destroyed.
    QPointer<QWidget> view_guard_;
    EditorView* view_ = nullptr;
    std::vector<Suggestion> suggestions_;
    std::optional<core::SuggestionModel> filter_;
    // Where the suggestions were asked for: the document, the line, and the column of the first
    // character that any of them replaces.
    const void* document_ = nullptr;
    std::size_t line_ = 0;
    std::size_t first_range_start_ = 0;
    std::string leading_line_;
    int rows_ = 0;
    bool choices_ = false;
};

} // namespace anvil::ui
