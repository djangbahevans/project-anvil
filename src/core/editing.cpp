#include "anvil/core/editing.hpp"

#include "anvil/core/brackets.hpp"
#include "anvil/core/char_class.hpp"
#include "anvil/core/indent_rules.hpp"
#include "anvil/core/string_content.hpp"
#include "anvil/core/visible_column.hpp"
#include "cursor_commands.hpp"
#include "row_motion.hpp"

#include <algorithm>
#include <functional>
#include <numeric>

namespace anvil::core {
namespace {

using Signed = std::ptrdiff_t;

std::size_t previous_boundary(const Text& text, std::size_t offset) {
    do {
        --offset;
    } while (offset > 0 && !text.is_char_boundary(offset));
    return offset;
}

std::size_t next_boundary(const Text& text, std::size_t offset) {
    do {
        ++offset;
    } while (offset < text.size() && !text.is_char_boundary(offset));
    return offset;
}

// The code point that starts at `offset`, which must be a character boundary before the end.
char32_t codepoint_at(const Text& text, std::size_t offset) {
    return decode_code_point(text.slice(offset, 4), 0);
}

// The run of characters of the class of the one at `at` on its line, which must be a character
// boundary before the end and not a line break.
Selection class_run_at(const Text& text, std::size_t at) {
    const CharClass run = classify(codepoint_at(text, at));
    std::size_t start = at;
    while (start > 0) {
        const std::size_t before = previous_boundary(text, start);
        const char32_t c = codepoint_at(text, before);
        if (c == '\n' || classify(c) != run) {
            break;
        }
        start = before;
    }
    std::size_t end = next_boundary(text, at);
    while (end < text.size()) {
        const char32_t c = codepoint_at(text, end);
        if (c == '\n' || classify(c) != run) {
            break;
        }
        end = next_boundary(text, end);
    }
    return {start, end};
}

bool is_space_at(const Text& text, std::size_t offset) {
    return classify(codepoint_at(text, offset)) == CharClass::space;
}

// The run of word characters or of punctuation that holds the last character before `offset`, and
// from `begin` on, that is not white space.
std::optional<Selection> run_before(const Text& text, std::size_t offset, std::size_t begin) {
    while (offset > begin && is_space_at(text, previous_boundary(text, offset))) {
        offset = previous_boundary(text, offset);
    }
    if (offset == begin) {
        return std::nullopt;
    }
    return class_run_at(text, previous_boundary(text, offset));
}

// The run that holds the first character from `offset` on, and before `end`, that is not white
// space.
std::optional<Selection> run_after(const Text& text, std::size_t offset, std::size_t end) {
    while (offset < end && is_space_at(text, offset)) {
        offset = next_boundary(text, offset);
    }
    if (offset == end) {
        return std::nullopt;
    }
    return class_run_at(text, offset);
}

// Whether a movement by words goes past `run` when `next`, the character beyond it, is a letter.
// It does for a single byte, which is then a lone punctuation character: a run of letters has none
// beside it.
bool is_gone_past(const Text& text, const Selection& run, std::size_t next) {
    return run.end() - run.start() == 1 && classify(codepoint_at(text, next)) == CharClass::word;
}

// Where Ctrl+Right goes, as VS Code's `cursorWordEndRight`: to the end of the next word or run of
// punctuation, on the next line from the end of one.
std::size_t word_right(const Text& text, std::size_t offset) {
    std::size_t line = text.position_at(offset).line;
    if (offset == text.line_end(line) && line + 1 < text.line_count()) {
        offset = text.line_start(++line);
    }
    const std::size_t end = text.line_end(line);
    std::optional<Selection> run = run_after(text, offset, end);
    if (run && run->end() < end && is_gone_past(text, *run, run->end())) {
        run = run_after(text, run->end(), end);
    }
    return run ? run->end() : end;
}

// Where Ctrl+Left goes, as VS Code's `cursorWordLeft`: to the start of the word or run of
// punctuation before, on the line above from the start of one. With several cursors a lone
// punctuation character is not gone past, so that they stop at like places.
std::size_t word_left(const Text& text, std::size_t offset, bool several) {
    std::size_t line = text.position_at(offset).line;
    if (offset == text.line_start(line) && line > 0) {
        offset = text.line_end(--line);
    }
    const std::size_t begin = text.line_start(line);
    std::optional<Selection> run = run_before(text, offset, begin);
    if (!several && run && run->start() > begin &&
        is_gone_past(text, *run, previous_boundary(text, run->start()))) {
        run = run_before(text, run->start(), begin);
    }
    return run ? run->start() : begin;
}

std::size_t visible_column_at(const Text& text, std::size_t offset, std::size_t tab_size) {
    const std::size_t start = text.line_start(text.position_at(offset).line);
    const std::string before = text.slice(start, offset - start);
    return visible_column(before, before.size(), tab_size);
}

// Where Home goes from `offset`: the first character of the line that is not a space or a tab, or
// the start of the line when the caret is already at that character or the line has none.
std::size_t home_target(const Text& text, std::size_t offset) {
    const std::size_t line = text.position_at(offset).line;
    const std::size_t start = text.line_start(line);
    const std::size_t end = text.line_end(line);
    std::size_t first = start;
    constexpr std::size_t chunk = 64;
    while (first < end) {
        const std::string part = text.slice(first, std::min(chunk, end - first));
        const std::size_t blanks = part.find_first_not_of(" \t");
        if (blanks != std::string::npos) {
            first += blanks;
            break;
        }
        first += part.size();
    }
    return first == end || offset == first ? start : first;
}

// The selection from what it started with, a word or a line, to `active`, which keeps all of that:
// the anchor is its far end from `active`, as VS Code computes it.
Selection from_start(Match start, std::size_t active) {
    return {start.begin == start.end || active > start.begin ? start.begin : start.end, active};
}

// Ranks the selections in the order given, which is the order VS Code keeps its cursors in.
SelectionSet ranked(std::vector<Selection> selections, std::size_t primary = 0) {
    std::vector<std::uint64_t> ranks(selections.size());
    std::iota(ranks.begin(), ranks.end(), std::uint64_t{0});
    return SelectionSet::from(std::move(selections), primary, std::move(ranks));
}

} // namespace

std::optional<Selection> word_at(const Text& text, std::size_t offset) {
    offset = std::min(offset, text.size());
    while (!text.is_char_boundary(offset)) {
        --offset;
    }
    const auto is_word = [&text](std::size_t at) {
        return is_word_character(codepoint_at(text, at));
    };
    if (offset < text.size() && is_word(offset)) {
        return class_run_at(text, offset);
    }
    if (offset > 0 && is_word(previous_boundary(text, offset))) {
        return class_run_at(text, previous_boundary(text, offset));
    }
    return std::nullopt;
}

EditOutcome EditController::apply(std::vector<Edit> edits, std::vector<Selection> selections_after,
                                  EditKind kind, bool may_join) {
    const bool join = may_join && joins(kind);
    SelectionSet after =
        same_cursors(std::move(selections_after), document_.selections().primary_index());
    return apply_set(std::move(edits), std::move(after), kind, join);
}

bool EditController::joins(EditKind kind) const {
    return kind != EditKind::none && kind == last_kind_ && document_.version() == last_version_ &&
           document_.selections() == last_selections_;
}

EditOutcome EditController::apply_set(std::vector<Edit> edits, SelectionSet selections_after,
                                      EditKind kind, bool may_join,
                                      std::vector<bool> auto_whitespace, const Carry& carry) {
    const SelectionSet before = document_.selections();
    auto change = edit_document(
        std::move(edits),
        EditOptions{.selections_after = std::move(selections_after), .join_previous = may_join},
        std::move(auto_whitespace), carry);
    if (!change) {
        return {};
    }
    last_kind_ = kind;
    last_version_ = document_.version();
    last_selections_ = document_.selections();
    leftovers_.clear();
    follow_tracked(*change);
    check_tracked();
    return {std::move(*change), !(document_.selections() == before)};
}

EditOutcome EditController::replace_selections(std::string_view text, EditKind kind,
                                               bool may_join) {
    const std::string normalized = normalize_line_endings(text);
    std::vector<Edit> edits;
    std::vector<Selection> after;
    Signed shift = 0;
    for (const Selection& selection : document_.selections().all()) {
        edits.push_back({selection.start(), selection.end(), normalized});
        const std::size_t caret =
            static_cast<std::size_t>(static_cast<Signed>(selection.start()) + shift) +
            normalized.size();
        after.push_back(Selection::caret(caret));
        shift += static_cast<Signed>(normalized.size()) -
                 static_cast<Signed>(selection.end() - selection.start());
    }
    return apply(std::move(edits), std::move(after), kind, may_join);
}

EditOutcome EditController::type(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const bool has_line_break = text.find_first_of("\r\n") != std::string_view::npos;
    return replace_selections(text, EditKind::typing, !has_line_break);
}

EditOutcome EditController::paste(std::string_view text, bool whole_line,
                                  const std::vector<std::string>& pieces) {
    if (text.empty()) {
        return {};
    }
    const std::string normalized = normalize_line_endings(text);
    const auto& selections = document_.selections().all();
    if (selections.size() > 1) {
        std::vector<std::string> distributed;
        if (pieces.size() == selections.size()) {
            for (const std::string& piece : pieces) {
                distributed.push_back(normalize_line_endings(piece));
            }
        } else if (!whole_line) {
            std::string_view lines = normalized;
            if (lines.ends_with('\n')) {
                lines.remove_suffix(1);
            }
            std::size_t start = 0;
            for (;;) {
                const std::size_t end = lines.find('\n', start);
                distributed.emplace_back(lines.substr(start, end - start));
                if (end == std::string_view::npos) {
                    break;
                }
                start = end + 1;
            }
            if (distributed.size() != selections.size()) {
                distributed.clear();
            }
        }
        if (!distributed.empty()) {
            return replace_each_selection(distributed);
        }
    }

    const bool all_carets = std::ranges::all_of(
        selections, [](const Selection& selection) { return selection.empty(); });
    if (!whole_line || !all_carets || normalized.find('\n') != normalized.size() - 1) {
        return replace_selections(text, EditKind::none, false);
    }

    const Text& current = document_.text();
    std::vector<Edit> edits;
    std::vector<Selection> after;
    std::size_t shift = 0;
    for (const Selection& caret : selections) {
        const std::size_t line_start = current.line_start(current.position_at(caret.active).line);
        edits.push_back({line_start, line_start, normalized});
        shift += normalized.size();
        after.push_back(Selection::caret(caret.active + shift));
    }
    return apply(std::move(edits), std::move(after), EditKind::none, false);
}

EditOutcome EditController::replace_each_selection(const std::vector<std::string>& texts) {
    std::vector<Edit> edits;
    std::vector<Selection> after;
    Signed shift = 0;
    std::size_t index = 0;
    for (const Selection& selection : document_.selections().all()) {
        const std::string& text = texts[index++];
        edits.push_back({selection.start(), selection.end(), text});
        after.push_back(Selection::caret(
            static_cast<std::size_t>(static_cast<Signed>(selection.start()) + shift) +
            text.size()));
        shift += static_cast<Signed>(text.size()) -
                 static_cast<Signed>(selection.end() - selection.start());
    }
    return apply(std::move(edits), std::move(after), EditKind::none, false);
}

EditOutcome EditController::replace_ranges(std::vector<Edit> edits,
                                           std::optional<Selection> selection_after) {
    if (edits.empty()) {
        return {};
    }
    const SelectionSet before = document_.selections();
    EditOptions options;
    if (selection_after) {
        options.selections_after = SelectionSet::from({*selection_after});
    }
    auto change = edit_document(std::move(edits), std::move(options));
    if (!change) {
        return {};
    }
    last_kind_ = EditKind::none;
    leftovers_.clear();
    follow_tracked(*change);
    check_tracked();
    return {std::move(*change), !(document_.selections() == before)};
}

EditOutcome EditController::complete(const Completion& completion) {
    const Text& text = document_.text();
    const std::vector<Selection>& selections = document_.selections().all();
    const std::size_t primary = document_.selections().primary_index();
    const std::string normalized = normalize_line_endings(completion.text);
    const Indentation style{tab_size_, completion.insert_spaces};

    const auto ranks = document_.selections().ranks();
    std::vector<std::size_t> cursor_order(selections.size());
    std::iota(cursor_order.begin(), cursor_order.end(), 0);
    std::ranges::sort(cursor_order, [&](std::size_t left, std::size_t right) {
        if (left == primary || right == primary) {
            return left == primary && right != primary;
        }
        return ranks[left] < ranks[right];
    });
    std::vector<std::size_t> cursor_indices(selections.size());
    for (std::size_t index = 0; index < cursor_order.size(); ++index) {
        cursor_indices[cursor_order[index]] = index;
    }

    // What a cursor has next to it on its line, as far as the completion takes it.
    struct Reach {
        std::size_t from = 0;
        std::size_t to = 0;
        std::string before;
        std::string after;
    };
    const auto reach = [&](const Selection& selection) {
        const std::size_t caret = selection.active;
        const Position position = text.position_at(caret);
        Reach result;
        result.from =
            completion.overwrite_before >= position.column
                ? text.line_start(position.line)
                : text.offset_at({position.line, position.column - completion.overwrite_before});
        result.from = std::min(result.from, caret);
        result.to = std::max(
            caret, text.offset_at({position.line, position.column + completion.overwrite_after}));
        result.before = text.slice(result.from, caret - result.from);
        result.after = text.slice(caret, result.to - caret);
        return result;
    };
    const auto first_non_blank = [&text](std::size_t offset) {
        const std::size_t at = text.line(text.position_at(offset).line).find_first_not_of(" \t");
        return at == std::string::npos ? 0 : at + 1;
    };
    const Reach main = reach(selections[primary]);

    std::vector<Edit> edits;
    std::vector<std::size_t> ends;
    std::vector<std::vector<SnippetPlaceholder>> copies;
    bool trivial = true;
    std::size_t previous_end = 0;
    Signed shift = 0;
    for (std::size_t i = 0; i < selections.size(); ++i) {
        const Selection& selection = selections[i];
        const Reach own = reach(selection);
        std::size_t start = completion.overwrite_before > 0 && own.before == main.before
                                ? own.from
                                : selection.start();
        std::size_t end =
            completion.overwrite_after > 0 && own.after == main.after ? own.to : selection.end();
        start = std::max(start, previous_end);
        end = std::max(end, start);

        const std::size_t line = text.position_at(start).line;
        const std::string content = text.line(line);
        const std::string leading =
            content.substr(0, std::min({content.find_first_not_of(" \t"),
                                        start - text.line_start(line), content.size()}));
        // VS Code indents the text for a cursor whose line is indented unlike the primary one's
        // even when the indentation is to be kept as written.
        const bool indent = completion.keep_indentation ||
                            (i != primary && first_non_blank(selection.active) !=
                                                 first_non_blank(selections[primary].active));
        const SnippetTextFilter filter = [&](std::string_view piece, bool at_start,
                                             bool after_line_break) {
            if (!indent) {
                return std::string(piece);
            }
            std::string result;
            for (std::size_t from = 0;;) {
                const std::size_t newline = piece.find('\n', from);
                const std::string_view part = piece.substr(from, newline - from);
                if (from == 0 && at_start) {
                    result += normalize_indentation(part, style);
                } else if (from == 0 && !after_line_break) {
                    result += part;
                } else {
                    result += normalize_indentation(leading + std::string(part), style);
                }
                if (newline == std::string_view::npos) {
                    return result;
                }
                result += '\n';
                from = newline + 1;
            }
        };
        SnippetExpansion expansion;
        if (completion.snippet) {
            const SnippetSelection context{text, selection, cursor_indices[i], selections.size()};
            expansion = expand_snippet(
                normalized, filter,
                [&](std::string_view name, std::optional<std::string_view> indentation) {
                    const auto value =
                        resolve_snippet_variable(name, completion.variables, context, indentation);
                    return value ? std::optional(normalize_line_endings(*value)) : std::nullopt;
                });
        } else {
            expansion.text = filter(normalized, true, false);
        }

        if (i == primary) {
            // VS Code's `isTrivialSnippet`: no tab stop, or only the final one at the end.
            trivial =
                expansion.placeholders.empty() ||
                (expansion.placeholders.size() == 1 && expansion.placeholders.front().index == 0 &&
                 expansion.placeholders.front().begin == expansion.text.size());
        }
        const auto placed = static_cast<std::size_t>(static_cast<Signed>(start) + shift);
        for (SnippetPlaceholder& placeholder : expansion.placeholders) {
            placeholder.begin += placed;
            placeholder.end += placed;
        }
        ends.push_back(placed + expansion.text.size());
        copies.push_back(std::move(expansion.placeholders));
        shift += static_cast<Signed>(expansion.text.size()) - static_cast<Signed>(end - start);
        edits.push_back({start, end, std::move(expansion.text)});
        previous_end = end;
    }
    // Session copies retain the cursor order so later insertions use the same variable indices.
    const auto in_cursor_order = [&cursor_order](auto& items) {
        auto ordered = std::move(items);
        items.clear();
        items.reserve(ordered.size());
        for (const std::size_t index : cursor_order) {
            items.push_back(std::move(ordered[index]));
        }
    };
    in_cursor_order(copies);
    in_cursor_order(ends);

    const bool continuing = in_snippet();
    const std::uint64_t before = continuing ? snippet_before_ : document_.history_state();
    std::optional<SnippetSession> session;
    if (continuing && !trivial) {
        // The undo step records the merged selections, so the session is prepared before the
        // document changes. The carry callback also accounts for automatic whitespace removal.
        session = snippet_;
        DocumentChange inserted;
        for (auto edit = edits.rbegin(); edit != edits.rend(); ++edit) {
            TextChange change;
            change.offset = edit->start;
            change.removed_bytes = edit->end - edit->start;
            change.text = edit->text;
            inserted.changes.push_back(std::move(change));
        }
        session->follow(inserted);
        std::vector<std::size_t> lengths;
        for (const std::size_t index : cursor_order) {
            lengths.push_back(edits[index].text.size());
        }
        if (!session->merge(copies, lengths)) {
            session.reset();
        }
    } else if (!continuing && !copies.front().empty()) {
        session.emplace(copies);
    }
    std::vector<Selection> after;
    if (session) {
        after = session->move(continuing ? std::nullopt : std::optional(true));
    } else {
        for (const std::size_t end : ends) {
            after.push_back(Selection::caret(end));
        }
    }
    // An empty insertion has no undo step to own a new session.
    const bool inserts = std::ranges::any_of(
        edits, [](const Edit& edit) { return edit.start != edit.end || !edit.text.empty(); });
    EditOutcome outcome =
        apply_set(std::move(edits),
                  session ? ranked(std::move(after)) : SelectionSet::from(std::move(after), 0),
                  EditKind::none, false, {},
                  [&session](const std::function<std::size_t(std::size_t)>& moved) {
                      if (session) {
                          session->shift(moved);
                      }
                  });
    if (session && inserts && outcome.change) {
        snippet_ = std::move(session);
        snippet_version_ = document_.version();
        snippet_before_ = before;
        check_snippet();
    }
    return outcome;
}

bool EditController::in_snippet() {
    check_snippet();
    return snippet_.has_value();
}

std::optional<SnippetSession::Choice> EditController::snippet_choice() {
    auto choice = in_snippet() ? snippet_->choice() : std::nullopt;
    if (choice) {
        // Mouse selection can move between placeholders without changing the session's tab index.
        const Selection& selection = document_.selections().primary();
        if (std::ranges::none_of(choice->ranges, [&selection](const Selection& range) {
                return range.start() <= selection.start() && selection.end() <= range.end();
            })) {
            return std::nullopt;
        }
    }
    return choice;
}

EditOutcome EditController::accept_snippet_choice(std::size_t option) {
    const auto choice = snippet_choice();
    if (!choice || option >= choice->options.size()) {
        return {};
    }
    adopt(ranked(choice->ranges));
    EditOutcome outcome = type(choice->options[option]);
    const EditOutcome moved = next_tab_stop();
    outcome.selections_changed = outcome.selections_changed || moved.selections_changed;
    return outcome;
}

bool EditController::has_previous_tab_stop() {
    return in_snippet() && !snippet_->at_first();
}

EditOutcome EditController::next_tab_stop() {
    return move_tab_stop(true);
}

EditOutcome EditController::previous_tab_stop() {
    return move_tab_stop(false);
}

EditOutcome EditController::move_tab_stop(bool forward) {
    if (!in_snippet()) {
        return {};
    }
    // As in VS Code, a run of typing or deleting goes on into the next tab stop.
    const bool running = joins(last_kind_);
    EditOutcome outcome = adopt(ranked(snippet_->move(forward)));
    if (running) {
        last_selections_ = document_.selections();
    }
    // The final tab stop can be where the selections are already.
    check_snippet();
    return outcome;
}

EditOutcome EditController::leave_snippet() {
    snippet_.reset();
    const bool running = joins(last_kind_);
    EditOutcome outcome = keep_primary_selection();
    if (running) {
        last_selections_ = document_.selections();
    }
    return outcome;
}

std::vector<SnippetSession::Place> EditController::snippet_places() const {
    if (!snippet_ || snippet_version_ != document_.version()) {
        return {};
    }
    return snippet_->places();
}

void EditController::follow_tracked(const DocumentChange& change) {
    follow_auto_closed(change);
    if (!snippet_) {
        return;
    }
    // A change that was made without the controller says nothing about where the tab stops went.
    if (change.version != snippet_version_ + 1) {
        snippet_.reset();
        return;
    }
    snippet_version_ = change.version;
    snippet_->follow(change);
}

void EditController::check_tracked() {
    check_auto_closed();
    check_snippet();
}

void EditController::check_snippet() {
    if (!snippet_) {
        return;
    }
    if (snippet_version_ != document_.version() || document_.history_state() == snippet_before_) {
        snippet_.reset();
        return;
    }
    if (snippet_->at_last() || !snippet_->contains(document_.selections())) {
        snippet_.reset();
        // What comes next is an undo step of its own.
        last_kind_ = EditKind::none;
    }
}

EditOutcome EditController::apply_typed(const cursor_commands::Model& model,
                                        const std::vector<cursor_commands::Command>& commands,
                                        const std::vector<cursor_commands::Sel>& cursors) {
    cursor_commands::Finished finished = cursor_commands::finish(model, commands, cursors);
    if (finished.cancelled) {
        return {};
    }
    return apply_set(std::move(finished.edits),
                     SelectionSet::from(std::move(finished.selections), 0), EditKind::typing, false,
                     std::move(finished.auto_whitespace));
}

EditOutcome EditController::insert_newline(const TypingRules& rules) {
    const cursor_commands::Model model(document_.text());
    const std::vector<cursor_commands::Sel> cursors =
        cursor_commands::cursors_of(model, document_.selections());
    std::vector<cursor_commands::Command> commands;
    for (const cursor_commands::Sel& cursor : cursors) {
        const EnterEdit edit =
            enter_edit(rules.indent_context(document_.text()),
                       {model.offset(cursor.anchor), model.offset(cursor.active)});
        commands.push_back(
            {.selection = cursor,
             .ops = {{{model.position(edit.start), model.position(edit.end)}, edit.text}},
             .inverse = true,
             .caret = edit.caret,
             .auto_whitespace = rules.trim_auto_whitespace});
    }
    return apply_typed(model, commands, cursors);
}

std::expected<DocumentChange, Error>
EditController::edit_document(std::vector<Edit> edits, EditOptions options,
                              std::vector<bool> auto_whitespace, const Carry& carry) {
    const Text before = document_.text();
    const std::size_t own = edits.size();
    const auto line_of = [&before](std::size_t offset) { return before.position_at(offset).line; };

    // As VS Code's text model does, the noted lines are emptied when every cursor has an edit on
    // its lines, except for a line that an edit changes other than by adding lines around it.
    std::vector<Edit> trims;
    const bool near =
        trim_version_ == document_.version() &&
        std::ranges::all_of(document_.selections().all(), [&](const Selection& selection) {
            return std::ranges::any_of(edits, [&](const Edit& edit) {
                return line_of(edit.start) <= line_of(selection.end()) &&
                       line_of(selection.start()) <= line_of(edit.end);
            });
        });
    if (near) {
        for (const std::size_t line : trim_lines_) {
            const std::size_t start = before.line_start(line);
            const std::size_t end = before.line_end(line);
            const bool changed = std::ranges::any_of(edits, [&](const Edit& edit) {
                const bool touches = line_of(edit.start) <= line && line <= line_of(edit.end);
                const bool adds =
                    edit.start == edit.end && ((edit.start == end && edit.text.starts_with('\n')) ||
                                               (edit.start == start && edit.text.ends_with('\n')));
                return touches && !adds;
            });
            if (!changed && start < end) {
                trims.push_back({start, end, {}});
            }
        }
    }
    trim_lines_.clear();

    if (options.selections_after && !trims.empty()) {
        // The selections are given for the text without the removals.
        const auto moved = [&](std::size_t offset) {
            std::size_t result = offset;
            for (const Edit& trim : trims) {
                Signed placed = static_cast<Signed>(trim.start);
                for (const Edit& edit : edits) {
                    if (edit.end <= trim.start) {
                        placed += static_cast<Signed>(edit.text.size()) -
                                  static_cast<Signed>(edit.end - edit.start);
                    }
                }
                const auto at = static_cast<std::size_t>(placed);
                if (offset > at) {
                    result -= std::min(offset - at, trim.end - trim.start);
                }
            }
            return result;
        };
        std::vector<Selection> selections;
        for (const Selection& selection : options.selections_after->all()) {
            selections.push_back({moved(selection.anchor), moved(selection.active)});
        }
        options.selections_after =
            SelectionSet::from(std::move(selections), options.selections_after->primary_index());
        if (carry) {
            carry(moved);
        }
    }
    edits.insert(edits.end(), trims.begin(), trims.end());

    auto change = document_.apply_edits(edits, std::move(options));
    if (!change || std::ranges::none_of(auto_whitespace, std::identity{})) {
        return change;
    }

    const Text& after = document_.text();
    for (std::size_t i = 0; i < own; ++i) {
        const Edit& edit = edits[i];
        if (edit.start != edit.end || i >= auto_whitespace.size() || !auto_whitespace[i]) {
            continue;
        }
        Signed placed = static_cast<Signed>(edit.start);
        for (const Edit& other : edits) {
            if (other.start < edit.start) {
                placed += static_cast<Signed>(other.text.size()) -
                          static_cast<Signed>(other.end - other.start);
            }
        }
        const auto at = static_cast<std::size_t>(placed);
        const std::size_t first = after.position_at(at).line;
        const std::size_t last = after.position_at(at + edit.text.size()).line;
        const std::string old = before.line(line_of(edit.start));
        for (std::size_t line = first; line <= last; ++line) {
            const std::string content = after.line(line);
            const bool had_text =
                line == first && old.find_first_not_of(" \t") != std::string::npos;
            if (had_text || content.empty() || (line == first && content == old) ||
                content.find_first_not_of(" \t") != std::string::npos) {
                continue;
            }
            trim_lines_.push_back(line);
        }
    }
    std::ranges::sort(trim_lines_);
    const auto repeated = std::ranges::unique(trim_lines_);
    trim_lines_.erase(repeated.begin(), repeated.end());
    trim_version_ = document_.version();
    return change;
}

EditOutcome EditController::delete_with(DeleteMode mode) {
    const Text& text = document_.text();
    std::vector<Edit> edits;
    std::vector<Selection> after;
    Signed shift = 0;
    bool across_lines = false;
    for (const Selection& selection : document_.selections().all()) {
        std::size_t start = selection.start();
        std::size_t end = selection.end();
        if (selection.empty()) {
            if (mode == DeleteMode::forward && end < text.size()) {
                end = next_boundary(text, end);
            }
        }
        const std::size_t caret = static_cast<std::size_t>(static_cast<Signed>(start) + shift);
        after.push_back(Selection::caret(caret));
        if (start < end) {
            across_lines =
                across_lines || text.position_at(start).line != text.position_at(end).line;
            edits.push_back({start, end, {}});
            shift -= static_cast<Signed>(end - start);
        }
    }
    const EditKind kind = mode == DeleteMode::forward ? EditKind::deleting_forward : EditKind::none;
    if (edits.empty()) {
        // A key that deletes nothing still ends the undo step of the other key, as in VS Code.
        if (mode == DeleteMode::forward) {
            last_kind_ = EditKind::none;
        }
        return {};
    }
    // A deletion that takes a line break starts an undo step, as in VS Code.
    return apply(std::move(edits), std::move(after), kind, !across_lines);
}

std::size_t EditController::delete_backward_from(std::size_t offset) const {
    const Text& text = document_.text();
    if (offset == 0) {
        return 0;
    }
    const std::size_t line = text.position_at(offset).line;
    const std::size_t start = text.line_start(line);
    if (use_tab_stops_ && offset > start) {
        const std::string content = text.line(line);
        const std::size_t column = offset - start;
        if (column <= std::min(content.find_first_not_of(" \t"), content.size())) {
            const std::size_t visible = visible_column(content, column, tab_size_);
            const std::size_t stop = (visible - 1) / tab_size_ * tab_size_;
            return start + offset_at_visible_column(content, stop, tab_size_);
        }
    }
    return previous_boundary(text, offset);
}

EditOutcome EditController::delete_backward() {
    // Carets in one indentation can delete the same text, so the cursors are put together as
    // VS Code does it.
    const cursor_commands::Model model(document_.text());
    const std::vector<cursor_commands::Sel> cursors =
        cursor_commands::cursors_in_creation_order(model, document_.selections());
    const auto primary = std::ranges::find_if(cursors, [&](const cursor_commands::Sel& cursor) {
        return model.offset(cursor.anchor) == document_.selections().primary().anchor &&
               model.offset(cursor.active) == document_.selections().primary().active;
    });
    std::vector<cursor_commands::Command> commands;
    bool across_lines = false;
    for (const cursor_commands::Sel& cursor : cursors) {
        cursor_commands::LineRange range{cursor.start(), cursor.end()};
        if (cursor.empty()) {
            range.start = model.position(delete_backward_from(model.offset(cursor.active)));
        }
        across_lines = across_lines || range.start.line != range.end.line;
        commands.push_back({.selection = cursor, .ops = {{range, {}}}, .inverse = true});
    }
    cursor_commands::Finished finished = cursor_commands::finish(
        model, commands, cursors, static_cast<std::size_t>(primary - cursors.begin()));
    if (finished.cancelled) {
        last_kind_ = EditKind::none;
        return {};
    }
    const bool join = !across_lines && joins(EditKind::deleting_backward);
    return apply_set(std::move(finished.edits),
                     ranked(std::move(finished.selections), finished.primary),
                     EditKind::deleting_backward, join);
}

EditOutcome EditController::delete_forward() {
    return delete_with(DeleteMode::forward);
}

EditOutcome EditController::delete_selection() {
    return delete_with(DeleteMode::selections_only);
}

EditOutcome EditController::delete_cut() {
    const Text& text = document_.text();
    std::vector<Match> ranges;
    for (const Selection& selection : document_.selections().all()) {
        if (!selection.empty()) {
            ranges.push_back({selection.start(), selection.end()});
            continue;
        }
        const std::size_t line = text.position_at(selection.active).line;
        std::size_t start = text.line_start(line);
        std::size_t end = text.line_end(line);
        if (line + 1 < text.line_count()) {
            ++end;
        } else if (line > 0) {
            --start;
        }
        if (start == end) {
            continue;
        }
        ranges.push_back({start, end});
    }
    if (ranges.empty()) {
        return {};
    }

    std::ranges::sort(ranges, [](const Match& a, const Match& b) { return a.begin < b.begin; });
    std::vector<Match> merged;
    for (const Match& range : ranges) {
        if (!merged.empty() && range.begin < merged.back().end) {
            merged.back().end = std::max(merged.back().end, range.end);
        } else {
            merged.push_back(range);
        }
    }
    std::vector<Edit> edits;
    std::vector<Selection> after;
    std::size_t removed = 0;
    for (const Match& range : merged) {
        edits.push_back({range.begin, range.end, {}});
        after.push_back(Selection::caret(range.begin - removed));
        removed += range.end - range.begin;
    }
    return apply(std::move(edits), std::move(after), EditKind::none, false);
}

EditOutcome
EditController::after_history(std::expected<std::optional<DocumentChange>, Error> result) {
    if (!result || !*result) {
        return {};
    }
    last_kind_ = EditKind::none;
    leftovers_.clear();
    follow_tracked(**result);
    check_tracked();
    return {std::move(**result), true};
}

EditOutcome EditController::undo() {
    const SelectionSet before = document_.selections();
    EditOutcome outcome = after_history(document_.undo());
    outcome.selections_changed = outcome.change && !(document_.selections() == before);
    return outcome;
}

EditOutcome EditController::redo() {
    const SelectionSet before = document_.selections();
    EditOutcome outcome = after_history(document_.redo());
    outcome.selections_changed = outcome.change && !(document_.selections() == before);
    return outcome;
}

std::vector<std::size_t> EditController::current_row_ends() const {
    const bool current = !row_ends_.offsets.empty() && row_ends_.version == document_.version() &&
                         row_ends_.selections == document_.selections();
    return current ? row_ends_.offsets : std::vector<std::size_t>{};
}

bool EditController::ends_row(std::size_t offset) const {
    // The offsets are looked at first: comparing many selections costs more.
    return std::ranges::binary_search(row_ends_.offsets, offset) &&
           row_ends_.version == document_.version() &&
           row_ends_.selections == document_.selections();
}

EditOutcome EditController::adopt(SelectionSet selections, std::vector<std::size_t> row_ends) {
    leftovers_.clear();
    merged_selections_.clear();
    for (std::size_t i = 0; i < selections.all().size(); ++i) {
        if (selections.merged(i)) {
            merged_selections_.push_back(selections.all()[i]);
        }
    }
    std::ranges::sort(row_ends);
    const bool moved = !(selections == document_.selections());
    // A caret can change rows and stay at its offset.
    const bool turned = row_ends != current_row_ends();
    if (!moved && !turned) {
        return {};
    }
    std::erase_if(started_, [&selections](const Started& entry) {
        return std::ranges::find(selections.all(), entry.selection) == selections.all().end();
    });
    if (moved && !document_.set_selections(std::move(selections))) {
        return {};
    }
    row_ends_ = {document_.version(), document_.selections(), std::move(row_ends)};
    check_tracked();
    return {std::nullopt, true};
}

EditController::Vertical EditController::move_vertically(std::size_t offset, bool ends_row,
                                                         std::ptrdiff_t leftover,
                                                         std::ptrdiff_t lines,
                                                         const RowMap* rows) const {
    const Text& text = document_.text();
    const RowCaret from{offset, ends_row};
    const auto column_of = [&](RowCaret at) {
        return static_cast<std::ptrdiff_t>(rows ? row_visible_column(text, *rows, at, tab_size_)
                                                : visible_column_at(text, at.offset, tab_size_));
    };
    const std::ptrdiff_t wanted = std::max<std::ptrdiff_t>(0, column_of(from) + leftover);
    const auto column = static_cast<std::size_t>(wanted);
    RowCaret to;
    if (rows) {
        to = row_vertical(text, *rows, from, lines, column, tab_size_);
    } else {
        const auto line = static_cast<std::ptrdiff_t>(text.position_at(from.offset).line) + lines;
        if (line >= static_cast<std::ptrdiff_t>(text.line_count())) {
            to = {text.size()};
        } else if (line >= 0) {
            const auto number = static_cast<std::size_t>(line);
            to = {text.line_start(number) +
                  offset_at_visible_column(text.line(number), column, tab_size_)};
        }
    }
    // A caret that is at the start or end of the text and moves further that way forgets its
    // column.
    const bool at_edge = from.offset == (lines < 0 ? 0 : text.size());
    return {to.offset, to.ends_row, at_edge ? 0 : wanted - column_of(to)};
}

void EditController::keep_leftovers(std::vector<std::pair<Selection, Leftover>> ends) {
    const auto key = [](const std::pair<Selection, Leftover>& end) {
        return std::pair(end.first.anchor, end.first.active);
    };
    // A stable sort leaves the first of equal selections first, which is the one that a selection
    // that merged them keeps.
    std::ranges::stable_sort(ends, {}, key);
    leftovers_for_ = document_.selections();
    leftovers_.clear();
    for (const Selection& selection : leftovers_for_.all()) {
        const auto found =
            std::ranges::lower_bound(ends, std::pair(selection.anchor, selection.active), {}, key);
        const bool same = found != ends.end() && found->first == selection;
        leftovers_.push_back(same ? found->second : Leftover{});
    }
}

EditOutcome EditController::move(Motion motion, bool extend, std::size_t lines) {
    const Text& text = document_.text();
    const auto& current = document_.selections().all();
    const bool vertical = motion == Motion::up || motion == Motion::down;
    const bool by_rows = vertical || motion == Motion::home || motion == Motion::line_end;
    const RowMap* rows = by_rows && row_source_ ? row_source_() : nullptr;
    std::vector<std::size_t> row_ends;
    const bool known =
        vertical && leftovers_for_ == document_.selections() && leftovers_.size() == current.size();
    std::vector<std::pair<Selection, Leftover>> leftovers;

    // As in VS Code, a movement keeps what a selection of words or lines started with, but for
    // one by words, which makes it a selection of characters.
    const bool by_words = motion == Motion::word_left || motion == Motion::word_right;
    std::vector<Started> kept;
    std::vector<Selection> moved;
    for (std::size_t i = 0; i < current.size(); ++i) {
        const Selection& selection = current[i];
        std::size_t target = selection.active;
        const RowCaret caret{selection.active, rows != nullptr && ends_row(selection.active)};
        std::optional<RowCaret> on_rows;
        Leftover leftover = known ? leftovers_[i] : Leftover{};
        switch (motion) {
        case Motion::left:
            if (!extend && !selection.empty()) {
                moved.push_back(Selection::caret(selection.start()));
                continue;
            }
            target = selection.active > 0 ? previous_boundary(text, selection.active) : 0;
            break;
        case Motion::right:
            if (!extend && !selection.empty()) {
                moved.push_back(Selection::caret(selection.end()));
                continue;
            }
            target = selection.active < text.size() ? next_boundary(text, selection.active)
                                                    : text.size();
            break;
        case Motion::up:
        case Motion::down: {
            const bool up = motion == Motion::up;
            RowCaret from = caret;
            if (!extend && !selection.empty()) {
                const std::size_t edge = up ? selection.start() : selection.end();
                from = {edge, rows != nullptr && ends_row(edge)};
            }
            const auto by = static_cast<std::ptrdiff_t>(lines);
            const Vertical moved_to =
                move_vertically(from.offset, from.ends_row, leftover.active, up ? -by : by, rows);
            on_rows = RowCaret{moved_to.offset, moved_to.ends_row};
            leftover = {extend ? leftover.anchor : moved_to.leftover, moved_to.leftover};
            break;
        }
        case Motion::line_start:
            target = text.line_start(text.position_at(selection.active).line);
            break;
        case Motion::home:
            on_rows = rows ? row_home(text, *rows, caret) : std::nullopt;
            if (!on_rows) {
                target = home_target(text, selection.active);
            }
            break;
        case Motion::line_end:
            on_rows = rows ? row_end(text, *rows, caret) : std::nullopt;
            if (!on_rows) {
                target = text.line_end(text.position_at(selection.active).line);
            }
            break;
        case Motion::document_start:
            target = 0;
            break;
        case Motion::document_end:
            target = text.size();
            break;
        case Motion::word_left:
            target = word_left(text, selection.active, current.size() > 1);
            break;
        case Motion::word_right:
            target = word_right(text, selection.active);
            break;
        }
        if (on_rows) {
            target = on_rows->offset;
            if (on_rows->ends_row) {
                row_ends.push_back(target);
            }
        }
        Selection next = extend ? Selection{selection.anchor, target} : Selection::caret(target);
        if (extend && !by_words && !started_.empty()) {
            const Started made = started(selection);
            if (made.unit != SelectionUnit::characters) {
                next = from_start(made.with, target);
                kept.push_back({made.version, next, made.with, made.unit});
            }
        }
        moved.push_back(next);
        if (vertical) {
            leftovers.emplace_back(next, leftover);
        }
    }
    // Also when nothing moves, as for a word movement at the end of the text.
    if (!extend || by_words) {
        started_.clear();
    }

    EditOutcome outcome =
        adopt(same_cursors(std::move(moved), document_.selections().primary_index()),
              std::move(row_ends));
    for (const Started& made : kept) {
        remember_start(made.selection, made.with, made.unit);
    }
    if (vertical) {
        keep_leftovers(leftovers);
    }
    return outcome;
}

EditOutcome EditController::select_all() {
    // Selecting what a word or a line already selects still makes it a selection of characters.
    started_.clear();
    return adopt(SelectionSet::from({Selection{0, document_.text().size()}}));
}

EditOutcome EditController::select(Selection range) {
    const Text& text = document_.text();
    const auto boundary = [&text](std::size_t offset) {
        offset = std::min(offset, text.size());
        while (!text.is_char_boundary(offset)) {
            --offset;
        }
        return offset;
    };
    return adopt(SelectionSet::from({Selection{boundary(range.anchor), boundary(range.active)}}));
}

EditOutcome EditController::select_ranges(std::vector<Selection> ranges, std::size_t primary,
                                          std::vector<std::size_t> row_ends) {
    const Text& text = document_.text();
    const auto boundary = [&text](std::size_t offset) {
        offset = std::min(offset, text.size());
        while (!text.is_char_boundary(offset)) {
            --offset;
        }
        return offset;
    };
    for (Selection& range : ranges) {
        range = Selection{boundary(range.anchor), boundary(range.active)};
    }
    return adopt(SelectionSet::from(std::move(ranges), primary), std::move(row_ends));
}

EditOutcome EditController::set_caret(std::size_t offset, bool extend, bool row_end) {
    const Text& text = document_.text();
    offset = std::min(offset, text.size());
    while (!text.is_char_boundary(offset)) {
        --offset;
    }
    std::vector<std::size_t> row_ends;
    if (row_end) {
        row_ends.push_back(offset);
    }
    if (extend) {
        std::vector<Selection> selections = document_.selections().all();
        const std::size_t primary = document_.selections().primary_index();
        for (const std::size_t other : current_row_ends()) {
            if (other != selections[primary].active) {
                row_ends.push_back(other);
            }
        }
        selections[primary].active = offset;
        return adopt(SelectionSet::from(std::move(selections), primary), std::move(row_ends));
    }
    // A caret placed by itself is made of characters, also where one of words already is.
    started_.clear();
    return adopt(SelectionSet::from({Selection::caret(offset)}), std::move(row_ends));
}

EditOutcome EditController::keep_primary_selection() {
    const Selection primary = document_.selections().primary();
    std::vector<std::size_t> row_ends;
    if (ends_row(primary.active)) {
        row_ends.push_back(primary.active);
    }
    return adopt(SelectionSet::from({primary}), std::move(row_ends));
}

EditOutcome EditController::add_caret(std::size_t offset, bool row_end) {
    const Text& text = document_.text();
    offset = std::min(offset, text.size());
    while (!text.is_char_boundary(offset)) {
        --offset;
    }
    std::vector<Selection> selections = document_.selections().all();
    std::vector<std::uint64_t> ranks = document_.selections().ranks();
    ranks.push_back(*std::ranges::max_element(ranks) + 1);
    // The caret merges with a selection that it is in, which is then made of characters, as in
    // VS Code; one that is that caret stays as it was.
    std::erase_if(started_, [offset](const Started& entry) {
        return entry.selection != Selection::caret(offset) && entry.selection.start() <= offset &&
               offset <= entry.selection.end();
    });
    selections.push_back(Selection::caret(offset));
    const std::size_t added = selections.size() - 1;
    std::vector<std::size_t> row_ends = current_row_ends();
    if (row_end) {
        row_ends.push_back(offset);
    }
    return adopt(SelectionSet::from(std::move(selections), added, std::move(ranks)),
                 std::move(row_ends));
}

EditOutcome EditController::toggle_caret(std::size_t offset, bool row_end) {
    const Text& text = document_.text();
    offset = std::min(offset, text.size());
    while (!text.is_char_boundary(offset)) {
        --offset;
    }
    std::vector<Selection> selections = document_.selections().all();
    // Where a line wraps, a caret at the end of one row is not one at the start of the next.
    const auto holds = [&](const Selection& selection) {
        if (selection.empty()) {
            return selection.active == offset && ends_row(offset) == row_end;
        }
        return selection.start() <= offset && offset <= selection.end();
    };
    const auto held = std::ranges::find_if(selections, holds);
    if (selections.size() == 1 || held == selections.end()) {
        return add_caret(offset, row_end);
    }
    const auto removed = static_cast<std::size_t>(held - selections.begin());
    std::vector<std::uint64_t> ranks = document_.selections().ranks();
    // The slots are the selections in the order they were made. VS Code keeps the slot of the
    // primary selection, which is the next one made when the primary goes, and the previous one
    // when it was the last.
    std::vector<std::size_t> slots(selections.size());
    std::iota(slots.begin(), slots.end(), std::size_t{0});
    std::ranges::sort(slots, {}, [&](std::size_t index) { return ranks[index]; });
    const auto slot_of = [&](std::size_t index) {
        return static_cast<std::size_t>(std::ranges::find(slots, index) - slots.begin());
    };
    std::size_t primary_slot = slot_of(document_.selections().primary_index());
    if (primary_slot + 1 == slots.size()) {
        --primary_slot;
    }
    std::erase(slots, removed);
    const std::size_t primary_before = slots[primary_slot];
    const std::size_t primary = primary_before - (primary_before > removed ? 1 : 0);
    std::vector<std::size_t> row_ends = current_row_ends();
    std::erase(row_ends, held->active);
    selections.erase(held);
    ranks.erase(ranks.begin() + static_cast<std::ptrdiff_t>(removed));
    return adopt(SelectionSet::from(std::move(selections), primary, std::move(ranks)),
                 std::move(row_ends));
}

// What VS Code's `WordOperations.word` gives, with runs of word characters and of punctuation as
// the words. The word before wins: one that holds the offset, or ends there unless it is
// punctuation.
Selection EditController::word_or_run_at(std::size_t offset) const {
    const Text& text = document_.text();
    offset = std::min(offset, text.size());
    while (!text.is_char_boundary(offset)) {
        --offset;
    }
    const std::size_t line = text.position_at(offset).line;
    const std::size_t line_begin = text.line_start(line);
    const std::size_t line_end = text.line_end(line);
    std::size_t spaces_begin = line_begin;
    if (const std::optional<Selection> before = run_before(text, offset, line_begin)) {
        const bool is_word = classify(codepoint_at(text, before->start())) == CharClass::word;
        if (offset < before->end() || (offset == before->end() && is_word)) {
            return *before;
        }
        spaces_begin = before->end();
    }
    // Otherwise the run that starts or goes on at the offset, which at the end of the line is
    // only the spaces left before it.
    return offset < line_end ? class_run_at(text, offset) : Selection{spaces_begin, line_end};
}

EditOutcome EditController::select_word_at(std::size_t offset) {
    const Selection word = word_or_run_at(offset);
    const EditOutcome outcome = adopt(SelectionSet::from({word}));
    remember_start(word, {word.start(), word.end()}, SelectionUnit::words);
    return outcome;
}

std::optional<Selection> EditController::block_at(std::size_t offset,
                                                  const Highlighter* highlighter) const {
    const Text& text = document_.text();
    offset = std::min(offset, text.size());
    const std::vector<BracketPair> pairs = bracket_pairs(
        text.to_string(),
        highlighter ? ignore_in_literals(text, 0, *highlighter, {offset}, command_bracket_lines)
                    : BracketFilter{});
    if (const BracketPair* pair = pair_beside(pairs, offset)) {
        return Selection{pair->open + 1, pair->close};
    }
    if (!highlighter) {
        return std::nullopt;
    }
    return string_content_at(text, offset, highlighter->spans(text.position_at(offset).line));
}

EditOutcome EditController::select_block(Selection block) {
    started_.clear();
    return adopt(SelectionSet::from({block}));
}

EditOutcome EditController::move_word_to(std::size_t offset) {
    const Selection primary = document_.selections().primary();
    if (!primary.empty()) {
        return extend_words_to(offset, true);
    }
    const Selection word = word_or_run_at(offset);
    const EditOutcome outcome = adopt_primary(word);
    remember_start(word, {word.start(), word.end()}, SelectionUnit::words);
    return outcome;
}

EditOutcome EditController::extend_words_to(std::size_t offset, bool keep_others) {
    const Text& text = document_.text();
    offset = std::min(offset, text.size());
    while (!text.is_char_boundary(offset)) {
        --offset;
    }
    const Started made = started(document_.selections().primary());
    const Match start = made.with;
    const auto in_start = [&start](std::size_t at) { return start.begin <= at && at <= start.end; };
    // The word that `offset` is inside of, not at an end of.
    Match inner{offset, offset};
    if (offset > 0 && offset < text.size() && codepoint_at(text, offset) != '\n' &&
        classify(codepoint_at(text, offset)) == CharClass::word) {
        const Selection run = class_run_at(text, offset);
        if (run.start() < offset) {
            inner = {run.start(), run.end()};
        }
    }
    // As in VS Code, an end of what the selection started with is taken as a column on the line of
    // `offset`, which is another line than its own when it started with a whole line.
    const auto column_of = [&text, line = text.position_at(offset).line](std::size_t end) {
        std::size_t at = text.offset_at({line, text.position_at(end).column});
        while (!text.is_char_boundary(at)) {
            --at;
        }
        return at;
    };
    std::size_t active = 0;
    if (in_start(offset)) {
        active = column_of(start.end);
    } else {
        const bool before = offset <= start.begin;
        active = before ? inner.begin : inner.end;
        if (in_start(active)) {
            active = column_of(before ? start.end : start.begin);
        }
    }
    const Selection extended = from_start(start, active);
    const EditOutcome outcome =
        keep_others ? adopt_primary(extended) : adopt(SelectionSet::from({extended}));
    remember_start(extended, start, made.unit);
    return outcome;
}

EditController::Started EditController::started(Selection selection) const {
    const auto made = std::ranges::find_if(started_, [&](const Started& entry) {
        return entry.version == document_.version() && entry.selection == selection;
    });
    if (made != started_.end()) {
        return *made;
    }
    return {document_.version(),
            selection,
            {selection.anchor, selection.anchor},
            SelectionUnit::characters};
}

SelectionUnit EditController::selection_unit() const {
    return started(document_.selections().primary()).unit;
}

void EditController::remember_start(Selection made, Match with, SelectionUnit unit) {
    std::erase_if(started_, [&](const Started& entry) {
        return entry.version != document_.version() || entry.selection == made;
    });
    const std::vector<Selection>& selections = document_.selections().all();
    if (unit != SelectionUnit::characters &&
        std::ranges::find(selections, made) != selections.end() &&
        std::ranges::find(merged_selections_, made) == merged_selections_.end()) {
        started_.push_back({document_.version(), made, with, unit});
    }
}

SelectionSet EditController::same_cursors(std::vector<Selection> selections,
                                          std::size_t primary) const {
    std::vector<std::uint64_t> ranks;
    if (selections.size() == document_.selections().all().size()) {
        ranks = document_.selections().ranks();
    }
    return SelectionSet::from(std::move(selections), primary, std::move(ranks));
}

EditOutcome EditController::adopt_primary(Selection selection) {
    std::vector<Selection> selections = document_.selections().all();
    const std::size_t primary = document_.selections().primary_index();
    std::vector<std::size_t> row_ends = current_row_ends();
    std::erase(row_ends, selections[primary].active);
    selections[primary] = selection;
    return adopt(same_cursors(std::move(selections), primary), std::move(row_ends));
}

Match EditController::line_with_break(std::size_t offset) const {
    const Text& text = document_.text();
    const std::size_t line = text.position_at(std::min(offset, text.size())).line;
    return {text.line_start(line),
            line + 1 < text.line_count() ? text.line_start(line + 1) : text.size()};
}

EditOutcome EditController::select_line_at(std::size_t offset) {
    const Match line = line_with_break(offset);
    return adopt_line({Selection{line.begin, line.end}}, 0, line);
}

EditOutcome EditController::add_line_at(std::size_t offset) {
    const Match line = line_with_break(offset);
    std::vector<Selection> selections = document_.selections().all();
    const std::size_t primary = document_.selections().primary_index();
    if (selections.size() > 1) {
        const auto covers = [&](const Selection& selection) {
            return selection.start() <= line.begin && line.end <= selection.end();
        };
        const auto held = std::ranges::find_if(selections, covers);
        if (held != selections.end()) {
            const auto index = static_cast<std::size_t>(held - selections.begin());
            selections.erase(held);
            return adopt(
                SelectionSet::from(std::move(selections), primary - (index < primary ? 1 : 0)));
        }
    }
    selections.push_back({line.begin, line.end});
    const std::size_t added = selections.size() - 1;
    return adopt_line(std::move(selections), added, line);
}

EditOutcome EditController::move_line_to(std::size_t offset) {
    const Match line = line_with_break(offset);
    std::vector<Selection> selections = document_.selections().all();
    const std::size_t primary = document_.selections().primary_index();
    selections[primary] = {line.begin, line.end};
    return adopt_line(std::move(selections), primary, line);
}

EditOutcome EditController::adopt_line(std::vector<Selection> selections, std::size_t primary,
                                       Match line) {
    const EditOutcome outcome = adopt(same_cursors(std::move(selections), primary));
    remember_start({line.begin, line.end}, line, SelectionUnit::lines);
    return outcome;
}

EditOutcome EditController::extend_lines_to(std::size_t offset, std::size_t row,
                                            std::size_t next_row, bool keep_others) {
    const Text& text = document_.text();
    const Started made = started(document_.selections().primary());
    const Match start = made.with;
    const std::size_t first = text.position_at(start.begin).line;
    const std::size_t line = text.position_at(std::min(offset, text.size())).line;
    const std::size_t active = line < first ? row : line > first ? next_row : start.end;
    const Selection extended = from_start(start, active);
    const EditOutcome outcome =
        keep_others ? adopt_primary(extended) : adopt(SelectionSet::from({extended}));
    remember_start(extended, start, made.unit);
    return outcome;
}

std::string EditController::selected_text() const {
    std::string result;
    bool first = true;
    for (const Selection& selection : document_.selections().all()) {
        if (selection.empty()) {
            continue;
        }
        if (!first) {
            result += '\n';
        }
        first = false;
        result += document_.text().slice(selection.start(), selection.end() - selection.start());
    }
    return result;
}

CopiedText EditController::copied_text() const {
    const Text& text = document_.text();
    const auto& selections = document_.selections().all();
    CopiedText copied;
    std::optional<std::size_t> previous_line;
    std::vector<std::string> pieces;
    for (const Selection& selection : selections) {
        const std::size_t line = text.position_at(selection.start()).line;
        if (!selection.empty()) {
            pieces.push_back(text.slice(selection.start(), selection.end() - selection.start()));
        } else if (previous_line != line) {
            pieces.push_back(text.line(line) + '\n');
        }
        previous_line = line;
    }
    copied.whole_line = selections.size() == 1 && selections[0].empty();
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        copied.text += (i > 0 ? "\n" : "") + pieces[i];
    }
    if (pieces.size() > 1) {
        copied.pieces = std::move(pieces);
    }
    return copied;
}

} // namespace anvil::core
