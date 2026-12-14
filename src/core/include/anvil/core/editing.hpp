#pragma once

#include "anvil/core/auto_closing.hpp"
#include "anvil/core/document.hpp"
#include "anvil/core/highlighter.hpp"
#include "anvil/core/language_comments.hpp"
#include "anvil/core/row_map.hpp"
#include "anvil/core/search.hpp"
#include "anvil/core/snippet_session.hpp"
#include "anvil/core/snippet_variables.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

namespace cursor_commands {
class Model;
struct Command;
struct Sel;
} // namespace cursor_commands

enum class Motion {
    left,
    right,
    up,
    down,
    // Column 1 of the line.
    line_start,
    // VS Code's Home: the first character that is not a space or a tab, or column 1 when the caret
    // is already there or the line has nothing else.
    home,
    line_end,
    document_start,
    document_end,
    word_left,
    word_right,
};

// Which of VS Code's line comment commands runs: Toggle Line Comment, Add Line Comment or Remove
// Line Comment.
enum class LineCommentType { toggle, add, remove };

// What the comment commands need to know besides the text and the selections.
struct CommentOptions {
    // The tokens of the language of the document.
    LanguageComments tokens;
    // `editor.tabSize`: the width of a tab, which aligns the comment tokens of indented lines.
    std::size_t indent_size = 4;
    // `editor.comments.insertSpace`: a space follows a line token and surrounds a block comment.
    bool insert_space = true;
    // `editor.comments.ignoreEmptyLines`: a line with nothing on it gets no line token, unless the
    // lines of a toggle are all like that.
    bool ignore_empty_lines = true;
};

// What an editing command did.
struct EditOutcome {
    // Set when the text changed, including by undo and redo.
    std::optional<DocumentChange> change;
    // True when the selections differ from before the command.
    bool selections_changed = false;

    bool changed_anything() const {
        return change.has_value() || selections_changed;
    }
};

// The word that a caret at `offset` is in or next to: the run of word characters (see classify)
// around it on its line. A caret between two words belongs to the one after it. Nothing when the
// characters on both sides of the caret are not word characters. An offset inside a character moves
// back to its start, and one past the end is the end.
std::optional<Selection> word_at(const Text& text, std::size_t offset);

// Whether the selections after the first all have the text of the first, ignoring case unless
// `match_case`. True for one selection; false when one of several is a caret.
bool selections_share_text(const Text& text, const std::vector<Selection>& selections,
                           bool match_case);

// What "add selection to next find match" searches for, as VS Code starts it from the primary
// selection.
struct OccurrenceQuery {
    // A literal query for the text of the selection, or for the word under a lone caret.
    Query query;
    // The word under a caret, which the first command selects instead of looking for a match.
    std::optional<Selection> first;
};

// What copy puts on the clipboard.
struct CopiedText {
    // The pieces joined by line breaks.
    std::string text;
    // True when `text` stands for the line of a lone caret: it is that line followed by a line
    // break, and pasting it into a lone caret inserts it above that caret's line.
    bool whole_line = false;
    // The separate pieces when there are several, one per selection, and one per line for the
    // carets: pasting them into as many cursors gives each its own piece. Empty otherwise.
    std::vector<std::string> pieces;
};

// A completion to put in at the carets, as VS Code inserts one.
struct Completion {
    // How much of the line the text replaces before and after the active end of each selection,
    // besides the selection, in UTF-16 code units. A cursor whose line does not have the same
    // text there as that of the primary one replaces its selection alone.
    std::size_t overwrite_before = 0;
    std::size_t overwrite_after = 0;
    std::string text;
    // `text` is in the syntax of snippets (see expand_snippet).
    bool snippet = false;
    // The lines of `text` start with the indentation of the line that it goes into, written with
    // spaces or tabs as `insert_spaces` says (VS Code's `adjustWhitespace`).
    bool keep_indentation = true;
    bool insert_spaces = true;
    SnippetVariables variables = {};
};

// What a selection was made of, which is what extending it with the mouse goes by.
enum class SelectionUnit { characters, words, lines };

// The editing commands a user triggers with the keyboard and mouse, applied to a document: typing,
// deleting, moving and selecting, and undo. They work on every selection at once, so multiple
// cursors need no special handling.
//
// Characters are Unicode code points; a base character with combining marks counts as several.
// Vertical movement alone goes by visible columns (see visible_column.hpp). While the lines of a
// view wrap, vertical movement, Home and End go by its rows (see set_row_source).
//
// The controller keeps the state that is not part of the document: the column that vertical
// movement tries to return to, and whether the last edit may be joined by the next one into a
// single undo step. The document must outlive the controller.
class EditController {
public:
    explicit EditController(Document& document) : document_(document) {}

    // The width of a tab stop for visible columns (`editor.tabSize`), at least 1.
    void set_tab_size(std::size_t tab_size) {
        tab_size_ = tab_size;
    }

    // `editor.useTabStops`: Backspace in the indentation of a line and Indent and Outdent Line go
    // by tab stops.
    void set_use_tab_stops(bool use_tab_stops) {
        use_tab_stops_ = use_tab_stops;
    }

    // The rows of the view that the commands are for, asked for when a command needs them; null
    // while its lines do not wrap.
    void set_row_source(std::function<const RowMap*()> rows) {
        row_source_ = std::move(rows);
    }
    // Where a line wraps, an offset is both the end of one row and the start of the next. True
    // for the active end of a selection that is at the end of the earlier row, which End and
    // moving there leave it at until the selections or the text change by other means.
    bool ends_row(std::size_t offset) const;

    // --- editing ---

    // Replaces every selection with `text`, leaving a caret after it. Typing that follows typing
    // without other changes in between undoes as one step; text with a line break never joins.
    EditOutcome type(std::string_view text);
    // A character typed at the keyboard, with VS Code's rules for pairs: a closing character
    // is stepped over (by default only one that typing inserted), an opening one is completed,
    // selections are surrounded, and anything else is typed as by type(). Call
    // close_typed_pair() after the outcome has been shown.
    EditOutcome type_character(std::string_view character, const TypingRules& rules);
    // Inserts the closing part of an opening of several characters that type_character()
    // completed, as an undo step of its own; does nothing after any other character.
    EditOutcome close_typed_pair();
    // Tells the controller about a change of the document that it did not make, such as an edit
    // of an extension or of another view of the document, so that the pairs that typing inserted
    // and the tab stops of a snippet stay remembered where the change leaves them. A change that
    // is not reported makes the controller forget them at its next use.
    void follow_outside_change(const DocumentChange& change);
    // Like type(), but never joins an undo step. With `whole_line`, text that is exactly one line
    // ending in a line break (copied_text() with whole_line set) is inserted at the start of the
    // line of each caret, which moves down with the text, provided every selection is an empty
    // caret. Anything else is pasted like ordinary text.
    //
    // With several cursors, `pieces` (copied_text().pieces of the copy that `text` came from) are
    // given to the cursors one each when there are as many as cursors. Otherwise a `text` that
    // is not a whole line, and has as many lines as there are cursors, ignoring one line break at
    // its end, goes one line to each cursor. Everything else is pasted at every cursor. The
    // selections are replaced and the carets inserted at, in document order, as one undo step.
    EditOutcome paste(std::string_view text, bool whole_line = false,
                      const std::vector<std::string>& pieces = {});
    // Replaces the ranges with their texts as one undo step that never joins typing. The edits are
    // in coordinates of the current text, and must be valid as for Document::apply_edits. The
    // selections move with the edits unless `selection_after` is given, which then becomes the only
    // selection.
    EditOutcome replace_ranges(std::vector<Edit> edits,
                               std::optional<Selection> selection_after = std::nullopt);
    // Puts a completion in at every cursor as one undo step that typing does not join, and selects
    // the first tab stop of a snippet. A snippet with tab stops starts a session (see
    // in_snippet()); the session before it ends, unless the new snippet has nothing to visit.
    EditOutcome complete(const Completion& completion);

    // --- snippets ---

    // Whether a snippet session is on: the selections are in the tab stops of an inserted snippet
    // and there is a further one. It ends at the final tab stop, when the selections leave the
    // places of the tab stops, and when the insertion is undone.
    bool in_snippet();
    std::optional<SnippetSession::Choice> snippet_choice();
    EditOutcome accept_snippet_choice(std::size_t option);
    bool has_previous_tab_stop();
    // Selects the next or the previous tab stop, at every place of it. Nothing outside a session.
    EditOutcome next_tab_stop();
    EditOutcome previous_tab_stop();
    // Ends the session and keeps the primary selection alone.
    EditOutcome leave_snippet();
    // The places of the tab stops of the session, for painting.
    std::vector<SnippetSession::Place> snippet_places() const;
    // Enter as VS Code does it: the indentation follows `editor.autoIndent` and the rules of the
    // language, and typing that follows joins its undo step.
    EditOutcome insert_newline(const TypingRules& rules);
    // Deletes the selections, or the character before each caret. A caret with only spaces and
    // tabs before it on its line deletes back to the previous tab stop, with use of tab stops.
    EditOutcome delete_backward();
    // As delete_backward(), but between the two characters of a pair (by default one that typing
    // completed), both are deleted.
    EditOutcome delete_backward(const TypingRules& rules);
    // Deletes the selections, or the character after each caret.
    EditOutcome delete_forward();
    // Deletes the selections, or from each caret what VS Code's `deleteWordLeft` and
    // `deleteWordRight` take: the blanks beside it (two or more on the left), else the word or the
    // run of punctuation, else the rest of the line or the line break. One undo step.
    EditOutcome delete_word_left();
    EditOutcome delete_word_right();
    // Deletes the selections, for cut.
    EditOutcome delete_selection();
    // Deletes what copied_text() copies, for cut: the selections, and the lines of the carets with
    // their line breaks (the break before the last line of several, so that no empty line is left
    // behind, unless the line before is cut as well). Carets on the same line cut it once. Ranges
    // that overlap are deleted as one. Every cursor ends as a caret where its text was.
    EditOutcome delete_cut();

    EditOutcome undo();
    EditOutcome redo();

    // --- selecting ---

    // Moves every active end; the anchors move too unless `extend` is set. Without `extend`, left
    // and right collapse a selection to its start or end instead of moving. Extending a selection
    // of words or lines (see selection_unit) keeps what it started with, so its anchor can change.
    // `lines` is how many lines or rows Up and Down go, which a page movement makes more than
    // one. Up and Down keep a column for every selection: one that a shorter line stops goes back
    // to it on the next long enough one. Without `extend` they start from the start of a
    // selection (Up) or its end (Down).
    EditOutcome move(Motion motion, bool extend = false, std::size_t lines = 1);
    EditOutcome select_all();
    // Makes `range` the only selection, with its active end at `range.active`. Offsets move back
    // to a character boundary.
    EditOutcome select(Selection range);
    // Makes `ranges` the selections, with the one at index `primary` primary. Offsets move back to
    // a character boundary, and ranges that overlap are merged. `row_ends` are the active ends
    // that are at the end of a row (see ends_row).
    EditOutcome select_ranges(std::vector<Selection> ranges, std::size_t primary = 0,
                              std::vector<std::size_t> row_ends = {});
    // Places a single caret, or with `extend` moves the active end of the primary selection.
    // `row_end` puts it at the end of the earlier row where the line wraps there.
    EditOutcome set_caret(std::size_t offset, bool extend = false, bool row_end = false);
    // Drops every selection but the primary one, which keeps its extent.
    EditOutcome keep_primary_selection();
    // Adds a caret without removing the others.
    EditOutcome add_caret(std::size_t offset, bool row_end = false);
    // What a click with the multi-cursor modifier does: with several selections, the first that
    // has `offset` in it or at an end of it is removed, and otherwise a caret is added there.
    // When the primary selection is removed, the one made next, or the one made before it when it
    // was the last, is primary (see SelectionSet).
    EditOutcome toggle_caret(std::size_t offset, bool row_end = false);
    // Selects what a double click at `offset` does: the word that holds it or ends there, the run
    // of punctuation that holds it, or else the spaces around it, which can be none.
    EditOutcome select_word_at(std::size_t offset);
    // What a double click at `offset` selects instead of a word where it is just inside a bracket
    // or a quote: the text between the brackets of a matching pair, or the text of a string that
    // the `highlighter` shows, which also leaves out the brackets in strings, comments and regular
    // expressions. Brackets come first, as in VS Code.
    std::optional<Selection> block_at(std::size_t offset, const Highlighter* highlighter) const;
    // Selects `block` as a range of characters from its start, so that a drag by words goes on
    // from there and Shift extends it by characters, as in VS Code.
    EditOutcome select_block(Selection block);
    // What a double click with the multi-cursor modifier does, and a drag that follows it: an
    // empty primary selection takes the word at `offset`, as select_word_at finds it. Another is
    // extended to `offset` by words: to the far end of a word that `offset` is inside of, and
    // never to less than what it started with, which is that word, or its anchor. The other
    // selections stay.
    EditOutcome move_word_to(std::size_t offset);
    // Extends the primary selection by words to `offset`, as move_word_to extends a selection,
    // also when it is empty. The other selections are dropped unless `keep_others`.
    EditOutcome extend_words_to(std::size_t offset, bool keep_others = false);
    // Selects the whole line containing `offset`, including its line break, as a click on its
    // number does.
    EditOutcome select_line_at(std::size_t offset);
    // Adds that line as another selection, which becomes the primary one. With several selections,
    // one that covers the line already is dropped instead.
    EditOutcome add_line_at(std::size_t offset);
    // Makes the primary selection that line, and leaves the others.
    EditOutcome move_line_to(std::size_t offset);
    // Extends the primary selection by lines to `offset`, in the row that begins at `row` and
    // before `next_row`: to `row` above the line the selection started on, to `next_row` below
    // it, and to the end of what it started with on that line. What it started with is the word
    // or line that it was made as, and its anchor when it was made otherwise. The other
    // selections are dropped unless `keep_others`.
    EditOutcome extend_lines_to(std::size_t offset, std::size_t row, std::size_t next_row,
                                bool keep_others = false);
    // What the primary selection was made of: words after select_word_at or move_word_to, lines
    // after select_line_at, add_line_at or move_line_to, and still so after extending it by words
    // or lines, or with a movement other than one by words. A selection that changes by other
    // means is made of characters again.
    SelectionUnit selection_unit() const;

    // --- cursors ---

    // Adds, for every selection, a copy of it one line up or down: each end of the copy goes to
    // the visible column that end wants on the neighboring line, which is the one it had, or the
    // one it would have had on a longer line (the width that a short line took away is
    // remembered while the cursors are added again and again). At the first line (up) and the
    // last line (down) the copy is the selection itself, so nothing is added.
    EditOutcome add_cursors_vertically(bool down);
    // Replaces the selections with a caret at the end of every line they cover: of each line of a
    // selection except the last, and at the end of the last unless the selection ends at the
    // start of it. Selections that are carets give nothing; when no selection gives a caret,
    // nothing changes.
    EditOutcome add_cursors_to_line_ends();
    // Replaces every selection with a caret where Go to Bracket takes the start of it (see
    // jump_to_bracket). With a `highlighter`, brackets in strings, comments and regular
    // expressions are left out.
    EditOutcome jump_to_bracket(const Highlighter* highlighter = nullptr);
    // Grows every selection to the next range around it, as VS Code's Expand Selection does (see
    // selection_ranges): each selection steps through the ranges of its own caret, the end that
    // is active, that contain it. The steps are remembered while the selections stay as the
    // command left them, so that shrink_selection() goes back through the same ranges. The
    // results are not reversed selections. With a `highlighter`, brackets in strings, comments
    // and regular expressions are left out.
    EditOutcome expand_selection(const Highlighter* highlighter = nullptr);
    // Goes back one range of those that expand_selection() went through. After any other change
    // of the text or the selections it starts from the selections as they are, which have no
    // range to go back to, so it does nothing.
    EditOutcome shrink_selection();

    // --- lines ---

    // Moves the lines that each selection touches one line up or down, over the line above or
    // below them. A selection that ends at the start of a line does not touch that line. The
    // selections move with their text, and the text of the block above or below goes the other
    // way. A selection at the first line (up) or on the last line (down) stays where it is. When
    // the lines that two selections would swap overlap, the one later in the document is dropped.
    EditOutcome move_lines(bool down);
    // Copies the lines that each selection touches above or below themselves. The selections stay
    // with the text where they were: the copy is under them when going up, and above them when
    // going down, so the selections end up on the lower copy then. Selections that touch the same
    // line copy it once, for the first of them.
    EditOutcome copy_lines(bool down);
    // Copies the text of each selection after itself and selects the copy; a caret copies its
    // line below it, like copy_lines(true).
    EditOutcome duplicate_selection();
    // VS Code's Delete Line: the lines that the selections touch go, with a caret left where each
    // run of them was, in the column its first cursor had. One undo step, like the ones below.
    EditOutcome delete_lines();
    // VS Code's Insert Line Below and Above: a new line after or before the line of each cursor,
    // indented as Enter at the end of the line before it would be.
    EditOutcome insert_line_after(const TypingRules& rules);
    EditOutcome insert_line_before(const TypingRules& rules);
    // VS Code's Join Lines: the lines of each selection, or the line of a caret and the next one,
    // become one line, with a space where they meet.
    EditOutcome join_lines();
    // VS Code's Sort Lines Ascending and Descending: the lines of every selection are sorted, or
    // all lines when there is one selection on one line. Nothing happens when a selection has
    // fewer than two lines, or lines that are in order.
    EditOutcome sort_lines(bool descending);

    // --- indentation ---

    // VS Code's Tab: with a selection of several lines, or of a whole line, indents the lines by
    // one level and keeps them selected; otherwise replaces each selection with spaces or a tab up
    // to the next tab stop. A caret on a blank line that does not start with the indentation that
    // the rules of the language give it gets that as its line. One undo step.
    EditOutcome tab(const TypingRules& rules);
    // VS Code's Indent Line and Outdent Line: the leading white space of the lines of every
    // selection goes to the next or the previous tab stop, written with spaces or tabs. A
    // selection that ends at the start of a line leaves that line out, and an empty line stays
    // empty unless the selection is on that line alone. The spaces that line up the `*` of a block
    // comment, which Enter would add under the line above, do not count as indentation. One undo
    // step.
    EditOutcome indent_lines(bool insert_spaces, const TypingRules& rules = {});
    EditOutcome outdent_lines(bool insert_spaces, const TypingRules& rules = {});

    // --- comments ---

    // Toggle, add or remove the line comment token of the language on the lines of every selection
    // as VS Code's `LineCommentCommand` does: a toggle removes the tokens when every line has one
    // and adds them otherwise, at the smallest indentation of the lines; a selection that ends at
    // the start of a line leaves that line out; selections that share a line comment it once.
    // A language with only a block comment gets that around the text instead. One undo step.
    // As in VS Code, a cursor whose edits overlap those of an earlier cursor is dropped, and the
    // cursors that end up overlapping are merged. The caller decides what to do for a language that
    // has no tokens, which VS Code treats like any other.
    EditOutcome comment_lines(LineCommentType type, const CommentOptions& options);
    // Wraps the text of every selection in the block comment of the language, or unwraps it when it
    // is wrapped already, as VS Code's `BlockCommentCommand` does. Nothing happens when the
    // language has no block comment.
    EditOutcome toggle_block_comment(const CommentOptions& options);

    // --- occurrences ---

    // What to search for from the primary selection. A lone caret takes the word at it, which
    // matches whole words only and respects case whatever the options say; any other caret takes
    // the word at it, and a selection takes its text, both with `match_case` and `whole_word`.
    // Nothing for a caret that is not in a word.
    std::optional<OccurrenceQuery> occurrence_query(bool match_case, bool whole_word) const;
    // Whether the selections after the first all have the text of the first, ignoring case unless
    // `match_case`. False when one of them is a caret.
    bool selections_share_text(bool match_case) const;
    // Replaces every caret with the word at it, when it has one.
    EditOutcome expand_carets_to_words();
    // Adds `selection`, which becomes the primary one. A selection that overlaps another is
    // merged with it.
    EditOutcome add_selection(Selection selection);
    // Adds the first match of `search` that begins at or after the end of the primary selection,
    // wrapping around the text and skipping matches that overlap a selection, as the primary
    // selection. Does nothing when every match is taken.
    EditOutcome add_next_occurrence(const Search& search);
    // The mirror of add_next_occurrence: the last match that begins before the primary selection,
    // wrapping around from the end of the text.
    EditOutcome add_previous_occurrence(const Search& search);

    struct AllOccurrences {
        EditOutcome outcome;
        // More matches exist than `limit`, and only the first `limit` were selected.
        bool truncated = false;
    };
    // Replaces the selections with every match of `search`, up to `limit`. The match that meets
    // the primary selection becomes the primary one. Does nothing when there is no match.
    AllOccurrences select_all_occurrences(const Search& search, std::size_t limit,
                                          std::optional<Match> within = {});

    // The text of the selections, joined by line breaks when there are several; empty when only
    // carets are present.
    std::string selected_text() const;
    // The text for the clipboard, as VS Code puts it there: the selected text of each selection and
    // the line of each caret, which is its text and a line break (also on a last line that has
    // none), in document order, with the carets on one line giving it once. Several pieces are
    // joined by line breaks. Empty when the document has no selection and no caret to copy from.
    CopiedText copied_text() const;

private:
    enum class EditKind {
        none,
        typing,
        deleting_backward,
        deleting_forward,
    };

    EditOutcome apply(std::vector<Edit> edits, std::vector<Selection> selections_after,
                      EditKind kind, bool may_join);
    // Called with where edit_document() moves offsets that are given for the text that the edits
    // alone would make.
    using Carry = std::function<void(const std::function<std::size_t(std::size_t)>&)>;
    // `auto_whitespace` marks, by index, the edits that edit_document() is to note.
    EditOutcome apply_set(std::vector<Edit> edits, SelectionSet selections_after, EditKind kind,
                          bool may_join, std::vector<bool> auto_whitespace = {},
                          const Carry& carry = {});
    // Makes the edits of a command for each cursor as typing, in an undo step of their own that
    // the typing after them joins.
    EditOutcome apply_typed(const cursor_commands::Model& model,
                            const std::vector<cursor_commands::Command>& commands,
                            const std::vector<cursor_commands::Sel>& cursors);
    // Every edit of the controller goes through here: it takes along the removal of white space
    // that an earlier Enter or Tab left alone on a line. The white space that the insertions
    // marked in `auto_whitespace` leave alone on a line is noted for the next one.
    std::expected<DocumentChange, Error> edit_document(std::vector<Edit> edits, EditOptions options,
                                                       std::vector<bool> auto_whitespace = {},
                                                       const Carry& carry = {});
    // Indents the line for a typed character that the rules outdent, completing its pair.
    std::optional<EditOutcome> type_indented(std::string_view character, const TypingRules& rules);
    // Moves a typed closing bracket to the indentation of the line of its other one.
    std::optional<EditOutcome> type_closer(std::string_view character, const TypingRules& rules);
    EditOutcome replace_selections(std::string_view text, EditKind kind, bool may_join);
    // Replaces the selections, in document order, with one text each.
    EditOutcome replace_each_selection(const std::vector<std::string>& texts);
    enum class DeleteMode {
        forward,
        selections_only,
    };
    EditOutcome delete_with(DeleteMode mode);
    // Where Backspace at the caret `offset` deletes from.
    std::size_t delete_backward_from(std::size_t offset) const;
    // Whether an edit of `kind` now would be part of the undo step of the one before.
    bool joins(EditKind kind) const;
    EditOutcome delete_word(bool right);
    EditOutcome shift_lines(bool outdent, bool insert_spaces, const TypingRules& rules);
    // Makes the edits of one command for each cursor, as cursor_commands.hpp describes.
    EditOutcome run_commands(const cursor_commands::Model& model,
                             const std::vector<cursor_commands::Command>& commands,
                             const std::vector<cursor_commands::Sel>& cursors);
    EditOutcome adopt(SelectionSet selections, std::vector<std::size_t> row_ends = {});
    // The active ends at the end of a row, while the selections are those they were given for.
    std::vector<std::size_t> current_row_ends() const;
    // Applies the edits as one undo step that never joins typing, and makes `selections` the
    // selections with the one at index `primary` primary. Without edits only the selections change.
    EditOutcome apply_line_edit(std::vector<Edit> edits, std::vector<Selection> selections,
                                std::size_t primary);
    EditOutcome after_history(std::expected<std::optional<DocumentChange>, Error> result);

    EditOutcome step_selection(bool expand, const Highlighter* highlighter = nullptr);
    // Makes the edits as an undo step of their own, with the selections that `selections` finds
    // in the text that results; the first is the primary one.
    EditOutcome
    apply_placing(std::vector<Edit> edits,
                  const std::function<std::vector<Selection>(const Text& after)>& selections);
    EditOutcome insert_line(bool after, const TypingRules& rules);

    // Inserts `typed` and `close` at every caret, leaving the carets between them, and remembers
    // the pair that `open` starts.
    EditOutcome insert_pair(std::string_view typed, std::string_view open,
                            const std::string& close);
    // Remembers the pair around each caret that an edit has just completed.
    void remember_pairs(std::string_view open, std::string_view close);
    bool was_auto_closed(std::size_t offset) const;
    void follow_auto_closed(const DocumentChange& change);
    void check_auto_closed();
    // What is remembered about places in the text goes along with a change, and is checked
    // against the selections after one of them changes.
    void follow_tracked(const DocumentChange& change);
    void check_tracked();
    void check_snippet();
    EditOutcome move_tab_stop(bool forward);

    std::optional<SnippetSession> snippet_;
    // The version that the session has followed, and the history state from before its insertion.
    std::uint64_t snippet_version_ = 0;
    std::uint64_t snippet_before_ = 0;

    Document& document_;
    std::size_t tab_size_ = 4;
    bool use_tab_stops_ = true;
    // What a selection of words or lines started with. The record is that selection's for as long
    // as the text and the selection stay, whatever happens to the other selections, so that
    // extending it goes from that word or line.
    struct Started {
        std::uint64_t version;
        Selection selection;
        Match with;
        SelectionUnit unit;
    };
    std::vector<Started> started_;
    // The selections that the latest set was made of by merging others, which start with nothing.
    std::vector<Selection> merged_selections_;
    Match line_with_break(std::size_t offset) const;
    // What select_word_at selects.
    Selection word_or_run_at(std::size_t offset) const;
    // The set of `selections`, which are the current ones moved, changed or, when there are fewer,
    // with some removed after those of the same ranks: they keep the order the cursors were made
    // in. Selections of another number have none.
    SelectionSet same_cursors(std::vector<Selection> selections, std::size_t primary) const;
    // Replaces the primary selection and keeps the others.
    EditOutcome adopt_primary(Selection selection);
    // What is recorded for `selection`, or else its anchor and characters.
    Started started(Selection selection) const;
    // Records what the selection `made` started with, unless it is one of characters. When there
    // is no such selection, it was merged with another, and nothing is recorded.
    void remember_start(Selection made, Match with, SelectionUnit unit);
    // Adopts selections of which the primary one is a selection of `line`.
    EditOutcome adopt_line(std::vector<Selection> selections, std::size_t primary, Match line);
    EditKind last_kind_ = EditKind::none;
    // The document version and selections right after the last joinable edit.
    std::uint64_t last_version_ = 0;
    SelectionSet last_selections_;
    // How many visible columns each end of each selection wants beyond where it is, for the
    // selections in `leftovers_for_`; Up, Down and add_cursors_vertically keep it, so that a cursor
    // that passes or is added over a short line goes back to its column on the next long one. It is
    // negative for an end that a tab or a wide character took past the column it wants. Whatever
    // else changes the selections or the text empties it.
    struct Leftover {
        std::ptrdiff_t anchor = 0;
        std::ptrdiff_t active = 0;
    };
    SelectionSet leftovers_for_;
    std::vector<Leftover> leftovers_;
    // Where Up or Down by `lines` takes the end of a selection at `from`, and what it then wants
    // beyond that, as VS Code's `MoveOperations.vertical` does.
    struct Vertical {
        std::size_t offset = 0;
        bool ends_row = false;
        std::ptrdiff_t leftover = 0;
    };
    Vertical move_vertically(std::size_t from, bool from_ends_row, std::ptrdiff_t leftover,
                             std::ptrdiff_t lines, const RowMap* rows) const;
    // Keeps what `ends` has for each selection of the document, the first of equal ones.
    void keep_leftovers(std::vector<std::pair<Selection, Leftover>> ends);
    // What expand_selection() and shrink_selection() step through: for each selection of the start,
    // its ranges (the selection first) and where it is among them. Valid while the document is at
    // `version` with `selections`, which the last step left.
    struct SmartSelectStep {
        std::vector<Selection> ranges;
        std::size_t index = 0;
    };
    struct SmartSelectState {
        std::uint64_t version = 0;
        SelectionSet selections;
        std::size_t primary = 0;
        std::vector<SmartSelectStep> steps;
    };
    std::optional<SmartSelectState> smart_select_;
    // A pair that typing completed: where its opening starts, where its closing starts and ends.
    struct AutoClosed {
        std::size_t start = 0;
        std::size_t close = 0;
        std::size_t end = 0;
    };
    // One entry for each keystroke that completed pairs, with the pair of each cursor then; valid
    // while the document is at `auto_closed_version_`.
    std::vector<std::vector<AutoClosed>> auto_closed_;
    std::uint64_t auto_closed_version_ = 0;
    // The lines whose white space the next edit removes, valid while the document is at
    // `trim_version_`.
    std::vector<std::size_t> trim_lines_;
    std::uint64_t trim_version_ = 0;
    // What close_typed_pair() has to insert after the character that was typed.
    std::string pending_open_;
    std::string pending_close_;
    std::function<const RowMap*()> row_source_;
    // Sorted offsets, valid while the document is at `version` with `selections`.
    struct RowEnds {
        std::uint64_t version = 0;
        SelectionSet selections;
        std::vector<std::size_t> offsets;
    };
    RowEnds row_ends_;
};

} // namespace anvil::core
