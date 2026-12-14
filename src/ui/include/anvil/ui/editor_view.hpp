#pragma once

#include "anvil/core/diagnostic_marks.hpp"
#include "anvil/core/document.hpp"
#include "anvil/core/editing.hpp"
#include "anvil/core/editor_settings.hpp"
#include "anvil/core/highlighter.hpp"
#include "anvil/core/indent_guides.hpp"
#include "anvil/core/links.hpp"
#include "anvil/core/row_map.hpp"
#include "anvil/core/search.hpp"
#include "anvil/core/wheel_scroll.hpp"
#include "anvil/core/whitespace.hpp"
#include "anvil/ui/scroll_animator.hpp"
#include "anvil/ui/workbench_colors.hpp"

#include <QAbstractScrollArea>
#include <QElapsedTimer>
#include <QString>
#include <QTextLayout>
#include <QTimer>
#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace anvil::ui {

// Shows and edits a core::Document: painted text with line numbers, carets and selections,
// scrolling, and keyboard, mouse and input method handling. All editing behavior lives in
// core::EditController; the view translates events into controller commands and paints the result.
//
// Only the visible lines are laid out, so documents of any size scroll smoothly, and the layouts
// of the most recently used lines are kept until the line, the font or the highlighting changes. A
// long line is laid out a part at a time (ChunkedLine). With word wrap, a line takes the rows that
// core::RowMap gives it, each laid out on its own (LineLayout).
class EditorView : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit EditorView(QWidget* parent = nullptr);
    ~EditorView() override;

    // Takes the font, tab size, tab key and scrolling behavior from the settings. A font family
    // that is not installed falls back to the system's fixed-width font. The text, caret and scroll
    // position stay as they are, so this can run while the user edits.
    void apply_settings(const core::EditorSettings& settings);
    // The document's indentation under the settings, which the view draws tabs and edits with.
    core::Indentation indentation() const {
        return {tab_size_, insert_spaces_};
    }
    // Asks the document again, after it forgot its indentation.
    void refresh_indentation();

    // Takes the colors of the editor from the workbench colors, which must outlive the view, and
    // repaints when they change; null returns to the palette of the widget. The keys read are
    // `scrollbar.shadow`, `editor.background`, `editor.foreground`, `editor.selectionBackground`,
    // `editor.lineHighlightBackground`, `editorLineNumber.foreground`,
    // `editorLineNumber.activeForeground`, `editorCursor.foreground`, `editorGutter.background`,
    // `editor.findMatchBackground`, `editor.findMatchHighlightBackground`,
    // `editorError.foreground`, `editorWarning.foreground`, `editorInfo.foreground`,
    // `editorHint.foreground`, `editorUnnecessaryCode.border` and
    // `editorUnnecessaryCode.opacity`. Text under a
    // selection keeps its color when the theme sets the selection's background, since that color
    // may be translucent; otherwise it takes the palette's highlighted text color.
    void set_colors(const WorkbenchColors* colors);

    // Where lines wrap: nowhere, at the width of the view, at a column, or at the smaller of the
    // two.
    enum class Wrapping { off, view, column, bounded };
    // Wraps the lines, or stops wrapping them. The text at the top of the view stays there.
    // `column` counts the widths of an ordinary character, for `column` and `bounded`.
    void set_wrapping(Wrapping wrapping, std::size_t column = 80);
    Wrapping wrapping() const {
        return wrapping_;
    }
    // The rows of the wrapped document, or null while lines do not wrap or no document is shown.
    const core::RowMap* rows() const;

    // Shows `document`, or nothing when null. The document is shared with its other users.
    void set_document(std::shared_ptr<core::Document> document);
    // Shows `document` wrapped as set_wrapping would have it, without first wrapping the document
    // that is shown now that way.
    void set_document(std::shared_ptr<core::Document> document, Wrapping wrapping,
                      std::size_t column);
    const std::shared_ptr<core::Document>& document() const {
        return document_;
    }

    // Editing commands, also reachable through menus.
    void undo();
    void redo();
    void cut();
    void copy();
    void paste();
    void select_all();
    // See core::EditController: the lines of the selections go up or down, are copied above or
    // below, or the selections are copied after themselves.
    void move_lines(bool down);
    void copy_lines(bool down);
    void duplicate_selection();
    // See core::EditController: Delete Line, Insert Line Below and Above, Join Lines and Sort
    // Lines.
    void delete_lines();
    void insert_line(bool below);
    void join_lines();
    void sort_lines(bool descending);
    // Moves every caret, or extends every selection when `extend` is set.
    void move(core::Motion motion, bool extend = false);
    // Deletes the selection, or the character before or after each caret.
    void delete_backward();
    void delete_forward();
    void delete_word_left();
    void delete_word_right();
    // The Tab key, Indent Line and Outdent Line, which Shift+Tab does too.
    void tab();
    void indent_lines();
    void outdent_lines();

    // What the find bar says about the search, for the occurrence commands.
    struct OccurrenceSource {
        // The pattern of the find bar when the bar owns the search (it is shown, has the focus
        // and has a pattern), which is then searched as plain text. Empty when the selection
        // owns the search.
        std::string find_text;
        // The find bar's options.
        bool match_case = false;
        bool whole_word = false;
    };
    // "Add selection to next find match" (Ctrl+D): a lone caret selects the word at it, and each
    // further call adds the next match of the same text. The search stays what the first call made
    // it, whole words and case included, until the selections change by other means.
    void add_next_occurrence(const OccurrenceSource& source);
    // The same, towards the start of the text: the first press selects the word at a caret, the
    // next ones add the match before the last one added, wrapping around from the end.
    void add_previous_occurrence(const OccurrenceSource& source);
    // Adds a cursor above or below each selection (see core::EditController).
    void add_cursors_vertically(bool down);
    void add_cursors_to_line_ends();
    // Moves every caret as Go to Bracket does (see core::jump_to_bracket).
    void jump_to_bracket();
    // Comments or uncomments the lines of every selection, or its text with a block comment (see
    // core::EditController::comment_lines and toggle_block_comment).
    void comment_lines(core::LineCommentType type, const core::CommentOptions& options);
    void toggle_block_comment(const core::CommentOptions& options);
    // Grows every selection to the next range around it, and goes back one (see
    // core::EditController::expand_selection).
    void expand_selection();
    void shrink_selection();
    // "Select all occurrences of find match" (Ctrl+Shift+L). Returns true when more than `limit`
    // matches exist and only `limit` were selected.
    bool select_all_occurrences(const OccurrenceSource& source, std::size_t limit);
    // Selects every match of `search` in the find scope, or in the document without one, up to
    // `limit`, as the find bar's Alt+Enter does. Returns true when there are more.
    bool select_all_matches(const core::Search& search, std::size_t limit);

    // Call after something other than this view changed the document or its selections. With the
    // change to the text, which must follow the version the view has seen, only the lines it
    // touched are laid out and wrapped again.
    void document_changed_elsewhere();
    void document_changed_elsewhere(const core::DocumentChange& change);

    // Makes `range` the only selection and scrolls to show it.
    void select_range(core::Selection range);
    // Replaces the selections; `primary` indexes `ranges`.
    void select_ranges(std::vector<core::Selection> ranges, std::size_t primary);
    // Applies the edits as one undo step, as the user's own change: the window is told through
    // `text_changed`. See EditController::replace_ranges.
    void replace_ranges(std::vector<core::Edit> edits,
                        std::optional<core::Selection> selection_after = std::nullopt);

    // Whether the blocks of the document's language end with their indentation
    // (`folding.offSide`), asked for at each paint, for the indent guides of blank lines.
    void set_off_side_source(std::function<bool()> source) {
        off_side_source_ = std::move(source);
    }

    // What the find bar of the editor is searching for, which the selection highlight goes by.
    struct FindState {
        bool shown = false;
        std::string pattern;
        bool match_case = false;
        bool whole_word = false;
        bool regex = false;
    };
    // The state of the find bar, asked for at each paint; without a source, there is none.
    void set_find_state_source(std::function<FindState()> source) {
        find_state_source_ = std::move(source);
    }

    // The range that find and replace are limited to (core::search_scope). Its lines are shaded,
    // it follows the changes to the text, and it ends when one leaves nothing of it, with another
    // document, and with a change that the view is told of without its text.
    void set_find_scope(std::optional<core::Match> scope);
    const std::optional<core::Match>& find_scope() const {
        return find_scope_;
    }

    // Shades the given byte ranges, which must be ordered and must not overlap, in a color that
    // differs from the selection. Empty ranges are not shown.
    void set_highlights(std::vector<core::Match> highlights);

    // The diagnostics marked in the shown document; null marks none. The marks are read at each
    // paint, and `refresh_diagnostics` paints again after they changed. Another document takes
    // them away.
    void set_diagnostic_marks(std::shared_ptr<const core::DiagnosticMarks> marks);
    const std::shared_ptr<const core::DiagnosticMarks>& diagnostic_marks() const {
        return diagnostic_marks_;
    }
    void refresh_diagnostics() {
        viewport()->update();
    }

    // Shows the syntax of the document in the colors and font styles that the theme gives the
    // scopes of the highlighter's spans (`WorkbenchColors::token_theme`). Null shows plain text.
    // Only the lines in view are asked for spans. The view paints again when `refresh_highlighting`
    // finds that the highlighter's version has changed, or at once for a new highlighter.
    void set_highlighter(std::shared_ptr<const core::Highlighter> highlighter);
    const std::shared_ptr<const core::Highlighter>& highlighter() const {
        return highlighter_;
    }
    // The pairs and settings that typing and Backspace go by, asked for at each of them; the view
    // adds its highlighter. Without a source, typing completes no pairs.
    void set_typing_rules_source(std::function<core::TypingRules()> source) {
        typing_rules_source_ = std::move(source);
    }
    // Paints again the lines in view whose spans differ from those last painted, if the
    // highlighter's version has changed since: when spans arrive for a few lines, the others are
    // left alone.
    void refresh_highlighting();

    // The scroll position that the view is at or, during a smooth movement, going to: the values of
    // the horizontal and the vertical scroll bar.
    QPoint scroll_target() const;
    // Goes to a scroll position at once, ending a smooth movement.
    void scroll_to(QPoint position);
    // Scrolls so that the row of byte `offset` is in the middle of the view, or as near it as the
    // text allows, without moving the cursor. The scroll goes over time as the editor's other
    // scrolls do, unless smooth scrolling is off.
    void reveal_in_center(std::size_t offset);
    // Whether a smooth movement of the scroll position is under way.
    bool scrolling() const;
    // The clock of the smooth movements, in milliseconds, which a test sets.
    void set_scroll_clock(std::function<std::int64_t()> now);

    // Whether a drag is past the edge of the editor, which scrolls it as long as it stays there.
    bool drag_scrolling() const {
        return drag_timer_.isActive();
    }
    // What the drag scrolls and selects after `elapsed` of staying where it is. The view does this
    // by itself while `drag_scrolling`.
    void step_drag_scroll(std::chrono::milliseconds elapsed);

    // Puts a completion in at every caret, as one undo step, indented with spaces or tabs as the
    // view indents.
    void complete(const core::Completion& completion);

    bool in_snippet() const;
    std::optional<core::SnippetSession::Choice> snippet_choice() const;
    void accept_snippet_choice(std::size_t option);
    bool has_previous_tab_stop() const;
    void next_tab_stop();
    void previous_tab_stop();
    void leave_snippet();

    // Asks for the context menu below the caret, scrolling to it first, as the menu key does.
    void request_context_menu_at_caret();

    // The caret rectangle of byte `offset`, in viewport coordinates.
    QRect cursor_rect(std::size_t offset) const;

    // The byte of the character that the point, in viewport coordinates, is over; none for the
    // gutter, the space past the end of a line and the space below the text.
    std::optional<std::size_t> character_at(const QPoint& point) const;

    // The bytes of the text that are marked as a link to a definition, in the color of
    // `editorLink.activeForeground` and underlined, which the owner sets while the key of Go to
    // Definition is held over text that has one. Edits to the text take the mark away.
    void set_definition_link(std::optional<std::pair<std::size_t, std::size_t>> bytes);
    const std::optional<std::pair<std::size_t, std::size_t>>& definition_link() const {
        return definition_link_;
    }
    // The byte offset nearest to a point in viewport coordinates.
    std::size_t offset_at(const QPoint& point) const;

    // True while an input method composition is shown, which owns the keys it is using.
    bool composing() const {
        return !preedit_.isEmpty();
    }

    // The space before the text of a line and around the line numbers, at the zoom of the settings.
    int text_padding() const {
        return text_padding_;
    }
    int gutter_padding() const {
        return gutter_padding_;
    }
    int line_height() const {
        return line_height_;
    }
    int char_width() const {
        return char_width_;
    }
    // How many QTextLayouts the view has made since it was created, one for a line and one for each
    // part of a long line, which tells a test whether a paint, a hit test or an edit reused the
    // cached ones.
    std::size_t layouts_built() const {
        return layouts_built_;
    }

signals:
    // The user changed the text: typing, deleting, pasting, undo or redo.
    void text_changed(const anvil::core::DocumentChange& change);
    // The user typed this text, after the text changed and the carets moved: one character of the
    // keyboard, or what an input method committed.
    void typed(const QString& text);
    // The selections changed, whether or not the text did.
    void selections_changed();
    void tab_stop_changed();
    // The text shown may differ from before: the user or someone else edited it, or another
    // document is shown.
    void content_changed();
    // The user asked for the context menu, to be shown at `position` in global coordinates.
    void context_menu_requested(const QPoint& position);
    // The user clicked the text at this byte with the key of Go to Definition: Ctrl, or Alt when
    // Ctrl adds cursors.
    void definition_requested(std::size_t offset);
    // The pointer is over a word at this byte with that key held, or is not any more.
    void definition_pointed_at(std::optional<std::size_t> offset);
    // The user clicked a web address with that key: its text.
    void link_requested(const QString& url);
    // The pointer moved, or a key changed, with the pointer over the character at this byte, or
    // over none. `definition_key` says whether the key of Go to Definition is the one held, which
    // lets the hover show where `editor.hover.enabled` asks for a key.
    void pointer_moved(std::optional<std::size_t> character, bool definition_key);
    // The pointer left the text.
    void pointer_left();
    // A mouse button was pressed in the view.
    void pointer_pressed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    bool viewportEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void changeEvent(QEvent* event) override;
    // Tab is a key of the editor, not a request to move the focus to the next widget.
    bool focusNextPrevChild(bool next) override;

private:
    class Corner;
    struct ShownLine;
    // A place in the text that stays put while the lines are wrapped differently.
    struct TextPlace {
        std::size_t line = 0;
        std::size_t column = 0;
    };
    void press_line_number(const QPoint& viewport_point, Qt::KeyboardModifiers modifiers);
    // The row under the point; the last one below the text.
    std::size_t row_under(const QPoint& viewport_point) const;
    // Selects the lines that a drag by lines reaches when the pointer is on `row`.
    void drag_lines_to_row(std::size_t row);
    bool is_line_drag() const {
        return mouse_drag_ == MouseDrag::lines || mouse_drag_ == MouseDrag::added_line ||
               mouse_drag_ == MouseDrag::added_cursor_lines;
    }
    // Selects to where the pointer is, in the way of the drag that is going on.
    void drag_to(const QPoint& viewport_point);
    bool is_column_drag() const;
    bool is_past_the_edge(const QPoint& viewport_point) const;
    void end_drag();
    // The point of the text, in the coordinates of `drag_origin_`, that the viewport point shows.
    QPoint text_point(const QPoint& viewport_point) const;
    // Selects the rectangle between `drag_origin_` and the pointer, one selection on each line,
    // clamped to the end of lines that are shorter; the line of the pointer has the primary one.
    void select_column_to(const QPoint& viewport_point);
    // Whether `modifiers` hold the modifier that adds a cursor, and one of the others.
    bool has_multi_cursor_modifier(Qt::KeyboardModifiers modifiers) const;
    bool has_other_modifier(Qt::KeyboardModifiers modifiers) const;
    // Whether `modifiers` are the key of Go to Definition and no other.
    bool is_definition_modifier(Qt::KeyboardModifiers modifiers) const;
    // Follows the pointer and the modifiers: which word, if any, a click would go to the
    // definition of.
    void refresh_definition_pointer(Qt::KeyboardModifiers modifiers);
    // Tells what is under the pointer, for the hover. A key tells it only when it changes whether
    // the key of Go to Definition is held, so that typing with the pointer at rest is not the
    // pointer coming to rest.
    void notify_pointer(Qt::KeyboardModifiers modifiers, bool by_key = false);
    std::optional<core::Link> link_under(const QPoint& point) const;
    QString follow_link_hint() const;
    // The squiggle of a diagnostic, or with `dots` the three dots of a hint, below the text from
    // `from` to `to`.
    void draw_squiggle(QPainter& painter, qreal from, qreal to, qreal bottom, const QColor& color,
                       bool dots) const;
    // The shade along the top edge that says there is text above.
    void draw_scroll_shadow(QPainter& painter, const QColor& color) const;
    // Draws the marks for the spaces and tabs of the line that `render_whitespace_` asks for.
    // A number that differs when the spans of the highlighter on `line` differ.
    std::size_t span_digest(std::size_t line) const;
    // The format of each span of the highlighter on `line`, whose text has `size` UTF-16 units.
    QList<QTextLayout::FormatRange> syntax_formats(const core::TokenTheme& token_theme,
                                                   std::size_t line, qsizetype size) const;
    // `row` of the line, whose columns `shown` are on screen and whose text begins at `origin_x`.
    void draw_whitespace(QPainter& painter, ShownLine& line, std::size_t row,
                         std::span<const core::ColumnRange> selected,
                         std::pair<std::size_t, std::size_t> shown, qreal origin_x, int y,
                         const QColor& color) const;

    // The layout of `line`, from the cache when it is there.
    std::shared_ptr<ShownLine> layout_line(std::size_t line) const;
    std::shared_ptr<ShownLine> build_layout(std::size_t line) const;
    // Drops every cached layout.
    void clear_layouts();
    // Brings the cache to the text after `change`: layouts of the replaced lines are dropped and
    // the ones below move with their lines.
    void update_layouts(const core::DocumentChange& change);
    // The number of layouts kept: enough for the lines in view and the lines around them.
    std::size_t layout_capacity() const;
    int gutter_width() const;
    int text_origin_x() const;
    // The width of the part of the viewport that shows text.
    int text_width() const;
    // The width that a row ending at `end` asks the scroll bar to reach: none for a wrapped row
    // that fits in the view.
    int scroll_width(qreal end) const;
    // Whether lines wrap at the width of the view, or at a column that it may narrow.
    bool wraps_at_view() const;

    // What the rows are made with now, or nothing when lines do not wrap.
    std::optional<core::WrapOptions> wrap_options() const;
    // Sets how lines wrap, without making the rows.
    void set_wrap_mode(Wrapping wrapping, std::size_t column);
    // Makes the rows if they are not those of the document's text.
    void sync_rows() const;
    // Brings the rows to the text after `change`, when they are those of the text before it.
    void apply_rows(const core::DocumentChange& change);
    void follow_find_scope(const core::DocumentChange& change);
    void show_changed_elsewhere();
    // Wraps again if what the rows are made with has changed.
    void rewrap();
    // Makes the layouts and rows anew and scrolls `place` to `pixels` above the top.
    void reflow(const TextPlace& place, int pixels);
    TextPlace top_place() const;
    // The row that shows `place`.
    std::size_t row_of_place(const TextPlace& place) const;
    // The rows of the document, which are its lines when none wraps.
    std::size_t row_count() const;
    std::size_t first_row(std::size_t line) const;
    std::size_t line_of_row(std::size_t row) const;
    // A place that the pointer can be on: an offset, and whether it is the end of a row that the
    // line goes on from.
    struct Hit {
        std::size_t offset = 0;
        bool row_end = false;
    };
    Hit hit_at(const QPoint& point) const;
    // Selects to `hit` for a drag by characters or words.
    void extend_drag_to(const Hit& hit);
    // Whether a click at `offset` is one more of the clicks in a row.
    bool follows_clicks(std::size_t offset) const;
    // What a double click selects instead of a word, see EditController::block_at.
    std::optional<core::Selection> double_click_block(std::size_t offset) const;
    // What a fourth click and the ones after it do.
    void select_all_by_click();
    // The place on row `row` nearest to `x`, counted from the left edge of the rows.
    Hit hit_at_row(std::size_t row, qreal x) const;
    // The row of the line that shows the caret at `offset`, whose column is `column`.
    std::size_t caret_part(const ShownLine& line, std::size_t column, std::size_t offset) const;
    void apply(const core::EditOutcome& outcome);
    core::TypingRules typing_rules() const;
    void type_text(const QString& text);
    void move_by_page(bool down, bool extend);
    void update_metrics();
    void update_scroll_bars();
    void ensure_cursor_visible();
    // Goes where the caret shows, over time with smooth scrolling.
    void reveal(QPoint position);
    void restart_caret_blink();
    void take_indentation();

    struct Colors;
    Colors current_colors() const;

    // What is marked around the carets and selections in the shown text.
    struct Marks {
        std::vector<std::size_t> brackets;
        std::optional<core::Search> selection;
        std::optional<core::Search> word;
    };
    Marks current_marks() const;
    // What the brackets of the carets were found from, and what was found.
    struct BracketMarksKey {
        const core::Document* document;
        std::uint64_t version;
        core::SelectionSet selections;
        std::size_t begin;
        std::size_t end;
        core::MatchBrackets mode;
        const core::Highlighter* highlighter;
        std::uint64_t highlighter_version;
        bool operator==(const BracketMarksKey&) const = default;
    };
    struct BracketMarks {
        BracketMarksKey key;
        std::vector<std::size_t> brackets;
    };
    mutable std::optional<BracketMarks> bracket_marks_;

    // The indent guides of the shown lines.
    struct Guides {
        std::size_t first_line = 0;
        // The number of guides of each line from the first.
        std::vector<std::size_t> levels;
        core::ActiveIndentGuide active;
    };
    Guides current_guides(std::size_t first_line, std::size_t last_line) const;

    // The search that Ctrl+D started and keeps while the selections are the ones it made.
    struct OccurrenceSession {
        std::optional<core::Selection> first;
        core::Search search;
        core::SelectionSet selections;
        bool uses_find_options = false;
        bool match_case = false;
        bool whole_word = false;
    };
    // The session if it still describes the selections and the find options, otherwise none.
    OccurrenceSession* occurrence_session(const OccurrenceSource& source);
    void add_occurrence(const OccurrenceSource& source, bool next);
    std::optional<OccurrenceSession> begin_occurrence_session(const OccurrenceSource& source) const;

    const WorkbenchColors* colors_ = nullptr;
    QMetaObject::Connection colors_connection_;
    std::shared_ptr<core::Document> document_;
    std::unique_ptr<core::EditController> controller_;
    std::function<core::TypingRules()> typing_rules_source_;
    std::function<FindState()> find_state_source_;
    std::function<bool()> off_side_source_;
    bool indent_guides_ = true;
    bool highlight_active_indent_guide_ = true;
    core::MatchBrackets match_brackets_ = core::MatchBrackets::always;
    bool selection_highlight_ = true;
    bool occurrences_highlight_ = true;
    // The text changed after the selections last moved on their own, which ends the marking of the
    // word at the caret.
    bool typed_since_move_ = false;
    int text_padding_ = 6;
    int shadow_height_ = 6;
    int gutter_padding_ = 8;
    int line_height_ = 19;
    // The space above the text in its line, which centers it.
    int text_top_ = 0;
    double line_height_ratio_ = 1.35;
    int char_width_ = 8;
    std::size_t tab_size_ = 4;
    bool insert_spaces_ = true;
    bool use_tab_stops_ = true;
    // The settings behind the two above.
    core::Indentation default_indentation_{};
    bool detect_indentation_ = true;
    core::RenderWhitespace render_whitespace_ = core::RenderWhitespace::selection;
    bool render_control_characters_ = true;
    int max_line_width_ = 0;
    core::WheelSettings wheel_;
    core::WheelClassifier wheel_classifier_;
    bool smooth_scrolling_ = false;
    std::unique_ptr<ScrollAnimator> animator_;
    // While set, an edit or a caret movement does not scroll to the caret: the caller does it once.
    bool hold_reveal_ = false;
    bool scroll_beyond_last_line_ = true;
    int scroll_beyond_last_column_ = 4;
    bool caret_visible_ = true;
    // What moving the mouse with the button down does: nothing, extends the selection the press
    // made (and becomes a column selection when the mouse asks for one), or selects a rectangle
    // between where the press was and the pointer.
    // `words` and `lines` extend by whole words and lines. `added_line` moves the line that was
    // added with the multi-cursor modifier. The rest keep the other selections: after a double
    // and a third click with the modifier `added_cursor_words` and `added_cursor_lines`, and
    // `extend_added_words` after one click with it that leaves a selection of words.
    enum class MouseDrag {
        none,
        extend,
        extend_added_cursor,
        extend_added_words,
        column,
        words,
        lines,
        added_line,
        added_cursor_words,
        added_cursor_lines,
    };
    MouseDrag mouse_drag_ = MouseDrag::none;
    // The drag started by removing a cursor, which goes by the unit of the primary selection.
    bool follow_unit_ = false;
    MouseDrag drag_by_unit() const;
    // Where a press was, in text coordinates (x from the start of the text, y from the top of the
    // document), so that scrolling during a drag does not move it.
    QPoint drag_origin_;
    // Where the pointer of the drag was last seen, and the keys that were held with it.
    QPoint drag_pointer_;
    Qt::KeyboardModifiers drag_modifiers_;
    QTimer drag_timer_;
    QElapsedTimer drag_clock_;
    // The part of a pixel that a step of a drag past the edge has yet to scroll.
    double drag_remainder_ = 0;
    core::MultiCursorModifier multi_cursor_modifier_ = core::MultiCursorModifier::alt;
    std::optional<std::pair<std::size_t, std::size_t>> definition_link_;
    std::uint64_t definition_link_version_ = 0;
    // The last place of the pointer in the viewport, and whether it is over the viewport.
    QPoint pointer_;
    bool pointer_inside_ = false;
    bool hover_definition_key_ = false;
    // The bytes of the word that the pointer is over with the key of Go to Definition held.
    std::optional<std::pair<std::size_t, std::size_t>> pointed_word_;
    // Where a press with the key of Go to Definition was, until its release.
    std::optional<std::size_t> definition_press_;
    // The web address under the pointer with that key held, which has the underline.
    std::optional<core::Link> pointed_link_;
    bool links_ = true;
    bool column_selection_ = false;
    bool double_click_selects_block_ = true;
    QTimer caret_timer_;
    // The clicks in a row, from a double click on: valid since the last of them, how many there
    // are, and where, as a further click counts only at the same place.
    QElapsedTimer since_multi_click_;
    int multi_clicks_ = 0;
    std::size_t multi_click_offset_ = 0;
    QString preedit_;
    std::vector<core::Match> highlights_;
    std::optional<core::Match> find_scope_;
    std::shared_ptr<const core::Highlighter> highlighter_;
    std::uint64_t painted_highlighter_version_ = 0;
    std::shared_ptr<const core::DiagnosticMarks> diagnostic_marks_;
    // The factor of the zoom, for the shapes below marked text.
    qreal diagnostic_scale_ = 1;
    struct CachedLayout {
        std::shared_ptr<ShownLine> layout;
        std::uint64_t used = 0;
        // A stale layout of a long line is made again, and only passes its widths before column
        // `unchanged` to the new one.
        bool stale = false;
        std::size_t unchanged = std::numeric_limits<std::size_t>::max();
    };
    // The layouts of lines by line number, valid for the document at `layout_version_`.
    mutable std::unordered_map<std::size_t, CachedLayout> layouts_;
    mutable std::uint64_t layout_version_ = 0;
    mutable std::uint64_t layout_clock_ = 0;
    mutable std::size_t layouts_built_ = 0;
    std::optional<OccurrenceSession> occurrence_session_;
    Wrapping wrapping_ = Wrapping::off;
    std::size_t wrap_column_ = 80;
    // The rows of the document at `rows_version_`, while lines wrap.
    mutable std::optional<core::RowMap> rows_;
    mutable std::uint64_t rows_version_ = 0;
};

} // namespace anvil::ui
